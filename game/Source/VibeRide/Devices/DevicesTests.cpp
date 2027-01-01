#include "CoreMinimal.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "RideSession.h"
#include "SimRider.h"
#include "TrainerSubsystem.h"
#include "Watch.h"
#include "Engine/GameInstance.h"
#include "Subsystems/SubsystemCollection.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

using namespace Bike;

#define BIKE_TEST(Class, Name) IMPLEMENT_SIMPLE_AUTOMATION_TEST(Class, "VibeRide.Devices." Name, EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

static float ValueOf(const std::optional<float>& Value) { return Value.value_or(-1.f); }
static FString HexOf(const Bytes& Data) { return BytesToHex(Data.data(), Data.size()); }

/** The simulated rider wired up like in the game, without a game. */
struct FBench
{
	FSimRider Rider{7};
	FDeviceFeed Feed{true};
	FControlQueue Queue;
	FErgController Erg;
	double Now = 0;
	int32 BikePackets = 0, HeartPackets = 0;
	TArray<double> Sent;
	FReading Live;

	FBench() { Queue.Open(ETrainerKind::Ftms); }
	void Tick(double DeltaTime)
	{
		Now += DeltaTime;
		Rider.Tick(DeltaTime, [this](EChannel Channel, const Bytes& Data)
		{
			(Channel == EChannel::HeartRate ? HeartPackets : BikePackets)++;
			Feed.Packet(Channel, Data.data(), Data.size(), Now);
		});
		FMixer Mixer;
		Mixer.Add(Feed, Now);
		Live = Mixer.Best;
		const FErgController::FCommand Command = Erg.Tick(DeltaTime, Live);
		if (Command.Type != FErgController::ECommand::None) Sent.Add(Now);
		if (Command.Type == FErgController::ECommand::Power) Queue.SetPower(Command.Watts);
		if (Command.Type == FErgController::ECommand::FlatRoad) Queue.SetFlatRoad(75);
		for (Bytes Data = Queue.Next(Now); !Data.empty(); Data = Queue.Next(Now))
		{
			Queue.OnWritten(true);
			const Bytes Reply = Rider.Write(Data);
			Queue.OnReply(Reply.data(), Reply.size());
		}
	}
	void Run(double Seconds) { for (int32 i = 0; i < FMath::RoundToInt(Seconds * 60); ++i) Tick(1 / 60.0); }
};

BIKE_TEST(FWatchMessageTest, "Watch.Message")
bool FWatchMessageTest::RunTest(const FString&)
{
	// The same bytes are made in watch/Tests/WatchTests.swift.
	const uint8 Raw[] = {1, 142, 3, 1, 4, 3, 2, 1, 0x2C, 1, 0x59, 2, 2};
	const std::optional<FWatchMessage> In = FWatchMessage::Parse(Raw, sizeof(Raw));
	if (!TestTrue("Understood", In.has_value())) return false;
	TestEqual("Bpm", In->Bpm, 142);
	TestEqual("Age", In->Age, 3);
	TestTrue("Wrist down", In->bAsleep);
	TestEqual("Start", In->Start, 0x01020304u);
	TestEqual("Number", In->Number, 300);
	TestEqual("Elapsed", In->Elapsed, 601);
	TestEqual("Drops", In->Drops, 2);
	TestTrue("Fresh", In->IsFresh());
	TestFalse("Too short", FWatchMessage::Parse(Raw, 12).has_value());
	return true;
}

BIKE_TEST(FWatchMeterTest, "Watch.Meter")
bool FWatchMeterTest::RunTest(const FString&)
{
	FWatchMeter Meter;
	FWatchMessage In;
	In.Bpm = 120; In.Age = 2; In.Start = 5;
	TArray<FString> Lines;
	// Ten minutes, with 20 s away in the middle.
	for (int32 i = 1; i <= 300; ++i)
	{
		if (i > 150 && i < 160) continue;
		In.Number = i; In.Elapsed = i * 2; In.Drops = i >= 160;
		Lines.Append(Meter.Arrive(In, 1000 + i * 2));
	}
	TestEqual("One silence", Lines.FilterByPredicate([](const FString& L) { return L.StartsWith(TEXT("Silence of 20.0 s, 9 messages lost, 1 drops")); }).Num(), 1);
	TestTrue("Minutes", Lines.FilterByPredicate([](const FString& L) { return L.StartsWith(TEXT("Minute")); }).Num() >= 9);
	TestTrue("Summary", Meter.Summary().Contains(TEXT("291 messages, 9 lost, 1 silences")));
	In.Start = 6;
	TestTrue("A new session starts over", Meter.Arrive(In, 5000)[0].StartsWith(TEXT("Before")));
	return true;
}

