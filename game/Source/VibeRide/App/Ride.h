#pragma once
#include "Core/Types.h"

/** The countdown and what counts as off target. Knows no devices, so it can be tested by itself. */
class FRide
{
public:
	void Start(const FTargets& InTargets);
	/** Targets may change while paused. The countdown keeps what was ridden. */
	void SetTargets(const FTargets& InTargets);
	/** Call only while riding, not while paused. */
	void Tick(float DeltaTime, const FRideSample& Sample, bool bTrainerExpected = false);
	/** After a pause the rider gets time to settle before anything is called off target. */
	void Resume();

	double SecondsLeft() const { return FMath::Max(0., Targets.Minutes * 60. - Ridden); }
	bool IsOver() const { return Ridden >= Targets.Minutes * 60.; }
	bool IsPedalling() const { return bPedalling; }
	/** Smoothed for reading. */
	const FRideSample& Shown() const { return Smooth; }
	FOffTarget Off() const { return bPedalling ? FOffTarget{ Watts.Now, Rpm.Now, Bpm.Now } : FOffTarget(); }

private:
	/** Says "off" only after some seconds, and lets go sooner. */
	struct FWatch
	{
		int32 Now = 0, Next = 0;
		float Held = 0;
		void Tick(float DeltaTime, int32 Side, float Patience);
	};
	FTargets Targets;
	double Ridden = 0;
	bool bPedalling = false, bSawSensor = false;
	float Still = 0, Settling = 0;
	FRideSample Smooth;
	FWatch Watts, Rpm, Bpm;
};
