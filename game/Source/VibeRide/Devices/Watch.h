#pragma once
#include "Core/Types.h"
#include <optional>

/** What the Apple Watch app writes every two seconds. It makes the same bytes in watch/App/Message.swift. */
struct FWatchMessage
{
	int32 Bpm = 0;          // 0 without one
	int32 Age = 255;        // seconds since it was measured
	bool bAsleep = false;   // the wrist was down
	uint32 Start = 0;       // of the Watch's session, in Unix seconds
	int32 Number = 0;       // counts on while there is no link
	int32 Elapsed = 0, Drops = 0;
	static std::optional<FWatchMessage> Parse(const uint8* Data, int32 Size);
	/** The Watch measures every few seconds, and sometimes pauses. Older than this is not "now". */
	bool IsFresh() const { return Bpm > 0 && Age < 15; }
};

/** Measures how well the messages come in. Gives lines for the log: every silence, and a summary each minute. */
class FWatchMeter
{
public:
	TArray<FString> Arrive(const FWatchMessage& Message, double Now);
	FString Summary() const;
private:
	FWatchMessage Last;
	double First = 0, LastAt = 0, MinuteAt = 0;
	double Longest = 0, MinuteLongest = 0;
	int32 Came = 0, Missed = 0, Silences = 0, Asleep = 0, Stale = 0;
	int32 MinuteCame = 0, MinuteAsleep = 0, MinuteStale = 0;
};

/** The iPad's side of the Apple Watch link: it advertises a small service, and the Watch connects and writes. Game thread only. Does nothing on the Mac. */
class FWatchLink
{
public:
	~FWatchLink();
	void Start();
	void Tick();
	/** Something came during the last seconds. Nothing else tells the iPad who is connected. */
	bool IsConnected() const;
	std::optional<float> Bpm() const;
	/** Once a second, and only if the Watch listens. */
	void Tell(EPhase Phase, const FRideSample& Live);
private:
	struct FRadio;
	TSharedPtr<FRadio, ESPMode::ThreadSafe> Radio;
	FWatchMeter Meter;
	FWatchMessage Last;
	double LastAt = -1e9, ToldAt = -1e9;
	bool bWasConnected = false;
};