BIKE_TEST(FBikeIndoorTest, "Protocol.IndoorBike")
bool FBikeIndoorTest::RunTest(const FString&)
{
	const auto Parse = [](const Bytes& Data) { return ParseIndoorBike(Data.data(), Data.size()); };
	FReading In = Parse({0x44, 0x00, 0xB8, 0x0B, 0xB4, 0x00, 0xFA, 0x00});
	TestEqual("Cadence", ValueOf(In.Rpm), 90.f);
	TestEqual("Power", ValueOf(In.Watts), 250.f);
	TestFalse("No heart rate", In.Bpm.has_value());

	// Recorded from a trainer, in the tests of Flux.
	In = Parse({0x54, 0x08, 0xB9, 0x06, 0xB0, 0x00, 0x86, 0x0D, 0x00, 0x45, 0x00, 0x20, 0x01});
	TestEqual("Recorded cadence", ValueOf(In.Rpm), 88.f);
	TestEqual("Recorded power", ValueOf(In.Watts), 69.f);

	// Every field present, 16-bit resistance.
	const Bytes All{0xFE, 0x1F, 1, 1, 2, 2, 0xB5, 0x00, 3, 3, 4, 4, 4, 5, 5, 0x2C, 0x01, 6, 6, 7, 7, 7, 7, 7, 0x96, 8, 9, 9, 10, 10};
	In = Parse(All);
	TestEqual("Half turns", ValueOf(In.Rpm), 90.5f);
	TestEqual("Power behind 16-bit resistance", ValueOf(In.Watts), 300.f);
	TestEqual("Heart rate", ValueOf(In.Bpm), 150.f);
	// The same with 8-bit resistance, as in the newer layout.
	Bytes Short = All;
	Short.erase(Short.begin() + 13);
	In = Parse(Short);
	TestEqual("Power behind 8-bit resistance", ValueOf(In.Watts), 300.f);
	TestEqual("Heart rate behind 8-bit resistance", ValueOf(In.Bpm), 150.f);

	// Bit 0 set means there is no speed field.
	In = Parse({0x45, 0x00, 0xB4, 0x00, 0xFA, 0x00});
	TestEqual("Cadence without speed", ValueOf(In.Rpm), 90.f);
	TestEqual("Power without speed", ValueOf(In.Watts), 250.f);
	TestEqual("Negative power is no power", ValueOf(Parse({0x41, 0x00, 0xFB, 0xFF}).Watts), 0.f);
	In = Parse({0x44, 0x00, 0xB8, 0x0B, 0xB4, 0x00, 0xFA});
	TestEqual("Cut off packet keeps cadence", ValueOf(In.Rpm), 90.f);
	TestFalse("Cut off power is dropped", In.Watts.has_value());
	TestFalse("Empty packet", ParseIndoorBike(nullptr, 0).Watts.has_value());
	return true;
}

BIKE_TEST(FBikeSensorTest, "Protocol.Sensors")
bool FBikeSensorTest::RunTest(const FString&)
{
	// This vector is from the tests of pycycling.
	const Bytes Power{0x30, 0x00, 0xD2, 0x04, 0xFF, 0xFF, 0xFF, 0xFF, 0x03, 0x3F, 0xFF, 0x07, 0xE7, 0x0F};
	std::optional<FCrankCount> Crank;
	TestEqual("Cycling power", ValueOf(ParseCyclingPower(Power.data(), Power.size(), Crank).Watts), 1234.f);
	if (TestTrue("Crank data", Crank.has_value()))
	{
		TestEqual("Crank turns", int32(Crank->Turns), 2047);
		TestEqual("Crank time", int32(Crank->Time), 4071);
	}
	const Bytes Balance{0x25, 0x00, 0x64, 0x00, 0x32, 0x10, 0x20, 0x05, 0x00, 0x00, 0x04};
	Crank.reset();
	ParseCyclingPower(Balance.data(), Balance.size(), Crank);
	TestTrue("Crank data behind balance and torque", Crank && Crank->Turns == 5 && Crank->Time == 1024);

	const Bytes Csc{0x03, 0xFF, 0xFF, 0xFF, 0xFF, 0x03, 0x3F, 0xFF, 0x07, 0xE7, 0x0F};
	Crank = ParseSpeedCadence(Csc.data(), Csc.size());
	TestTrue("CSC", Crank && Crank->Turns == 2047 && Crank->Time == 4071);

	const Bytes Heart8{0x00, 0x2A}, Heart16{0x01, 0x2C, 0x01}, Heart0{0x00, 0x00};
	TestEqual("8-bit heart rate", ValueOf(ParseHeartRate(Heart8.data(), 2).Bpm), 42.f);
	TestEqual("16-bit heart rate", ValueOf(ParseHeartRate(Heart16.data(), 3).Bpm), 300.f);
	TestFalse("No contact", ParseHeartRate(Heart0.data(), 2).Bpm.has_value());

	const Bytes Tacx{0xA4, 0x09, 0x4E, 0x05, 0x19, 0x01, 0x5A, 0x00, 0x00, 0x2C, 0x61, 0x30, 0x00};
	TestEqual("Tacx power is 12 bits", ValueOf(ParseTacxFec(Tacx.data(), Tacx.size()).Watts), 300.f);
	TestEqual("Tacx cadence", ValueOf(ParseTacxFec(Tacx.data(), Tacx.size()).Rpm), 90.f);
	return true;
}

