#include "App/Ride.h"

namespace
{
	constexpr float SettleSeconds = 20; // the trainer ramps up, the legs find their pace
	constexpr float StopSeconds = 3;
}

void FRide::Start(const FTargets& InTargets)
{
	*this = FRide();
	Targets = InTargets;
	Settling = SettleSeconds;
}

void FRide::SetTargets(const FTargets& InTargets) { Targets = InTargets; }

void FRide::Resume()
{
	Settling = SettleSeconds;
	Still = 0;
	Watts = Rpm = Bpm = FWatch();
}

void FRide::FWatch::Tick(float DeltaTime, int32 Side, float Patience)
{
	if (Side == Now) { Next = Now; Held = 0; return; }
	if (Side != Next) { Next = Side; Held = 0; }
	Held += DeltaTime;
	if (Held >= (Side == 0 ? 1.5f : Patience)) { Now = Side; Held = 0; }
}

void FRide::Tick(float DeltaTime, const FRideSample& S, bool bTrainerExpected)
{
	auto Follow = [&](float& Value, bool& bHas, float To, bool bNew, float Seconds)
	{
		Value = bNew && bHas ? FMath::Lerp(Value, To, 1 - FMath::Exp(-DeltaTime / Seconds)) : To;
		bHas = bNew;
	};
	Follow(Smooth.Watts, Smooth.bHasPower, S.Watts, S.bHasPower, 1.5f);
	Follow(Smooth.Rpm, Smooth.bHasCadence, S.Rpm, S.bHasCadence, 1);
	Follow(Smooth.Bpm, Smooth.bHasHeartRate, S.Bpm, S.bHasHeartRate, 1);

	const bool bSensor = S.bHasCadence || S.bHasPower;
	bSawSensor |= bSensor || bTrainerExpected;
	// Without any sensor there is nothing to go by, so time simply runs. One that got lost, or is still on its way, stops the clock.
	const bool bMoving = !bTrainerExpected && (!bSawSensor || (S.bHasPower && S.Watts > 15) || (S.bHasCadence && S.Rpm > 20));
	Still = bMoving ? 0 : Still + DeltaTime;
	const bool bWas = bPedalling;
	if (bMoving) bPedalling = true;
	else if (Still >= StopSeconds) bPedalling = false;
	if (bPedalling && !bWas) Resume();
	if (!bPedalling) return;

	Ridden += DeltaTime;
	Settling = FMath::Max(0.f, Settling - DeltaTime);
	const float Slack = Targets.Slack();
	auto Side = [](float Value, float Low, float High) { return Value < Low ? -1 : Value > High ? 1 : 0; };
	const bool bJudge = Settling <= 0;
	Watts.Tick(DeltaTime, bJudge && S.bHasPower ? Side(Smooth.Watts, Targets.Watts - Slack, Targets.Watts + Slack) : 0, 5);
	Rpm.Tick(DeltaTime, bJudge && S.bHasCadence && Targets.HasRpm() ? Side(FMath::RoundToFloat(Smooth.Rpm), Targets.RpmLow, Targets.RpmHigh) : 0, 5);
	Bpm.Tick(DeltaTime, S.bHasHeartRate && Targets.HasBpm() && FMath::RoundToFloat(Smooth.Bpm) > Targets.MaxBpm ? 1 : 0, 3);
}
