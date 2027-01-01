#include "Devices/Health.h"

#if !PLATFORM_IOS
void Health::Ask() {}
void Health::Save(const TArray<FRidePoint>&, float) {}
#else

THIRD_PARTY_INCLUDES_START
#import <HealthKit/HealthKit.h>
THIRD_PARTY_INCLUDES_END

DEFINE_LOG_CATEGORY_STATIC(LogVibeRideHealth, Log, All);

// Unreal compiles this file as Objective-C++ without ARC. Blocks keep the objects they use.

namespace
{
	HKHealthStore* Store()
	{
		static HKHealthStore* Shared = [[HKHealthStore alloc] init];
		return Shared;
	}
	HKQuantityType* Kind(HKQuantityTypeIdentifier Id) { return [HKQuantityType quantityTypeForIdentifier:Id]; }
	bool MayWrite(HKObjectType* Type) { return [Store() authorizationStatusForType:Type] == HKAuthorizationStatusSharingAuthorized; }
	NSDate* Date(const FDateTime& Time) { return [NSDate dateWithTimeIntervalSince1970:(Time - FDateTime(1970, 1, 1)).GetTotalSeconds()]; }
	void Problem(const TCHAR* Step, NSError* Error)
	{
		UE_LOG(LogVibeRideHealth, Warning, TEXT("%s: %s"), Step, Error ? UTF8_TO_TCHAR(Error.localizedDescription.UTF8String) : TEXT("no reason given"));
	}
	/** HealthKit throws when it dislikes a value, also in the steps that run later. That must not stop the app. */
	void Try(void (^Step)())
	{
		@try { Step(); }
		@catch (NSException* Exception) { UE_LOG(LogVibeRideHealth, Warning, TEXT("Health: %s"), UTF8_TO_TCHAR(Exception.reason.UTF8String)); }
	}