BIKE_TEST(FBikeCrankTest, "Protocol.CrankCadence")
bool FBikeCrankTest::RunTest(const FString&)
{
	FCrankMeter Meter;
	Meter.Update({65535, 65000}, 0);
	TestEqual("One sample is no cadence yet", Meter.Rpm(0), 0.f);
	// Two turns in 1365 ticks, with both counters wrapping.
	Meter.Update({1, uint16(65000 + 1365)}, 1.3);
	TestEqual("90 rpm over the wrap", Meter.Rpm(1.3), 90.f, 0.1f);
	Meter.Update({1, uint16(65000 + 1365)}, 3);
	TestEqual("Holds between turns", Meter.Rpm(3), 90.f, 0.1f);
	TestEqual("Stops after 3 s", Meter.Rpm(4.4), 0.f);
	Meter.Update({2, 100}, 90);
	TestEqual("First turn after a stop", Meter.Rpm(90), 0.f);
	Meter.Update({3, 1124}, 91);
	TestEqual("60 rpm again", Meter.Rpm(91), 60.f, 0.1f);
	return true;
}

BIKE_TEST(FBikeCommandTest, "Protocol.Commands")
bool FBikeCommandTest::RunTest(const FString&)
{
	TestEqual("FTMS power", HexOf(FtmsTargetPower(250)), TEXT("05FA00"));
	TestEqual("FTMS flat road", HexOf(FtmsFlatRoad()), TEXT("11000000002833"));
	TestEqual("FTMS stop", HexOf(FtmsStop()), TEXT("0801"));
	TestEqual("Tacx power", HexOf(TacxTargetPower(200)), TEXT("A4094F0531FFFFFFFFFF20030A"));
	TestEqual("Tacx flat road", HexOf(TacxFlatRoad()), TEXT("A4094F0533FFFFFFFF204E50EA"));
	TestEqual("Wahoo unlock", HexOf(WahooUnlock()), TEXT("20EEFC"));
	TestEqual("Wahoo power", HexOf(WahooTargetPower(200)), TEXT("42C800"));
	TestEqual("Wahoo flat road", HexOf(WahooFlatGrade()), TEXT("460080"));
	return true;
}

BIKE_TEST(FBikeQueueTest, "Control.Queue")
bool FBikeQueueTest::RunTest(const FString&)
{
	FControlQueue Queue;
	const auto Reply = [&](uint8 Op, uint8 Result) { const uint8 Data[] = {0x80, Op, Result}; Queue.OnReply(Data, 3); };
	Queue.Open(ETrainerKind::Ftms);
	Queue.SetPower(100);
	TestEqual("Control first", HexOf(Queue.Next(0)), TEXT("00"));
	Queue.OnWritten(true);
	TestTrue("Waits for the indication", Queue.Next(1).empty());
	Reply(0, 1);
	TestEqual("Then start", HexOf(Queue.Next(1)), TEXT("07"));
	Queue.SetPower(150);
	Queue.SetPower(200);
	Reply(7, 1);
	TestEqual("Only the newest power", HexOf(Queue.Next(2)), TEXT("05C800"));
	Reply(5, 5);
	TestEqual("Lost control: ask again", HexOf(Queue.Next(2)), TEXT("00"));
	Reply(0, 1);
	TestEqual("And repeat the power", HexOf(Queue.Next(2)), TEXT("05C800"));
	TestTrue("Still waiting", Queue.Next(4).empty());
	TestEqual("A lost answer does not block", HexOf(Queue.Next(5.5)), TEXT("05C800"));
	Reply(5, 1);
	Queue.Finish(75);
	TestEqual("Flat road before the end", HexOf(Queue.Next(6)), TEXT("11000000002833"));
	Reply(0x11, 1);
	TestEqual("End", HexOf(Queue.Next(6)), TEXT("0801"));
	Reply(8, 1);
	TestTrue("Done", Queue.IsIdle());
	return true;
}

