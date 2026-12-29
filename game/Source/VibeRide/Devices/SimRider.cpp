#include "SimRider.h"
#include <algorithm>
#include <cmath>

namespace Bike
{
Bytes FSimRider::Write(const Bytes& Command)
{
	if (Command.empty()) return {};
	const uint8_t Op = Command[0];
	const auto Reply = [&](uint8_t Result) { return Bytes{0x80, Op, Result}; };
	if (Op == 0x00) { bControl = true; return Reply(1); }
	if (!bControl) return Reply(5);
	switch (Op)
	{
	case 0x05:
		if (Command.size() < 3) return Reply(3);
		ErgWatts = int16_t(Command[1] | Command[2] << 8);
		return Reply(1);
	case 0x11: ErgWatts = 0; return Reply(Command.size() < 7 ? 3 : 1);
	case 0x07: return Reply(1);
	case 0x08: ErgWatts = 0; return Reply(1);
	default: return Reply(2);
	}
}

void FSimRider::NudgeEffort(float InWatts)
{
	bHeld = false;
	Effort = std::clamp((Effort > 0 ? Effort : Ftp * 0.75f) + InWatts, 20.f, 1200.f);
}

void FSimRider::NudgeCadence(float InRpm)
{
	bHeld = false;
	Cadence = std::clamp(Cadence + InRpm, 0.f, 140.f);
}

void FSimRider::SetAuto(bool bOn)
{
	if (bOn) bHeld = false;
	bAuto = bOn;
}

void FSimRider::Force(float InWatts, float InRpm, float InBpm)
{
	Watts = std::clamp(InWatts, 0.f, 2000.f);
	Rpm = std::clamp(InRpm, 0.f, 200.f);
	Bpm = std::clamp(InBpm, 0.f, 220.f);
	// Later nudges continue from here.
	Effort = std::max(20.f, Watts);
	Cadence = Rpm;
	bHeld = true;
	SinceBike = SinceHeart = 10;
}

void FSimRider::Step(double DeltaTime)
{
	const float Dt = float(DeltaTime);
	const auto Approach = [Dt](float& Value, float Target, float Seconds) { Value += (Target - Value) * (1 - std::exp(-Dt / Seconds)); };
	if (Effort <= 0) Effort = Ftp * 0.75f;

	float WantEffort = Effort, WantRpm = Cadence;
	if (bAuto)
	{
		if ((NextMood -= DeltaTime) <= 0)
		{
			NextMood = Rand(15, 40);
			AutoEffort = Rand(0, 1) < 0.2f ? 0.55f : Rand(0.8f, 1.3f); // Now and then a breather
			AutoCadence = Rand(-7, 7);
		}
		if ((NextSurge -= DeltaTime) <= 0)
		{
			NextSurge = Rand(30, 60);
			SurgeLeft = 5;
			Surge = Rand(15, 20);
		}
		SurgeLeft -= DeltaTime;
		WantEffort *= AutoEffort;
		// A rider who was told to stop pedalling stays stopped.
		if (Cadence > 20) WantRpm += AutoCadence + (SurgeLeft > 0 ? Surge : 0);
	}

	// Smooth random wander, kept at the same size whatever the frame rate.
	const auto Wander = [&](float& Noise, float Seconds, float Size)
	{
		const float Keep = std::exp(-Dt / Seconds);
		Noise = Noise * Keep + Size * std::sqrt(1 - Keep * Keep) * std::normal_distribution<float>()(Random);
	};
	Wander(RpmNoise, 2.5f, 1.2f);
	Wander(WattNoise, 0.8f, 0.02f);

	Approach(Rpm, WantRpm > 5 ? WantRpm + RpmNoise : 0, 0.9f);
	Rpm = std::clamp(Rpm, 0.f, 200.f);

	// In ERG the trainer makes up for cadence. On the road, slow legs mean less power and a surge means more.
	const float Aim = ErgWatts > 0 ? ErgWatts * std::min(1.f, Rpm / 25) : WantEffort * std::clamp(Rpm / std::max(60.f, Cadence), 0.f, 1.3f);
	Approach(Watts, Aim * (1 + WattNoise), ErgWatts > 0 ? 1.2f : 1.6f);
	Watts = std::max(0.f, Watts);

	// The heart follows slowly, and beats a little faster the longer the work lasts.
	const float Load = Watts / std::max(50.f, Ftp);
	Drift = std::min(12.f, Drift + Load * Dt * 10 / 3600);
	const float Rest = 60;
	Approach(Bpm, std::min(MaxHr, Rest + (MaxHr - Rest) * std::min(0.98f, 0.15f + 0.7f * Load) + Drift), 35);
}

void FSimRider::Tick(double DeltaTime, const FEmit& Emit)
{
	DeltaTime = std::clamp(DeltaTime, 0.0, 1.0);
	if (!bHeld) Step(DeltaTime);

	if ((SinceBike += DeltaTime) >= 0.25)
	{
		// Keep the remainder for an even 4 Hz, but never a backlog.
		SinceBike = SinceBike < 0.5 ? SinceBike - 0.25 : 0;
		const int Speed = int(std::lround(std::cbrt(std::max(0.f, Watts) / 0.25f) * 360)); // Flat road, in 0.01 km/h
		const int HalfRpm = int(std::lround(Rpm * 2)), Power = int(std::lround(Watts));
		const auto Low = [](int Value) { return uint8_t(Value & 0xFF); };
		const auto High = [](int Value) { return uint8_t(Value >> 8 & 0xFF); };
		// Flags 0x0044: speed (bit 0 clear), cadence, power.
		Emit(EChannel::IndoorBike, {0x44, 0x00, Low(Speed), High(Speed), Low(HalfRpm), High(HalfRpm), Low(Power), High(Power)});
	}
	if ((SinceHeart += DeltaTime) >= 1)
	{
		SinceHeart = SinceHeart < 2 ? SinceHeart - 1 : 0;
		Emit(EChannel::HeartRate, {0x00, uint8_t(std::lround(Bpm))});
	}
}
}
