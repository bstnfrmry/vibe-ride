#pragma once
#include "BikeProtocols.h"
#include <functional>
#include <random>

namespace Bike
{
/** A made-up rider on an FTMS trainer. Speaks the same bytes as real hardware, so playing with it tests the real path. */
class FSimRider
{
public:
	using FEmit = std::function<void(EChannel, const Bytes&)>;

	explicit FSimRider(uint32_t Seed = 1) : Random(Seed) {}
	/** Sends 0x2AD2 at 4 Hz and 0x2A37 at 1 Hz. */
	void Tick(double DeltaTime, const FEmit& Emit);
	/** Takes bytes for the FTMS control point and returns its answer. */
	Bytes Write(const Bytes& Command);

	void NudgeEffort(float Watts);
	void NudgeCadence(float Rpm);
	void SetAuto(bool bOn);
	bool IsAuto() const { return bAuto; }
	/** Holds these values until the next nudge. The next Tick sends them, whatever its length. */
	void Force(float InWatts, float InRpm, float InBpm);

private:
	void Step(double DeltaTime);
	float Rand(float Low, float High) { return std::uniform_real_distribution<float>(Low, High)(Random); }
	std::mt19937 Random;
	static constexpr float Ftp = 200, MaxHr = 185;
	float Watts = 90, Rpm = 80, Bpm = 98;
	/** What the rider aims for. Effort 0 means "not chosen yet": three quarters of FTP. */
	float Effort = 0, Cadence = 88;
	/** Auto mode moves around the values above. */
	float AutoEffort = 1, AutoCadence = 0, Surge = 0;
	double NextMood = 0, NextSurge = 25, SurgeLeft = 0;
	float WattNoise = 0, RpmNoise = 0, Drift = 0;
	double SinceBike = 1, SinceHeart = 1;
	int ErgWatts = 0;
	bool bAuto = true, bHeld = false, bControl = false;
};
}