/** A trainer that refuses must not end up without a target for the rest of the ride. */
BIKE_TEST(FBikeStubbornTest, "Control.Stubborn")
bool FBikeStubbornTest::RunTest(const FString&)
{
	FControlQueue Queue;
	int32 Sent = 0;
	Bytes Last;
	const auto Run = [&](double From, double To, TFunction<uint8(uint8)> Answer)
	{
		for (double Now = From; Now < To; Now += 0.05)
		{
			const Bytes Command = Queue.Next(Now);
			if (Command.empty()) continue;
			++Sent;
			Last = Command;
			Queue.OnWritten(true);
			const uint8 Result = Answer(Command[0]);
			if (!Result) continue;
			const uint8 Data[] = {0x80, Command[0], Result};
			Queue.OnReply(Data, 3);
		}
	};
	const auto Agree = [](uint8) -> uint8 { return 1; };

	// Grants control, and refuses the target all the same.
	Queue.Open(ETrainerKind::Ftms);
	Queue.SetPower(150);
	Run(0, 60, [](uint8 Op) -> uint8 { return Op == 5 ? 5 : 1; });
	TestTrue("Keeps asking, but slowly", Sent > 10 && Sent < 40);
	Run(60, 80, Agree);
	TestEqual("The target arrives in the end", HexOf(Last), TEXT("059600"));
	TestTrue("And then it is quiet", Queue.IsIdle());

	Sent = 0;
	Queue.OnLostControl();
	Run(80, 90, Agree);
	TestTrue("Taken over: control and the target again", Sent == 2 && HexOf(Last) == TEXT("059600"));

	Queue.SetFlatRoad(75);
	Run(90, 100, [](uint8 Op) -> uint8 { return Op == 0x11 ? 2 : 1; });
	TestEqual("No simulation: few watts instead", HexOf(Last), TEXT("051E00"));

	// Acknowledges writes, never answers.
	Queue.Open(ETrainerKind::Ftms);
	Queue.SetPower(150);
	Sent = 0;
	Run(100, 160, [](uint8) -> uint8 { return 0; });
	TestTrue("Silent trainer gets each command once", Sent == 3 && Queue.IsIdle());
	return true;
}

