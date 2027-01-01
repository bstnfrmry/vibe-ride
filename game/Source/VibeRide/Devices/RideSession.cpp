#include "RideSession.h"
#include "Devices/Health.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

void FRideSession::Reset() { *this = FRideSession(); }

void FRideSession::Tick(float DeltaTime, const FRideSample& Sample)
{
	// Split at whole seconds, so a slow frame still gives one point per second.
	for (double Left = FMath::Clamp<double>(DeltaTime, 0, 60); Left > 0;)
	{
		const double Step = FMath::Min(Left, 1.0 - SecondClock);
		Left -= Step;
		Advance(Step, Sample);
	}
}

void FRideSession::Advance(double Step, const FRideSample& Sample)
{
	Totals.Seconds += Step;
	if (Sample.bHasPower)
	{
		WattSeconds += Sample.Watts * Step;
		MaxWatts = FMath::Max(MaxWatts, Sample.Watts);
		SecondWatts.Add(Sample.Watts, Step);
	}
	if (Sample.bHasCadence)
	{
		// Coasting and a missing strap do not pull these averages down.
		if (Sample.Rpm > 0) Rpm.Add(Sample.Rpm, Step);
		MaxRpm = FMath::Max(MaxRpm, Sample.Rpm);
		SecondRpm.Add(Sample.Rpm, Step);
	}
	if (Sample.bHasHeartRate && Sample.Bpm > 0)
	{
		Bpm.Add(Sample.Bpm, Step);
		MaxBpm = FMath::Max(MaxBpm, Sample.Bpm);
		SecondBpm.Add(Sample.Bpm, Step);
	}
	Totals.AvgWatts = WattSeconds / Totals.Seconds;
	Totals.AvgRpm = Rpm.Get();
	Totals.AvgBpm = Bpm.Get();
	Totals.Kilojoules = WattSeconds / 1000;

	SecondClock += Step;
	if (SecondClock > 1 - 1e-6) EndSecond();
}

void FRideSession::EndSecond()
{
	// Real time, so pauses show up as gaps, but always moving forward.
	const FDateTime Earliest = (Points.Num() ? Points.Last().Time : StartTime) + FTimespan::FromSeconds(1);
	FRideSample Second;
	Second.bHasPower = SecondWatts.Time > 0;
	Second.bHasCadence = SecondRpm.Time > 0;
	Second.bHasHeartRate = SecondBpm.Time > 0;
	Second.Watts = SecondWatts.Get();
	Second.Rpm = SecondRpm.Get();
	Second.Bpm = SecondBpm.Get();
	Points.Add({FMath::Max(Earliest, FDateTime::UtcNow()), Second});
	SecondWatts = SecondRpm = SecondBpm = {};
	SecondClock = 0;
}

FString FRideSession::Tcx() const
{
	if (Points.IsEmpty()) return FString();
	const auto Stamp = [](const FDateTime& Time) { return Time.ToIso8601(); };
	const auto Beats = [](float Bpm) { return FMath::Clamp(FMath::RoundToInt(Bpm), 1, 254); };
	const auto Turns = [](float Rpm) { return FMath::Clamp(FMath::RoundToInt(Rpm), 0, 254); };
	const auto Watts = [](float Value) { return FMath::Clamp(FMath::RoundToInt(Value), 0, 65535); };

	FString Out;
	Out.Reserve(1200 + Points.Num() * 420);
	Out += TEXT("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<TrainingCenterDatabase xmlns=\"http://www.garmin.com/xmlschemas/TrainingCenterDatabase/v2\" ")
		TEXT("xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xmlns:ns3=\"http://www.garmin.com/xmlschemas/ActivityExtension/v2\" ")
		TEXT("xsi:schemaLocation=\"http://www.garmin.com/xmlschemas/TrainingCenterDatabase/v2 http://www.garmin.com/xmlschemas/TrainingCenterDatabasev2.xsd\">\n");
	Out += FString::Printf(TEXT("<Activities><Activity Sport=\"Biking\"><Id>%s</Id><Lap StartTime=\"%s\">"), *Stamp(StartTime), *Stamp(StartTime));
	// The schema fixes the order of all these and requires a distance. Mechanical kJ and burnt kcal are about the same number at 24 % efficiency.
	Out += FString::Printf(TEXT("<TotalTimeSeconds>%.1f</TotalTimeSeconds><DistanceMeters>0</DistanceMeters><Calories>%d</Calories>"),
		Totals.Seconds, Watts(Totals.Kilojoules));
	if (Totals.AvgBpm > 0)
	{
		Out += FString::Printf(TEXT("<AverageHeartRateBpm><Value>%d</Value></AverageHeartRateBpm><MaximumHeartRateBpm><Value>%d</Value></MaximumHeartRateBpm>"),
			Beats(Totals.AvgBpm), Beats(MaxBpm));
	}
	Out += TEXT("<Intensity>Active</Intensity>");
	if (Totals.AvgRpm > 0) Out += FString::Printf(TEXT("<Cadence>%d</Cadence>"), Turns(Totals.AvgRpm));
	Out += TEXT("<TriggerMethod>Manual</TriggerMethod><Track>\n");
	for (const FRidePoint& Point : Points)
	{
		Out += FString::Printf(TEXT("<Trackpoint><Time>%s</Time>"), *Stamp(Point.Time));
		if (Point.Sample.bHasHeartRate && Point.Sample.Bpm >= 1) Out += FString::Printf(TEXT("<HeartRateBpm><Value>%d</Value></HeartRateBpm>"), Beats(Point.Sample.Bpm));
		if (Point.Sample.bHasCadence) Out += FString::Printf(TEXT("<Cadence>%d</Cadence>"), Turns(Point.Sample.Rpm));
		if (Point.Sample.bHasPower) Out += FString::Printf(TEXT("<Extensions><ns3:TPX><ns3:Watts>%d</ns3:Watts></ns3:TPX></Extensions>"), Watts(Point.Sample.Watts));
		Out += TEXT("</Trackpoint>\n");
	}
	Out += FString::Printf(TEXT("</Track><Extensions><ns3:LX><ns3:MaxBikeCadence>%d</ns3:MaxBikeCadence><ns3:AvgWatts>%d</ns3:AvgWatts><ns3:MaxWatts>%d</ns3:MaxWatts></ns3:LX></Extensions>"),
		Turns(MaxRpm), Watts(Totals.AvgWatts), Watts(MaxWatts));
	Out += TEXT("</Lap></Activity></Activities></TrainingCenterDatabase>\n");
	return Out;
}

FString FRideSession::SaveTcxIn(const FString& Folder) const
{
	const FString Text = Tcx();
	const FString Path = Folder / FString::Printf(TEXT("Vibe Ride %s.tcx"), *(StartTime + (FDateTime::Now() - FDateTime::UtcNow())).ToString(TEXT("%Y-%m-%d %H.%M.%S")));
	if (Text.IsEmpty() || !IFileManager::Get().MakeDirectory(*Folder, true)) return FString();
	return FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ? Path : FString();
}

FString FRideSession::SaveTcx() const
{
	const FString Path = SaveTcxIn(FString(FPlatformProcess::UserDir()) / TEXT("VibeRide"));
	// Documents may be closed to us, by the sandbox or by the player's privacy settings.
	return Path.IsEmpty() ? SaveTcxIn(FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Rides"))) : Path;
}

void FRideSession::SaveToHealth()
{
	if (bInHealth || Points.IsEmpty()) return;
	bInHealth = true;
	Health::Save(Points, Totals.Kilojoules); // as kcal, like in the TCX
}
