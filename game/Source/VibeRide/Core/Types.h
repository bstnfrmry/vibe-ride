#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/** What the rider is doing right now, whichever device or simulator it comes from. */
struct FRideSample
{
	float Watts = 0, Rpm = 0, Bpm = 0;
	bool bHasPower = false, bHasCadence = false, bHasHeartRate = false;
};

/** What the rider chose before starting. A zero turns an optional target off. */
struct FTargets
{
	int32 Minutes = 45, Watts = 150;
	int32 RpmLow = 0, RpmHigh = 0;
	int32 MaxBpm = 0;
	/** How far the watts may stray from the target. */
	float Slack() const { return FMath::Max(10.f, Watts * .07f); }
	bool HasRpm() const { return RpmHigh > 0; }
	bool HasBpm() const { return MaxBpm > 0; }
};

struct FRideStats
{
	double Seconds = 0;
	float AvgWatts = 0, AvgRpm = 0, AvgBpm = 0, Kilojoules = 0;
};

/** -1 below the target, 0 fine, 1 above. */
struct FOffTarget { int32 Watts = 0, Rpm = 0, Bpm = 0; };

enum class EPhase : uint8 { Setup, Riding, Paused, Done };

/** One thing the language model asked for. Args hold only what the tool's schema allows. */
struct FToolCall
{
	FString Name;
	TSharedPtr<FJsonObject> Args;
};

/** A tool the language model may use. Schema is a JSON schema object: {"type":"object","properties":...,"required":[...],"additionalProperties":false}. */
struct FToolSpec
{
	FString Name, Description, Schema;
};