BIKE_TEST(FBikeKeypadTest, "Protocol.Keypad")
bool FBikeKeypadTest::RunTest(const FString&)
{
	const auto Parse = [](const Bytes& Data) { return ParseRideKeypad(Data.data(), Data.size()); };
	const auto Is = [&](const Bytes& Data, uint32 Want) { const auto Got = Parse(Data); return Got && *Got == Want; };
	TestTrue("Nothing pressed", Is({0x23, 0x08, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F}, 0));
	TestTrue("Left", Is({0x23, 0x08, 0xFE, 0xFF, 0xFF, 0xFF, 0x0F}, 0x1));
	TestTrue("A and on/off right", Is({0x23, 0x08, 0xEF, 0xFF, 0xFD, 0xFF, 0x0F}, 0x8010));
	TestTrue("As a negative int32", Is({0x23, 0x08, 0xEF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01}, 0x10));

	// Two paddles: location 0 without a value, location 1 at -100.
	const Bytes Paddles{0x23, 0x08, 0xDF, 0xFF, 0xFF, 0xFF, 0x0F, 0x1A, 0x02, 0x08, 0x00, 0x1A, 0x05, 0x08, 0x01, 0x10, 0xC7, 0x01};
	TestTrue("B with the right lever", Is(Paddles, 0x20020));
	// As the player's handlebar sends it: four in one field, here the left one at 50 and the right one at 10.
	const auto Pulled = [](uint8_t Left, uint8_t Right) { return Bytes{0x23, 0x08, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 0x12, 0x18, 0x0A, 0x04, 0x08, 0x00, 0x10, Left, 0x0A, 0x04, 0x08, 0x01, 0x10, Right, 0x0A, 0x04, 0x08, 0x02, 0x10, 0x64, 0x0A, 0x04, 0x08, 0x03, 0x10, 0x00}; };
	TestTrue("Levers at rest", Is(Pulled(0, 0), 0));
	TestTrue("Left lever", Is(Pulled(100, 20), 0x10000));
	const auto After = [&](uint8_t Left, uint32 Before) { const Bytes Data = Pulled(Left, 0); return *ParseRideKeypad(Data.data(), Data.size(), Before); };
	TestTrue("Not far enough", After(60, 0) == 0);
	TestTrue("Not back enough", After(60, 0x10000) == 0x10000);
	TestTrue("Back", After(20, 0x10000) == 0);
	TestTrue("Paddles first", Is({0x23, 0x1A, 0x04, 0x08, 0x01, 0x10, 0x08, 0x08, 0xDF, 0xFF, 0xFF, 0xFF, 0x0F}, 0x20));
	TestFalse("Paddles only", Parse({0x23, 0x1A, 0x04, 0x08, 0x01, 0x10, 0x08}).has_value());
	for (size_t Size = 0; Size <= Paddles.size(); ++Size)
	{
		// Copied, so that reading past the end would be a real overrun.
		const auto Got = Parse(Bytes(Paddles.begin(), Paddles.begin() + Size));
		TestTrue(FString::Printf(TEXT("Cut off at %d"), int32(Size)), Size < 7 ? !Got : Got && *Got == (Size < Paddles.size() ? 0x20 : 0x20020));
	}

	TestFalse("Idle message", Parse({0x15, 0x08, 0x00}).has_value());
	TestFalse("Endless number", Parse(Bytes(40, 0xFF)).has_value());
	TestFalse("Endless bitmap", Parse({0x23, 0x08, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01}).has_value());
	TestFalse("Huge length", Parse({0x23, 0x1A, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01, 0x08, 0x00}).has_value());
	FRandomStream Random(3);
	for (int32 i = 0; i < 20000; ++i)
	{
		Bytes Noise(Random.RandRange(1, 24));
		for (uint8_t& Byte : Noise) Byte = uint8_t(Random.RandRange(0, 255));
		Noise[0] = 0x23;
		const auto Got = Parse(Noise);
		if (Got && *Got > 0xFFFF) AddError(TEXT("Unknown buttons from noise"));
	}

	const Bytes Left{0x4A, 0x09, 0x08, 0x12}, Right{0x4A, 0x09, 0x07}, Other{0x4C, 0x00, 0x08};
	TestTrue("Left half", IsRideHandlebar(Left.data(), Left.size()));
	TestFalse("Not the right half, others, or nothing", IsRideHandlebar(Right.data(), 3) || IsRideHandlebar(Other.data(), 3) || IsRideHandlebar(Left.data(), 2) || IsRideHandlebar(nullptr, 0));
	return true;
}

BIKE_TEST(FBikeErgTest, "Control.Erg")
bool FBikeErgTest::RunTest(const FString&)
{
	using ECommand = FErgController::ECommand;
	FErgController Erg;
	FReading Rider;
	Rider.Watts = 100.f;
	Rider.Rpm = 90.f;
	double Now = 0, LastSent = -1;
	FErgController::FCommand Last;
	const auto Run = [&](double Seconds)
	{
		for (int32 i = 0; i < FMath::RoundToInt(Seconds * 50); ++i)
		{
			Now += 0.02;
			const FErgController::FCommand Command = Erg.Tick(0.02, Rider);
			if (Command.Type == ECommand::None) continue;
			TestTrue("At most two commands per second", Now - LastSent > 0.49);
			LastSent = Now;
			Last = Command;
		}
	};
	Run(1);
	TestTrue("Flat road while off", Last.Type == ECommand::FlatRoad);
	Erg.Set(true, 220);
	Run(1.5);
	TestTrue("Ramping", Last.Type == ECommand::Power && Last.Watts > 110 && Last.Watts < 210);
	Run(2.5);
	TestEqual("On target", Last.Watts, 220);
	const double Settled = LastSent;
	Run(10);
	TestEqual("Silent while nothing changes", LastSent, Settled);

	Rider.Rpm = 45.f;
	Run(10);
	TestFalse("Slow legs are held", Erg.Released());
	Rider.Rpm = 35.f;
	Run(2.8);
	TestFalse("Not released yet", Erg.Released());
	Run(1);
	TestTrue("Released", Erg.Released() && Last.Type == ECommand::FlatRoad);
	Rider.Rpm = 45.f;
	Run(5);
	TestTrue("45 rpm is not enough", Erg.Released());
	Rider.Rpm = 65.f;
	Run(1);
	TestTrue("Back, and ramping up", !Erg.Released() && Last.Type == ECommand::Power && Last.Watts < 190);
	Run(3);
	TestEqual("On target again", Last.Watts, 220);

	Rider.Rpm = 0.f;
	Rider.Watts = 200.f;
	Run(5);
	TestFalse("A trainer that always says 0 rpm is not a stop", Erg.Released());
	Erg.Set(true, 5000);
	Run(5);
	TestEqual("Upper limit", Last.Watts, 600);
	Erg.Set(true, 1);
	Run(5);
	TestEqual("Lower limit", Last.Watts, 30);
	Erg.Set(false, 0);
	Run(1);
	TestTrue("Off is a flat road", Last.Type == ECommand::FlatRoad);
	return true;
}