	void Write(const TArray<FRidePoint>& Points, float Kilocalories)
	{
		// Each point is the second that ends at its time.
		const FTimespan Second = FTimespan::FromSeconds(1);
		NSDate* Start = Date(Points[0].Time - Second);
		NSDate* End = Date(Points.Last().Time);
		NSMutableArray<HKWorkoutEvent*>* Events = [NSMutableArray array];
		NSMutableArray<HKSample*>* Samples = [NSMutableArray array];
		auto AddEvent = [&](HKWorkoutEventType Type, const FDateTime& Time)
		{
			NSDateInterval* At = [[[NSDateInterval alloc] initWithStartDate:Date(Time) duration:0] autorelease];
			[Events addObject:[HKWorkoutEvent workoutEventWithType:Type dateInterval:At metadata:nil]];
		};
		auto AddSample = [&](HKQuantityType* Type, HKUnit* Unit, double Value, NSDate* From, NSDate* To)
		{
			[Samples addObject:[HKQuantitySample quantitySampleWithType:Type quantity:[HKQuantity quantityWithUnit:Unit doubleValue:Value] startDate:From endDate:To]];
		};

		// One sample of a kind that was refused would make Health refuse them all.
		HKQuantityType* Bpm = Kind(HKQuantityTypeIdentifierHeartRate);
		HKQuantityType* Watts = Kind(HKQuantityTypeIdentifierCyclingPower);
		HKQuantityType* Rpm = Kind(HKQuantityTypeIdentifierCyclingCadence);
		HKQuantityType* Energy = Kind(HKQuantityTypeIdentifierActiveEnergyBurned);
		const bool bBpm = MayWrite(Bpm), bWatts = MayWrite(Watts), bRpm = MayWrite(Rpm);
		HKUnit* PerMinute = [[HKUnit countUnit] unitDividedByUnit:[HKUnit minuteUnit]];
		for (int32 i = 0; i < Points.Num(); ++i)
		{
			const FRideSample& Sample = Points[i].Sample;
			if (i > 0 && Points[i].Time - Points[i - 1].Time > FTimespan::FromSeconds(3))
			{
				AddEvent(HKWorkoutEventTypePause, Points[i - 1].Time);
				AddEvent(HKWorkoutEventTypeResume, Points[i].Time - Second);
			}
			NSDate* From = Date(Points[i].Time - Second);
			NSDate* To = Date(Points[i].Time);
			if (bBpm && Sample.bHasHeartRate && Sample.Bpm >= 1) AddSample(Bpm, PerMinute, Sample.Bpm, From, To);
			if (bWatts && Sample.bHasPower && Sample.Watts >= 0) AddSample(Watts, [HKUnit wattUnit], Sample.Watts, From, To);
			if (bRpm && Sample.bHasCadence && Sample.Rpm >= 0) AddSample(Rpm, PerMinute, Sample.Rpm, From, To);
		}
		if (Kilocalories >= 1 && MayWrite(Energy)) AddSample(Energy, [HKUnit kilocalorieUnit], Kilocalories, Start, End);

		HKWorkoutConfiguration* Setup = [[[HKWorkoutConfiguration alloc] init] autorelease];
		Setup.activityType = HKWorkoutActivityTypeCycling;
		Setup.locationType = HKWorkoutSessionLocationTypeIndoor;
		HKWorkoutBuilder* Builder = [[[HKWorkoutBuilder alloc] initWithHealthStore:Store() configuration:Setup device:nil] autorelease];

		// The workout is still worth having when a step in the middle fails.
		void (^Finish)() = ^{
			[Builder endCollectionWithEndDate:End completion:^(BOOL bEnded, NSError* EndError) {
				if (!bEnded) { Problem(TEXT("Ending the workout"), EndError); return; }
				Try(^{ [Builder finishWorkoutWithCompletion:^(HKWorkout* Workout, NSError* Error) {
					if (Workout) { UE_LOG(LogVibeRideHealth, Log, TEXT("Ride saved to Health: %.0f s, %d samples, %d pauses"), Workout.duration, int32(Samples.count), int32(Events.count / 2)); }
					else Problem(TEXT("Saving the workout"), Error);
				}]; });
			}];
		};
		void (^Fill)() = ^{
			if (!Samples.count) { Finish(); return; }
			[Builder addSamples:Samples completion:^(BOOL bAdded, NSError* Error) {
				if (!bAdded) Problem(TEXT("Adding the samples"), Error);
				Try(Finish);
			}];
		};
		void (^Pauses)() = ^{
			if (!Events.count) { Fill(); return; }
			[Builder addWorkoutEvents:Events completion:^(BOOL bAdded, NSError* Error) {
				if (!bAdded) Problem(TEXT("Adding the pauses"), Error);
				Try(Fill);
			}];
		};
		[Builder beginCollectionWithStartDate:Start completion:^(BOOL bBegun, NSError* BeginError) {
			if (!bBegun) { Problem(TEXT("Starting the workout"), BeginError); return; }
			[Builder addMetadata:@{ HKMetadataKeyIndoorWorkout : @YES } completion:^(BOOL bAdded, NSError* Error) {
				if (!bAdded) Problem(TEXT("Marking it as indoor"), Error);
				Try(Pauses);
			}];
		}];
	}
}

void Health::Ask()
{
	dispatch_async(dispatch_get_main_queue(), ^{
		Try(^{
			if (![HKHealthStore isHealthDataAvailable]) { UE_LOG(LogVibeRideHealth, Log, TEXT("Health is not available")); return; }
			NSSet* Types = [NSSet setWithObjects:[HKObjectType workoutType], Kind(HKQuantityTypeIdentifierHeartRate), Kind(HKQuantityTypeIdentifierCyclingPower),
				Kind(HKQuantityTypeIdentifierCyclingCadence), Kind(HKQuantityTypeIdentifierActiveEnergyBurned), nil];
			[Store() requestAuthorizationToShareTypes:Types readTypes:nil completion:^(BOOL bAsked, NSError* Error) {
				if (!bAsked) Problem(TEXT("Asking for Health"), Error);
				else UE_LOG(LogVibeRideHealth, Log, TEXT("Health: workouts %s"), MayWrite([HKObjectType workoutType]) ? TEXT("allowed") : TEXT("not allowed"));
			}];
		});
	});
}

void Health::Save(const TArray<FRidePoint>& Points, float Kilocalories)
{
	if (Points.IsEmpty()) return;
	const TArray<FRidePoint> Mine = Points; // the block takes its own copy
	// The last second may be stamped slightly ahead of the clock, and Health may not like the future.
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		Try(^{
			if ([HKHealthStore isHealthDataAvailable] && MayWrite([HKObjectType workoutType])) Write(Mine, Kilocalories);
			else UE_LOG(LogVibeRideHealth, Log, TEXT("Not saved to Health: not allowed"));
		});
	});
}
#endif
