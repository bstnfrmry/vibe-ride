#include "App/Ride.h"
#include "Misc/AutomationTest.h"
#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVibeRideRideTest, "VibeRide.App.Ride", EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FVibeRideRideTest::RunTest(const FString&)
{
	FTargets T;
	T.Minutes = 10; T.Watts = 200; T.RpmLow = 80; T.RpmHigh = 95; T.MaxBpm = 160;
	auto At = [](float W, float R, float B) { FRideSample S; S.Watts = W; S.Rpm = R; S.Bpm = B; S.bHasPower = S.bHasCadence = S.bHasHeartRate = true; return S; };
	FRide Ride;
	auto Go = [&](float Seconds, const FRideSample& S) { for (int32 i = 0; i < FMath::RoundToInt(Seconds * 30); ++i) Ride.Tick(1 / 30.f, S); };

	Ride.Start(T);
	Go(10, At(0, 0, 90));
	TestEqual("The clock waits for the first turn of the cranks", Ride.SecondsLeft(), 600.);
	Go(60, At(200, 88, 140));
	TestTrue("It runs while pedalling", FMath::IsNearlyEqual(Ride.SecondsLeft(), 540., .5));
	TestTrue("On target", Ride.Off().Watts == 0 && Ride.Off().Rpm == 0 && Ride.Off().Bpm == 0);
	Go(3, At(150, 88, 140));
	TestEqual("A short dip says nothing", Ride.Off().Watts, 0);
	Go(10, At(150, 70, 165));
	TestTrue("Low, slow and too high", Ride.Off().Watts == -1 && Ride.Off().Rpm == -1 && Ride.Off().Bpm == 1);
	Go(8, At(200, 88, 140));
	TestTrue("Back on target", Ride.Off().Watts == 0 && Ride.Off().Rpm == 0 && Ride.Off().Bpm == 0);
	const double Before = Ride.SecondsLeft();
	Go(30, At(0, 0, 130));
	TestFalse("Stopped", Ride.IsPedalling());
	TestTrue("The clock stops soon after the legs", Before - Ride.SecondsLeft() < 3.5);
	TestEqual("Nobody is told off while standing still", Ride.Off().Watts, 0);
	Go(4, FRideSample());
	TestFalse("A lost trainer stops the clock", Ride.IsPedalling());
	Go(10, At(120, 60, 130));
	TestEqual("Time to settle after a stop", Ride.Off().Watts, 0);
	Go(600, At(200, 88, 140));
	TestTrue("Over", Ride.IsOver() && Ride.SecondsLeft() == 0);

	Ride.Start(T);
	Go(5, FRideSample());
	TestTrue("Without sensors time just runs", Ride.SecondsLeft() < 596);

	Ride.Start(T);
	for (int32 i = 0; i < 300; ++i) Ride.Tick(1 / 30.f, FRideSample(), true);
	FRideSample Legs; Legs.bHasCadence = true; Legs.Rpm = 90;
	for (int32 i = 0; i < 300; ++i) Ride.Tick(1 / 30.f, Legs, true);
	TestEqual("The clock waits for a trainer that is connecting", Ride.SecondsLeft(), 600.);
	return true;
}
#endif