BIKE_TEST(FBikeMixerTest, "Control.SourcePriority")
bool FBikeMixerTest::RunTest(const FString&)
{
	FDeviceFeed Trainer(true), Meter, Strap;
	const Bytes Bike{0x44, 0x02, 0, 0, 0xB4, 0x00, 0xC8, 0x00, 0x64}, Power{0x00, 0x00, 0xD2, 0x00}, Heart{0x00, 0x96};
	Trainer.Packet(EChannel::IndoorBike, Bike.data(), Bike.size(), 10);
	Meter.Packet(EChannel::CyclingPower, Power.data(), Power.size(), 8);
	Strap.Packet(EChannel::HeartRate, Heart.data(), Heart.size(), 10);
	const auto At = [&](double Now) { FMixer Mixer; Mixer.Add(Trainer, Now); Mixer.Add(Meter, Now); Mixer.Add(Strap, Now); return Mixer.Best; };
	TestEqual("Power meter first", ValueOf(At(10).Watts), 210.f);
	TestEqual("Strap first", ValueOf(At(10).Bpm), 150.f);
	TestEqual("Cadence from the trainer", ValueOf(At(10).Rpm), 90.f);
	TestEqual("Trainer once the meter is silent", ValueOf(At(12).Watts), 200.f);
	TestFalse("Stale data is dropped", At(20).Watts || At(20).Rpm || At(20).Bpm);
	return true;
}

BIKE_TEST(FBikeSimulatorTest, "Simulator")
bool FBikeSimulatorTest::RunTest(const FString&)
{
	FBench Bench;
	TestTrue("Starts in auto mode", Bench.Rider.IsAuto());
	Bench.Erg.Set(true, 240);
	Bench.Run(10);
	TestEqual("4 Hz", float(Bench.BikePackets), 40.f, 1.f);
	TestEqual("1 Hz", float(Bench.HeartPackets), 10.f, 1.f);
	const float EarlyBpm = ValueOf(Bench.Live.Bpm);
	double Sum = 0;
	float Fastest = 0;
	for (int32 i = 0; i < 120; ++i)
	{
		Bench.Run(1);
		Sum += ValueOf(Bench.Live.Watts);
		Fastest = FMath::Max(Fastest, ValueOf(Bench.Live.Rpm));
	}
	TestEqual("Average reaches the target", float(Sum / 120), 240.f, 5.f);
	TestTrue("Surges", Fastest > 100);
	TestTrue("The heart follows slowly", EarlyBpm < 130 && ValueOf(Bench.Live.Bpm) > 160);

	Bench.Rider.Force(333, 91.5f, 171);
	Bench.Tick(0);
	TestTrue("Forced at once", ValueOf(Bench.Live.Watts) == 333 && ValueOf(Bench.Live.Rpm) == 91.5f && ValueOf(Bench.Live.Bpm) == 171);
	Bench.Run(20);
	TestTrue("And held", ValueOf(Bench.Live.Watts) == 333 && ValueOf(Bench.Live.Bpm) == 171);

	// Stop pedalling in ERG: resistance lets go, and comes back with the legs.
	Bench.Rider.NudgeCadence(-200);
	Bench.Run(12);
	TestTrue("Released on stopping", Bench.Erg.Released());
	Bench.Rider.NudgeCadence(90);
	Bench.Run(15);
	TestFalse("Held again", Bench.Erg.Released());
	TestEqual("Back on target", ValueOf(Bench.Live.Watts), 240.f, 25.f);

	Bench.Erg.Set(false, 0);
	Bench.Rider.SetAuto(false);
	Bench.Rider.Force(120, 90, 120);
	Bench.Rider.NudgeEffort(30);
	Bench.Run(20);
	TestEqual("Free riding follows effort", ValueOf(Bench.Live.Watts), 150.f, 20.f);
	return true;
}

