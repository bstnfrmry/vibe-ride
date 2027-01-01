#pragma once
#include "Core/Types.h"

/** One second of a ride, which ends at Time. */
struct FRidePoint { FDateTime Time; FRideSample Sample; };

/** Records a ride and adds it up. Paused time is simply not ticked. */
class FRideSession
{
public:
	void Reset();
	void Tick(float DeltaTime, const FRideSample& Sample);
	const FRideStats& Stats() const { return Totals; }
	/** Writes a TCX file that Strava, Garmin Connect and others import. Returns its path, or empty on failure.
	 *  Named after the start of the ride: saving again replaces it. */
	FString SaveTcx() const;
	/** Adds the finished ride to Apple Health on the iPad, once, however often it is called. */
	void SaveToHealth();

private:
	friend struct FRideSessionTest;
	/** An average over the time there was something to measure. */
	struct FMean
	{
		double Sum = 0, Time = 0;
		void Add(float Value, double Seconds) { Sum += Value * Seconds; Time += Seconds; }
		float Get() const { return Time > 0 ? float(Sum / Time) : 0; }
	};
	void Advance(double Step, const FRideSample& Sample);
	void EndSecond();
	FString Tcx() const;
	FString SaveTcxIn(const FString& Folder) const;

	FRideStats Totals;
	FDateTime StartTime = FDateTime::UtcNow();
	TArray<FRidePoint> Points;
	bool bInHealth = false;
	double SecondClock = 0, WattSeconds = 0;
	float MaxWatts = 0, MaxRpm = 0, MaxBpm = 0;
	FMean Rpm, Bpm;
	FMean SecondWatts, SecondRpm, SecondBpm;
};
