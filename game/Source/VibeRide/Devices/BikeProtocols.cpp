#include "BikeProtocols.h"
#include <algorithm>
#include <cmath>

namespace Bike
{
namespace
{
/** Little-endian reader that never runs past the end. */
struct FReader
{
	const uint8_t* Data;
	size_t Size, At = 0;
	std::optional<uint32_t> Get(size_t Count)
	{
		// Once a field is cut off, everything behind it is unreliable too.
		if (At > Size || Size - At < Count) { At = Size + 1; return {}; }
		uint32_t Value = 0;
		for (size_t i = 0; i < Count; ++i) Value |= uint32_t(Data[At + i]) << (8 * i);
		At += Count;
		return Value;
	}
	void Skip(bool bPresent, size_t Count) { if (bPresent) Get(Count); }
};

std::optional<FCrankCount> ReadCrank(FReader& In)
{
	const auto Turns = In.Get(2), Time = In.Get(2);
	if (!Turns || !Time) return {};
	return FCrankCount{uint16_t(*Turns), uint16_t(*Time)};
}

void Put16(Bytes& Out, int Value)
{
	Out.push_back(uint8_t(Value & 0xFF));
	Out.push_back(uint8_t((Value >> 8) & 0xFF));
}

/** An ANT message as Tacx tunnels it: sync, length, acknowledged data, channel 5, page, and the XOR of it all. */
Bytes TacxFrame(std::initializer_list<uint8_t> Page)
{
	Bytes Out{0xA4, 0x09, 0x4F, 0x05};
	Out.insert(Out.end(), Page);
	uint8_t Check = 0;
	for (uint8_t Byte : Out) Check ^= Byte;
	Out.push_back(Check);
	return Out;
}

int ClampWatts(int Watts) { return std::clamp(Watts, 0, 4000); }
}

void FCrankMeter::Update(FCrankCount Count, double Now)
{
	const uint16_t Turns = uint16_t(Count.Turns - Last.Turns), Ticks = uint16_t(Count.Time - Last.Time);
	if (bStarted && Turns == 0) return;
	// After a stop the time difference covers the pause and may have wrapped, so start afresh from this turn.
	const bool bUsable = bStarted && Ticks > 0 && Now - LastTurn <= StopSeconds;
	const float NewRpm = bUsable ? Turns * 1024.f * 60.f / Ticks : 0.f;
	// Beyond 250 rpm the counters were reset, not pedalled.
	if (!bUsable) Value = 0;
	else if (NewRpm <= 250) Value = NewRpm;
	Last = Count;
	LastTurn = Now;
	bStarted = true;
}

FReading ParseIndoorBike(const uint8_t* Data, size_t Size)
{
	FReading Out;
	FReader In{Data, Size};
	const auto Flags = In.Get(2);
	if (!Flags) return Out;
	const auto Has = [&](int Bit) { return ((*Flags >> Bit) & 1) != 0; };

	// Resistance level is 16 bits in pycycling, Flux, qdomyos-zwift and GoldenCheetah, but 8 bits in the current GATT supplement.
	// The packet length tells which one this is.
	size_t Expected = 2;
	const size_t Sizes[13] = {2, 2, 2, 2, 3, 2, 2, 2, 5, 1, 1, 2, 2};
	for (int Bit = 0; Bit < 13; ++Bit) if (Has(Bit) != (Bit == 0)) Expected += Sizes[Bit];
	const size_t ResistanceSize = Size + 1 == Expected ? 1 : 2;

	In.Skip(!Has(0), 2); // Speed. This bit means "more data follows", so speed is there when it is 0.
	In.Skip(Has(1), 2); // Average speed
	if (Has(2)) if (const auto Cadence = In.Get(2)) Out.Rpm = *Cadence * 0.5f;
	In.Skip(Has(3), 2); // Average cadence
	In.Skip(Has(4), 3); // Distance
	In.Skip(Has(5), ResistanceSize);
	if (Has(6)) if (const auto Power = In.Get(2)) Out.Watts = float(std::max<int>(0, int16_t(*Power)));
	In.Skip(Has(7), 2); // Average power
	In.Skip(Has(8), 5); // Energy: total, per hour, per minute
	if (Has(9)) if (const auto Heart = In.Get(1); Heart && *Heart > 0) Out.Bpm = float(*Heart);
	return Out;
}

FReading ParseCyclingPower(const uint8_t* Data, size_t Size, std::optional<FCrankCount>& Crank)
{
	FReading Out;
	FReader In{Data, Size};
	const auto Flags = In.Get(2), Power = In.Get(2);
	if (!Flags || !Power) return Out;
	Out.Watts = float(std::max<int>(0, int16_t(*Power)));
	In.Skip(*Flags & 0x01, 1); // Pedal balance
	In.Skip(*Flags & 0x04, 2); // Torque
	In.Skip(*Flags & 0x10, 6); // Wheel turns
	if (*Flags & 0x20) Crank = ReadCrank(In);
	return Out;
}

std::optional<FCrankCount> ParseSpeedCadence(const uint8_t* Data, size_t Size)
{
	FReader In{Data, Size};
	const auto Flags = In.Get(1);
	if (!Flags || !(*Flags & 0x02)) return {};
	In.Skip(*Flags & 0x01, 6);
	return ReadCrank(In);
}

FReading ParseHeartRate(const uint8_t* Data, size_t Size)
{
	FReading Out;
	FReader In{Data, Size};
	const auto Flags = In.Get(1);
	if (!Flags) return Out;
	// Straps send 0 when they lose the skin.
	if (const auto Heart = In.Get(*Flags & 0x01 ? 2 : 1); Heart && *Heart > 0) Out.Bpm = float(*Heart);
	return Out;
}

FReading ParseTacxFec(const uint8_t* Data, size_t Size)
{
	FReading Out;
	// Four bytes of ANT framing, then the 8-byte page. Page 0x19 is "specific trainer data".
	if (Size < 12 || Data[0] != 0xA4 || Data[1] < 9 || Data[4] != 0x19) return Out;
	const uint8_t* Page = Data + 4;
	if (Page[2] != 0xFF) Out.Rpm = float(Page[2]);
	const int Power = Page[5] | (Page[6] & 0x0F) << 8;
	if (Power != 0xFFF) Out.Watts = float(Power);
	return Out;
}

bool IsRideHandlebar(const uint8_t* Data, size_t Size)
{
	// Company 0x094A is Zwift, then the kind of controller: 8 is the left half, 7 the right one.
	return Size >= 3 && Data[0] == 0x4A && Data[1] == 0x09 && Data[2] == 8;
}

static std::optional<uint64_t> Varint(const uint8_t* Data, size_t Size, size_t& At)
{
	uint64_t Value = 0;
	for (int Shift = 0; Shift < 70 && At < Size; Shift += 7)
	{
		const uint8_t Byte = Data[At++];
		Value |= uint64_t(Byte & 0x7F) << Shift;
		if (!(Byte & 0x80)) return Value;
	}
	return {};
}

/** One lever: field 1 is which, 0 left and 1 right, field 2 how far, up to 100 either way. Returns its bit if it is pulled. */
static uint32_t ReadLever(const uint8_t* Data, size_t Size, uint32_t Before)
{
	uint64_t Which = 0, Far = 0;
	for (size_t At = 0; At < Size;)
	{
		const auto Tag = Varint(Data, Size, At), Value = Varint(Data, Size, At);
		if (!Tag || !Value || (*Tag & 7) != 0) return 0;
		if (*Tag >> 3 == 1) Which = *Value;
		if (*Tag >> 3 == 2) Far = *Value;
	}
	if (Which > 1) return 0;
	const uint32_t Bit = 0x10000u << Which;
	const int64_t Signed = int64_t(Far >> 1) ^ -int64_t(Far & 1);
	const int64_t Enough = Before & Bit ? 15 : 40;
	return Signed >= Enough || Signed <= -Enough ? Bit : 0;
}

std::optional<uint32_t> ParseRideKeypad(const uint8_t* Data, size_t Size, uint32_t Before)
{
	if (Size < 2 || Data[0] != 0x23) return {};
	size_t At = 1;
	std::optional<uint32_t> Pressed;
	uint32_t Levers = 0;
	while (At < Size)
	{
		const auto Tag = Varint(Data, Size, At);
		if (!Tag || *Tag >> 3 == 0) break;
		// The levers come behind the bitmap. When they are cut off the buttons still count, or a release could get lost.
		std::optional<uint64_t> Length;
		switch (*Tag & 7)
		{
		case 0:
			if (const auto Value = Varint(Data, Size, At))
			{
				Length = 0;
				if (*Tag >> 3 == 1) Pressed = ~uint32_t(*Value) & 0xFFFF; // A 0 bit means pressed
			}
			break;
		case 1: Length = 8; break;
		case 2: Length = Varint(Data, Size, At); break;
		case 5: Length = 4; break;
		default: break;
		}
		if (!Length || *Length > Size - At) break;
		const uint8_t* const Inside = Data + At;
		const size_t Long = size_t(*Length);
		// One lever by itself in field 3, or all of them together in field 2, each as field 1. Which one depends on the firmware.
		if (*Tag == (3 << 3 | 2)) Levers |= ReadLever(Inside, Long, Before);
		if (*Tag == (2 << 3 | 2))
		{
			for (size_t In = 0; In < Long;)
			{
				const auto Each = Varint(Inside, Long, In), Part = Varint(Inside, Long, In);
				if (!Each || !Part || *Each != (1 << 3 | 2) || *Part > Long - In) break;
				Levers |= ReadLever(Inside + In, size_t(*Part), Before);
				In += size_t(*Part);
			}
		}
		At += Long;
	}
	if (Pressed) *Pressed |= Levers;
	return Pressed;
}

void FDeviceFeed::Packet(EChannel Channel, const uint8_t* Data, size_t Size, double Now)
{
	FReading In;
	std::optional<FCrankCount> Crank;
	switch (Channel)
	{
	case EChannel::IndoorBike: In = ParseIndoorBike(Data, Size); break;
	case EChannel::CyclingPower:
		In = ParseCyclingPower(Data, Size, Crank);
		if (Crank) { PowerCrank.Update(*Crank, Now); In.Rpm = PowerCrank.Rpm(Now); }
		break;
	case EChannel::SpeedCadence:
		Crank = ParseSpeedCadence(Data, Size);
		if (Crank) { CadenceCrank.Update(*Crank, Now); In.Rpm = CadenceCrank.Rpm(Now); }
		break;
	case EChannel::HeartRate: In = ParseHeartRate(Data, Size); break;
	case EChannel::TacxFec: In = ParseTacxFec(Data, Size); break;
	default: return;
	}
	const size_t i = size_t(Channel);
	if (In.Watts) Watts[i] = {*In.Watts, Now};
	if (In.Rpm) Rpm[i] = {*In.Rpm, Now};
	if (In.Bpm) Bpm[i] = {*In.Bpm, Now};
}

void FMixer::Add(const FDeviceFeed& Feed, double Now)
{
	// Rank per channel, in the order of EChannel; 0 is never used. Dedicated sensors beat the trainer.
	// A trainer's own FTMS or FE-C stream beats the cycling power service it offers next to it.
	static constexpr int Ranks[2][3][size_t(EChannel::Count)] = {
		{{2, 5, 0, 0, 2}, {2, 4, 5, 0, 2}, {1, 0, 0, 5, 0}},
		{{4, 3, 0, 0, 4}, {3, 2, 2, 0, 3}, {1, 0, 0, 3, 0}},
	};
	const auto Pick = [&](const FDeviceFeed::FValue* Values, int Kind, double MaxAge, int& Rank, std::optional<float>& Out)
	{
		for (size_t i = 0; i < size_t(EChannel::Count); ++i)
		{
			const int New = Ranks[Feed.bTrainer][Kind][i];
			if (New <= Rank || Now - Values[i].Time > MaxAge) continue;
			Rank = New;
			Out = Values[i].Value;
		}
	};
	Pick(Feed.Watts, 0, 3, WattsRank, Best.Watts);
	Pick(Feed.Rpm, 1, 3, RpmRank, Best.Rpm);
	Pick(Feed.Bpm, 2, 5, BpmRank, Best.Bpm);
}

Bytes FtmsRequestControl() { return {0x00}; }
Bytes FtmsStart() { return {0x07}; }
Bytes FtmsStop() { return {0x08, 0x01}; } // 1 is stop, 2 is pause
Bytes FtmsTargetPower(int Watts) { Bytes Out{0x05}; Put16(Out, ClampWatts(Watts)); return Out; }
Bytes FtmsFlatRoad() { return {0x11, 0, 0, 0, 0, 40, 51}; } // No wind, no slope, rolling 0.0040, air 0.51 kg/m

Bytes TacxTargetPower(int Watts)
{
	const int Quarters = ClampWatts(Watts) * 4;
	return TacxFrame({0x31, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, uint8_t(Quarters & 0xFF), uint8_t(Quarters >> 8)});
}
Bytes TacxFlatRoad() { return TacxFrame({0x33, 0xFF, 0xFF, 0xFF, 0xFF, 0x20, 0x4E, 0x50}); } // (0 + 200 %) / 0.01, rolling 0.004

Bytes WahooUnlock() { return {0x20, 0xEE, 0xFC}; }
Bytes WahooTargetPower(int Watts) { Bytes Out{0x42}; Put16(Out, ClampWatts(Watts)); return Out; }
Bytes WahooSimulation(float TotalKg)
{
	Bytes Out{0x43};
	Put16(Out, int(std::lround(std::clamp(TotalKg, 0.f, 655.f) * 100)));
	Put16(Out, 40); // Rolling 0.0040
	Put16(Out, 510); // Air 0.510 kg/m
	return Out;
}
Bytes WahooFlatGrade() { return {0x46, 0x00, 0x80}; } // (0 + 1) * 32768

void FControlQueue::Open(ETrainerKind InKind)
{
	*this = {};
	Kind = InKind;
	if (Kind == ETrainerKind::Ftms) Setup = {FtmsRequestControl(), FtmsStart()};
	if (Kind == ETrainerKind::Wahoo) Setup = {WahooUnlock()};
}

void FControlQueue::SetPower(int Watts)
{
	switch (Kind)
	{
	case ETrainerKind::Ftms: Resistance = {FtmsTargetPower(Watts)}; break;
	case ETrainerKind::TacxFec: Resistance = {TacxTargetPower(Watts)}; break;
	case ETrainerKind::Wahoo: Resistance = {WahooTargetPower(Watts)}; break;
	default: break;
	}
	Latest = Resistance;
}

void FControlQueue::SetFlatRoad(float RiderKg)
{
	switch (Kind)
	{
	// A trainer that cannot simulate a road would keep holding its watts, so ask for very few instead.
	case ETrainerKind::Ftms: Resistance = {bNoSimulation ? FtmsTargetPower(FErgController::MinWatts) : FtmsFlatRoad()}; break;
	case ETrainerKind::TacxFec: Resistance = {TacxFlatRoad()}; break;
	case ETrainerKind::Wahoo: Resistance = {WahooSimulation(RiderKg + 9), WahooFlatGrade()}; break; // 9 kg of bike
	default: break;
	}
	Latest = Resistance;
}

void FControlQueue::Finish(float RiderKg)
{
	SetFlatRoad(RiderKg);
	if (Kind == ETrainerKind::Ftms) Closing = {FtmsStop()};
}

Bytes FControlQueue::Next(double Now)
{
	// A lost answer must not block the queue for good.
	// Some trainers never answer at all; for those an acknowledged write has to do.
	if (bInFlight && Now - SentAt > 3) Done(bWritten && !bAnswers ? EResult::Ok : EResult::Failed);
	if (bInFlight) return {};
	// Keep trying, because the target may not change again for the whole ride, but slowly.
	if (Failures > 3 && Now - SentAt < 5) return {};
	std::deque<Bytes>& From = !Setup.empty() ? Setup : !Resistance.empty() ? Resistance : Closing;
	if (From.empty()) return {};
	bCurrentIsResistance = &From == &Resistance;
	Current = From.front();
	From.pop_front();
	bInFlight = true;
	bWritten = false;
	SentAt = Now;
	return Current;
}

void FControlQueue::OnWritten(bool bOk)
{
	if (!bInFlight) return;
	bWritten = bOk;
	// FTMS answers each command with an indication after the write; the others only acknowledge the write.
	if (!bOk) Done(EResult::Failed);
	else if (Kind != ETrainerKind::Ftms) Done(EResult::Ok);
}

void FControlQueue::OnReply(const uint8_t* Data, size_t Size)
{
	// 0x80, the command answered, the result: 1 success, 2 not supported, 3 invalid, 4 failed, 5 control not permitted.
	if (Kind != ETrainerKind::Ftms || !bInFlight || Size < 3 || Data[0] != 0x80 || Data[1] != Current[0]) return;
	bAnswers = true;
	Done(Data[2] == 1 ? EResult::Ok : Data[2] == 2 || Data[2] == 3 ? EResult::Refused : Data[2] == 5 ? EResult::NoControl : EResult::Failed);
}

void FControlQueue::OnLostControl()
{
	if (Kind != ETrainerKind::Ftms) return;
	// Still setting up: control is about to be asked for anyway.
	if (Setup.empty() && !(bInFlight && Current[0] == 0)) Setup = {FtmsRequestControl()};
	if (Resistance.empty() && Closing.empty()) Resistance = Latest;
}

void FControlQueue::Done(EResult Result)
{
	bInFlight = false;
	if (Result == EResult::Ok)
	{
		// Being granted control proves nothing yet: a trainer may grant it and still refuse every target.
		if (bCurrentIsResistance) Failures = 0;
		return;
	}
	if (Result == EResult::Refused)
	{
		// The same bytes would be refused again.
		if (Current[0] == 0x11 && !bNoSimulation)
		{
			bNoSimulation = true;
			if (Resistance.empty()) Latest = Resistance = {FtmsTargetPower(FErgController::MinWatts)};
		}
		return;
	}
	++Failures;
	// Another app took control, or it was never granted: ask again.
	if (Result == EResult::NoControl && Setup.empty() && Current[0] != 0) Setup = {FtmsRequestControl()};
	// Retry resistance unless a newer value is waiting.
	if (bCurrentIsResistance && Resistance.empty()) Resistance.push_front(Current);
}

void FErgController::Set(bool bInOn, int InWatts)
{
	InWatts = std::clamp(InWatts, MinWatts, MaxWatts);
	if (bInOn && !bOn) bRestart = true;
	if (bInOn && InWatts != Goal) Rate = std::abs(InWatts - Level) / 3;
	if (!bInOn) { bReleased = false; SlowFor = 0; }
	bOn = bInOn;
	Goal = InWatts;
}

FErgController::FCommand FErgController::Tick(double DeltaTime, const FReading& Rider)
{
	// A loading hitch must not count as three seconds of standing still.
	DeltaTime = std::clamp(DeltaTime, 0.0, 0.25);
	SinceSent += DeltaTime;
	const float Watts = Rider.Watts.value_or(0);

	if (bOn)
	{
		// Some trainers always report 0 rpm. If there is power, the cadence is wrong, so judge by power instead.
		const bool bCadence = Rider.Rpm && !(*Rider.Rpm < 1 && Watts > 40);
		SlowFor = (bCadence ? *Rider.Rpm < 40 : Watts < 10) ? SlowFor + DeltaTime : 0;
		if (!bReleased && SlowFor >= 3) bReleased = true;
		else if (bReleased && (bCadence ? *Rider.Rpm > 50 : Watts > 30)) { bReleased = false; bRestart = true; }

		if (bRestart)
		{
			// Start the ramp at what the rider is doing now.
			Level = std::clamp<double>(Watts, MinWatts, MaxWatts);
			Rate = std::abs(Goal - Level) / 3;
			bRestart = false;
		}
		if (!bReleased)
		{
			const double Step = Rate * DeltaTime;
			Level = Level < Goal ? std::min<double>(Goal, Level + Step) : std::max<double>(Goal, Level - Step);
		}
	}

	FCommand Want{ECommand::FlatRoad, 0};
	if (bOn && !bReleased) Want = {ECommand::Power, int(std::lround(Level))};
	if ((Want.Type == Sent.Type && Want.Watts == Sent.Watts) || SinceSent < 0.5) return {};
	Sent = Want;
	SinceSent = 0;
	return Want;
}
}