/** The real subsystem, as the game uses it. The editor has no Bluetooth text, so this also proves that scanning is refused there. */
BIKE_TEST(FBikeSubsystemTest, "Subsystem")
bool FBikeSubsystemTest::RunTest(const FString&)
{
	UTrainerSubsystem* Trainer = NewObject<UTrainerSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
	FSubsystemCollection<UGameInstanceSubsystem> Collection;
	Trainer->Initialize(Collection);
	TestTrue("Simulator in auto mode", Trainer->Source() == ETrainerSource::Simulator && Trainer->SimAuto() && Trainer->CanControl());
	if (!Trainer->BluetoothAvailable())
	{
		Trainer->StartScan();
		TestFalse("No scan without permission text", Trainer->IsScanning());
		TestTrue("Says what to do", Trainer->BluetoothStatus().Contains(TEXT("packaged")));
	}
	Trainer->SimForce(222, 88, 144);
	TestTrue("Forced in the same frame", Trainer->Live().Watts == 222 && Trainer->Live().Rpm == 88 && Trainer->Live().Bpm == 144);
	Trainer->SimNudgeEffort(0);
	for (int32 i = 0; i < 900; ++i)
	{
		Trainer->SetErg(true, 180);
		Trainer->Tick(1 / 60.f);
	}
	TestEqual("ERG holds", Trainer->Live().Watts, 180.f, 20.f);
	TestFalse("Not released", Trainer->ErgReleased());
	Trainer->SetSource(ETrainerSource::Bluetooth);
	Trainer->Tick(1 / 60.f);
	TestFalse("Nothing connected", Trainer->Live().bHasPower || Trainer->CanControl());

	const FString Nobody = TEXT("00000000-0000-0000-0000-000000000000");
	const bool bRemembered = Trainer->HasRemembered();
	Trainer->Connect(Nobody);
	TestEqual("Only devices on the list are remembered", Trainer->HasRemembered(), bRemembered);

	TArray<TPair<uint32, uint32>> Changes;
	Trainer->OnButtons = [&](uint32 Before, uint32 Now) { Changes.Emplace(Before, Now); };
	TestFalse("No buttons yet", Trainer->ButtonsReady());
	const uint32 A = uint32(ERideButton::A), Both = A | uint32(ERideButton::OnOffR);
	for (const uint32 Now : {A, A, Both, 0u}) Trainer->SimButtons(Now);
	TestTrue("Each change once, in order", Changes == TArray<TPair<uint32, uint32>>{{0, A}, {A, Both}, {Both, 0}});
	TestTrue("Buttons ready", Trainer->ButtonsReady() && Trainer->Buttons() == 0);
	Trainer->Deinitialize();
	Trainer->Tick(1 / 60.f);
	TestTrue("Safe after the end", Trainer->Devices().IsEmpty() && !Trainer->CanControl());
	return true;
}

BIKE_TEST(FBikeRememberTest, "Remembered")
bool FBikeRememberTest::RunTest(const FString&)
{
	const TCHAR *Section = TEXT("VibeRide.Devices"), *Key = TEXT("Remembered");
	TArray<FString> Mine;
	GConfig->GetArray(Section, Key, Mine, GGameUserSettingsIni);
	const FString One = TEXT("11111111-0000-0000-0000-000000000000"), Two = TEXT("22222222-0000-0000-0000-000000000000");
	GConfig->SetArray(Section, Key, {One, Two}, GGameUserSettingsIni);
	const auto Make = []
	{
		UTrainerSubsystem* Trainer = NewObject<UTrainerSubsystem>(NewObject<UGameInstance>(GetTransientPackage()));
		FSubsystemCollection<UGameInstanceSubsystem> Collection;
		Trainer->Initialize(Collection);
		return Trainer;
	};
	UTrainerSubsystem* Trainer = Make();
	TestTrue("Loaded", Trainer->HasRemembered());
	if (!Trainer->BluetoothAvailable())
	{
		Trainer->Reconnect();
		TestTrue("No Bluetooth without permission text", Trainer->Devices().IsEmpty());
	}
	Trainer->Disconnect(One);
	TestTrue("One left", Trainer->HasRemembered());
	Trainer->Deinitialize();
	Trainer = Make();
	TestTrue("Quitting forgets nothing", Trainer->HasRemembered());
	Trainer->Disconnect(Two);
	TestFalse("Forgotten", Trainer->HasRemembered());
	Trainer->Deinitialize();
	Trainer = Make();
	TestFalse("For good", Trainer->HasRemembered());
	Trainer->Deinitialize();
	GConfig->SetArray(Section, Key, Mine, GGameUserSettingsIni);
	GConfig->Flush(false, GGameUserSettingsIni);
	return true;
}

