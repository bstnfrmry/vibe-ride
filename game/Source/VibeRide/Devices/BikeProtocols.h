#pragma once
// Bluetooth packet formats and trainer control logic. Standard C++ only, so it also compiles and runs without the engine.
// Layouts: Bluetooth SIG GATT Specification Supplement (0x2AD2, 0x2A63, 0x2A5B, 0x2A37), pycycling, Flux and GoldenCheetah.
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace Bike
{
using Bytes = std::vector<uint8_t>;

/** The characteristics we listen to. */
enum class EChannel : uint8_t { IndoorBike, CyclingPower, SpeedCadence, HeartRate, TacxFec, Count };

struct FReading { std::optional<float> Watts, Rpm, Bpm; };

/** Crank counters as sent on the wire: total turns, and the time of the last one in 1/1024 s. Both wrap at 16 bits. */
struct FCrankCount { uint16_t Turns = 0, Time = 0; };

/** Turns crank counters into cadence. */
class FCrankMeter
{
public:
	void Update(FCrankCount Count, double Now);
	/** Zero once no new turn has come for 3 s: the sensor just repeats its last counters when the rider stops. */
	float Rpm(double Now) const { return Now - LastTurn > StopSeconds ? 0.f : Value; }
private:
	static constexpr double StopSeconds = 3;
	FCrankCount Last;
	double LastTurn = -1e9;
	float Value = 0;
	bool bStarted = false;
};

// Parsers. Fields that are missing, cut off or marked invalid stay empty.
FReading ParseIndoorBike(const uint8_t* Data, size_t Size);
FReading ParseCyclingPower(const uint8_t* Data, size_t Size, std::optional<FCrankCount>& Crank);
std::optional<FCrankCount> ParseSpeedCadence(const uint8_t* Data, size_t Size);
FReading ParseHeartRate(const uint8_t* Data, size_t Size);
FReading ParseTacxFec(const uint8_t* Data, size_t Size);

/** Whether this manufacturer data is a Zwift Ride's left controller. It relays the right one, so that one is never needed. */
bool IsRideHandlebar(const uint8_t* Data, size_t Size);
/** The buttons held down, one bit each, or empty when this message does not say. Bits 16 and 17 are the brake levers.
 *  Before is the last answer: a pulled lever has to come back further than it went, so that it cannot flutter. */
std::optional<uint32_t> ParseRideKeypad(const uint8_t* Data, size_t Size, uint32_t Before = 0);

/** The latest values of one device, per characteristic, so the best fresh one can be picked. */
class FDeviceFeed
{
public:
	/** A trainer's own power and heart rate count for less than a dedicated sensor's. */
	bool bTrainer = false;
	void Packet(EChannel Channel, const uint8_t* Data, size_t Size, double Now);
	void Clear() { *this = FDeviceFeed{bTrainer}; }
	FDeviceFeed() = default;
	explicit FDeviceFeed(bool bInTrainer) : bTrainer(bInTrainer) {}
private:
	friend class FMixer;
	struct FValue { float Value = 0; double Time = -1e9; };
	FValue Watts[size_t(EChannel::Count)], Rpm[size_t(EChannel::Count)], Bpm[size_t(EChannel::Count)];
	FCrankMeter PowerCrank, CadenceCrank;
};

/** Picks the best fresh value of each kind over all devices. Anything stale is dropped. */
class FMixer
{
public:
	void Add(const FDeviceFeed& Feed, double Now);
	FReading Best;
private:
	int WattsRank = 0, RpmRank = 0, BpmRank = 0;
};

enum class ETrainerKind : uint8_t { None, Ftms, TacxFec, Wahoo };

Bytes FtmsRequestControl();
Bytes FtmsStart();
Bytes FtmsStop();
Bytes FtmsTargetPower(int Watts);
Bytes FtmsFlatRoad();
Bytes TacxTargetPower(int Watts);
Bytes TacxFlatRoad();
Bytes WahooUnlock();
Bytes WahooTargetPower(int Watts);
Bytes WahooSimulation(float TotalKg);
Bytes WahooFlatGrade();

/**
 * Sends control commands one at a time: the next goes out only after the trainer has answered the last, or a timeout.
 * Resistance commands that are still waiting are replaced by newer ones.
 */
class FControlQueue
{
public:
	/** Call when the control characteristic is ready. Queues what the trainer wants to hear first. */
	void Open(ETrainerKind InKind);
	void SetPower(int Watts);
	void SetFlatRoad(float RiderKg);
	/** Flat road, then end of session. */
	void Finish(float RiderKg);
	/** The next bytes to write, or empty. */
	Bytes Next(double Now);
	/** The trainer says somebody else took over, so ask for control again and repeat the resistance. */
	void OnLostControl();
	/** Starts over with the same trainer. */
	void Reopen() { Open(Kind); }
	/** The write itself was acknowledged or refused. */
	void OnWritten(bool bOk);
	/** An indication or notification from the control characteristic. */
	void OnReply(const uint8_t* Data, size_t Size);
	bool IsOpen() const { return Kind != ETrainerKind::None; }
	bool IsIdle() const { return !bInFlight && Setup.empty() && Resistance.empty() && Closing.empty(); }
private:
	enum class EResult : uint8_t { Ok, Refused, NoControl, Failed };
	void Done(EResult Result);
	ETrainerKind Kind = ETrainerKind::None;
	std::deque<Bytes> Setup, Resistance, Closing;
	Bytes Current;
	/** The last resistance asked for, whether or not it has been sent. */
	std::deque<Bytes> Latest;
	bool bInFlight = false, bCurrentIsResistance = false, bWritten = false, bAnswers = false, bNoSimulation = false;
	double SentAt = 0;
	int Failures = 0;
};

/** Decides which resistance to ask for: ramps, limits, and letting go when the rider is about to stall. */
class FErgController
{
public:
	enum class ECommand : uint8_t { None, Power, FlatRoad };
	struct FCommand { ECommand Type = ECommand::None; int Watts = 0; };

	static constexpr int MinWatts = 30, MaxWatts = 600;
	void Set(bool bInOn, int InWatts);
	/** Forget what was sent, because the trainer is new or was reconnected. */
	void Resend() { Sent = {}; SinceSent = 1e9; bRestart = true; }
	FCommand Tick(double DeltaTime, const FReading& Rider);
	bool Released() const { return bReleased; }
private:
	bool bOn = false, bReleased = false, bRestart = true;
	int Goal = 100;
	double Level = 0, Rate = 0, SlowFor = 0, SinceSent = 1e9;
	FCommand Sent;
};
}