struct FRideSessionTest
{
	static FString Save(const FRideSession& Session, const FString& Folder) { return Session.SaveTcxIn(Folder); }
};

BIKE_TEST(FRideNumbersTest, "Ride.Numbers")
bool FRideNumbersTest::RunTest(const FString&)
{
	FRideSample Sample;
	Sample.bHasPower = Sample.bHasCadence = Sample.bHasHeartRate = true;
	Sample.Watts = 200;
	Sample.Rpm = 90;
	Sample.Bpm = 150;
	FRideSession Session;
	Session.Reset();
	for (int32 i = 0; i < 3600 * 30; ++i) Session.Tick(1 / 30.f, Sample);
	const FRideStats& Stats = Session.Stats();
	TestEqual("An hour", Stats.Seconds, 3600.0, 0.5);
	TestEqual("Energy", Stats.Kilojoules, 720.f, 0.5f);
	TestEqual("Watts", Stats.AvgWatts, 200.f, 0.01f);
	// Coasting without a strap: only the watts go down.
	Sample = {};
	Sample.bHasPower = Sample.bHasCadence = true;
	for (int32 i = 0; i < 3600; ++i) Session.Tick(1, Sample);
	TestEqual("Watts with coasting", Stats.AvgWatts, 100.f, 0.1f);
	TestEqual("Rpm without coasting", Stats.AvgRpm, 90.f, 0.01f);
	TestEqual("Bpm without gaps", Stats.AvgBpm, 150.f, 0.01f);
	Session.Reset();
	TestTrue("Reset", Stats.Seconds == 0 && Stats.Kilojoules == 0);
	return true;
}

BIKE_TEST(FRideTcxTest, "Ride.Tcx")
bool FRideTcxTest::RunTest(const FString&)
{
	FRideSession Session;
	Session.Reset();
	TestTrue("Nothing to save", Session.SaveTcx().IsEmpty());
	FRideSample Sample;
	Sample.bHasPower = Sample.bHasCadence = true;
	for (int32 i = 0; i < 90; ++i)
	{
		Sample.Watts = 150 + i;
		Sample.Rpm = 85;
		// The strap wakes up late.
		Sample.bHasHeartRate = i > 30;
		Sample.Bpm = Sample.bHasHeartRate ? 140 : 0;
		Session.Tick(1, Sample);
	}
	// The strap drops out halfway through a second.
	Session.Tick(0.5f, Sample);
	Sample.bHasHeartRate = false;
	Sample.Bpm = 0;
	Session.Tick(0.5f, Sample);
	const FString Path = FRideSessionTest::Save(Session, FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Automation")));
	FString Text;
	if (!TestTrue("Saved", FFileHelper::LoadFileToString(Text, *Path))) return false;
	int32 Code = -1;
	FString Out, Errors;
	FPlatformProcess::ExecProcess(TEXT("/usr/bin/xmllint"), *FString::Printf(TEXT("--noout \"%s\""), *Path), &Code, &Out, &Errors);
	TestEqual("Well-formed: " + Errors, Code, 0);
	int32 Count = 0, At = -1;
	while ((At = Text.Find(TEXT("<Trackpoint>"), ESearchCase::CaseSensitive, ESearchDir::FromStart, At + 1)) != INDEX_NONE) ++Count;
	TestEqual("One point per second", Count, 91);
	TestTrue("Sport", Text.Contains(TEXT("<Activity Sport=\"Biking\">")));
	TestTrue("Watts", Text.Contains(TEXT("<ns3:Watts>239</ns3:Watts>")));
	TestTrue("The schema wants a distance", Text.Contains(TEXT("<DistanceMeters>0</DistanceMeters><Calories>")));
	TestFalse("Half a second of heart rate is not half a heart rate", Text.Contains(TEXT("<HeartRateBpm><Value>70<")));
	TestFalse("No zero heart rate", Text.Contains(TEXT("<HeartRateBpm><Value>0<")));
	IFileManager::Get().Move(*(FPaths::GetPath(Path) / TEXT("last.tcx")), *Path);
	return true;
}
#endif
