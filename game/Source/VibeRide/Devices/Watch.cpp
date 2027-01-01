#include "Devices/Watch.h"
#include "Containers/Queue.h"

THIRD_PARTY_INCLUDES_START
#define FVector FVectorWorkaround // Carbon has a type of this name too
#import <CoreBluetooth/CoreBluetooth.h>
#import <Foundation/Foundation.h>
#undef FVector
THIRD_PARTY_INCLUDES_END

DEFINE_LOG_CATEGORY_STATIC(LogVibeRideWatch, Log, All);

// Unreal compiles this file as Objective-C++ without ARC, so retains and releases are by hand.

std::optional<FWatchMessage> FWatchMessage::Parse(const uint8* Data, int32 Size)
{
	if (Size < 13 || Data[0] != 1) return {};
	FWatchMessage Out;
	Out.Bpm = Data[1];
	Out.Age = Data[2];
	Out.bAsleep = (Data[3] & 1) != 0;
	Out.Start = uint32(Data[4]) | uint32(Data[5]) << 8 | uint32(Data[6]) << 16 | uint32(Data[7]) << 24;
	Out.Number = Data[8] | Data[9] << 8;
	Out.Elapsed = Data[10] | Data[11] << 8;
	Out.Drops = Data[12];
	return Out;
}

TArray<FString> FWatchMeter::Arrive(const FWatchMessage& Message, double Now)
{
	TArray<FString> Lines;
	if (Came == 0 || Message.Start != Last.Start)
	{
		if (Came) Lines.Add(TEXT("Before: ") + Summary());
		*this = FWatchMeter();
		First = MinuteAt = LastAt = Now;
		Lines.Add(FString::Printf(TEXT("The Watch is here, %d s into its session"), Message.Elapsed));
	}
	else
	{
		const double Gap = Now - LastAt;
		const int32 Skipped = FMath::Max(0, Message.Number - Last.Number - 1);
		Missed += Skipped;
		Longest = FMath::Max(Longest, Gap);
		MinuteLongest = FMath::Max(MinuteLongest, Gap);
		if (Gap >= 6)
		{
			++Silences;
			Lines.Add(FString::Printf(TEXT("Silence of %.1f s, %d messages lost, %d drops seen by the Watch, wrist %s"), Gap, Skipped, Message.Drops - Last.Drops, Message.bAsleep ? TEXT("down") : TEXT("up")));
		}
	}
	++Came; ++MinuteCame;
	if (Message.bAsleep) { ++Asleep; ++MinuteAsleep; }
	if (!Message.IsFresh()) { ++Stale; ++MinuteStale; }
	Last = Message;
	LastAt = Now;
	if (Now - MinuteAt >= 60)
	{
		Lines.Add(FString::Printf(TEXT("Minute %d: %d messages, longest silence %.1f s, %d without a fresh heart rate, %d with the wrist down, now %d bpm"),
			FMath::RoundToInt32((Now - First) / 60), MinuteCame, MinuteLongest, MinuteStale, MinuteAsleep, Message.Bpm));
		MinuteAt = Now;
		MinuteCame = MinuteStale = MinuteAsleep = 0;
		MinuteLongest = 0;
	}
	return Lines;
}

FString FWatchMeter::Summary() const
{
	return FString::Printf(TEXT("%.1f min, %d messages, %d lost, %d silences of 6 s or more, the longest %.1f s, %d drops, %d without a fresh heart rate, %d with the wrist down"),
		(LastAt - First) / 60, Came, Missed, Silences, Longest, Last.Drops, Stale, Asleep);
}

/** What the Bluetooth queue tells the game thread. */
struct FWatchNews { bool bLine = false; TArray<uint8> Data; double Time = 0; };
using FWatchNewsQueue = TQueue<FWatchNews, EQueueMode::Spsc>;

/** Everything in here runs on the Bluetooth queue. */
@interface VibeRideWatchPeripheral : NSObject <CBPeripheralManagerDelegate>
{
@public
	TSharedPtr<FWatchNewsQueue, ESPMode::ThreadSafe> News;
@private
	CBPeripheralManager* Manager;
	CBMutableCharacteristic* Ride;
}
- (void)startOn:(dispatch_queue_t)Queue;
- (void)tell:(NSData*)Data;
- (void)stop;
@end

@implementation VibeRideWatchPeripheral

- (void)startOn:(dispatch_queue_t)Queue { Manager = [[CBPeripheralManager alloc] initWithDelegate:self queue:Queue options:nil]; }

- (void)dealloc
{
	[Manager release];
	[Ride release];
	[super dealloc];
}

- (void)stop
{
	Manager.delegate = nil;
	if (Manager.state != CBManagerStatePoweredOn) return;
	[Manager stopAdvertising];
	[Manager removeAllServices];
}

- (void)tell:(NSData*)Data { if (Ride.subscribedCentrals.count) [Manager updateValue:Data forCharacteristic:Ride onSubscribedCentrals:nil]; }

static CBUUID* WatchUuid(int32 Part) { return [CBUUID UUIDWithString:[NSString stringWithFormat:@"7B1D000%d-52A4-4C6E-9D0B-5A1E8C3F7A10", Part]]; }

- (void)peripheralManagerDidUpdateState:(CBPeripheralManager*)Peripheral
{
	UE_LOG(LogVibeRideWatch, Log, TEXT("Bluetooth state %d (5 is on)"), int32(Peripheral.state));
	if (Peripheral.state != CBManagerStatePoweredOn) return;
	// Turning the radio off forgets the services.
	[Peripheral removeAllServices];
	auto Inbox = [](int32 Part) { return [[[CBMutableCharacteristic alloc] initWithType:WatchUuid(Part) properties:CBCharacteristicPropertyWriteWithoutResponse value:nil permissions:CBAttributePermissionsWriteable] autorelease]; };
	[Ride release];
	Ride = [[CBMutableCharacteristic alloc] initWithType:WatchUuid(4) properties:CBCharacteristicPropertyNotify value:nil permissions:CBAttributePermissionsReadable];
	CBMutableService* Service = [[[CBMutableService alloc] initWithType:WatchUuid(1) primary:YES] autorelease];
	Service.characteristics = @[Inbox(2), Inbox(3), Ride];
	[Peripheral addService:Service];
}

- (void)peripheralManager:(CBPeripheralManager*)Peripheral didAddService:(CBService*)Service error:(NSError*)Error
{
	if (Error) { UE_LOG(LogVibeRideWatch, Warning, TEXT("No service: %s"), UTF8_TO_TCHAR(Error.localizedDescription.UTF8String)); return; }
	if (!Peripheral.isAdvertising) [Peripheral startAdvertising:@{ CBAdvertisementDataServiceUUIDsKey : @[WatchUuid(1)] }];
}

- (void)peripheralManagerDidStartAdvertising:(CBPeripheralManager*)Peripheral error:(NSError*)Error
{
	UE_LOG(LogVibeRideWatch, Log, TEXT("Advertising: %s"), Error ? UTF8_TO_TCHAR(Error.localizedDescription.UTF8String) : TEXT("yes"));
}

- (void)peripheralManager:(CBPeripheralManager*)Peripheral didReceiveWriteRequests:(NSArray<CBATTRequest*>*)Requests
{
	for (CBATTRequest* Request in Requests)
	{
		FWatchNews Item;
		Item.bLine = [Request.characteristic.UUID isEqual:WatchUuid(3)];
		Item.Data.Append(static_cast<const uint8*>(Request.value.bytes), int32(Request.value.length));
		// The wall clock, because the other one stands still while the iPad sleeps.
		Item.Time = [NSDate date].timeIntervalSince1970;
		News->Enqueue(MoveTemp(Item));
	}
}

- (void)peripheralManager:(CBPeripheralManager*)Peripheral central:(CBCentral*)Central didSubscribeToCharacteristic:(CBCharacteristic*)Item { UE_LOG(LogVibeRideWatch, Log, TEXT("The Watch listens")); }
- (void)peripheralManager:(CBPeripheralManager*)Peripheral central:(CBCentral*)Central didUnsubscribeFromCharacteristic:(CBCharacteristic*)Item { UE_LOG(LogVibeRideWatch, Log, TEXT("The Watch stopped listening")); }

@end

struct FWatchLink::FRadio
{
	TSharedPtr<FWatchNewsQueue, ESPMode::ThreadSafe> News = MakeShared<FWatchNewsQueue, ESPMode::ThreadSafe>();
	dispatch_queue_t Queue;
	VibeRideWatchPeripheral* Peripheral;
	FRadio()
	{
		Queue = dispatch_queue_create("viberide.watch", DISPATCH_QUEUE_SERIAL);
		Peripheral = [[VibeRideWatchPeripheral alloc] init];
		Peripheral->News = News;
		VibeRideWatchPeripheral* Target = Peripheral;
		dispatch_queue_t On = Queue;
		dispatch_async(Queue, ^{ @autoreleasepool { [Target startOn:On]; } });
	}
	~FRadio()
	{
		// Afterwards no callback can come any more.
		dispatch_sync(Queue, ^{ @autoreleasepool { [Peripheral stop]; } });
		[Peripheral release];
		dispatch_release(Queue);
	}
};

static double WallClock() { return (FDateTime::UtcNow() - FDateTime(1970, 1, 1)).GetTotalSeconds(); }

FWatchLink::~FWatchLink() { if (LastAt > 0) UE_LOG(LogVibeRideWatch, Log, TEXT("In all: %s"), *Meter.Summary()); }

void FWatchLink::Start()
{
#if PLATFORM_IOS
	if (!Radio) Radio = MakeShared<FRadio, ESPMode::ThreadSafe>();
#endif
}

void FWatchLink::Tick()
{
	if (!Radio) return;
	FWatchNews Item;
	while (Radio->News->Dequeue(Item))
	{
		if (Item.bLine)
		{
			const FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Item.Data.GetData()), Item.Data.Num());
			UE_LOG(LogVibeRideWatch, Log, TEXT("Watch, %s"), *FString(Text.Length(), Text.Get()));
			continue;
		}
		const std::optional<FWatchMessage> Message = FWatchMessage::Parse(Item.Data.GetData(), Item.Data.Num());
		if (!Message) { UE_LOG(LogVibeRideWatch, Warning, TEXT("Not understood: %s"), *BytesToHex(Item.Data.GetData(), Item.Data.Num())); continue; }
		for (const FString& Line : Meter.Arrive(*Message, Item.Time)) UE_LOG(LogVibeRideWatch, Log, TEXT("%s"), *Line);
		Last = *Message;
		LastAt = Item.Time;
	}
	const bool bNow = IsConnected();
	// Right away, and not only when it comes back: it may never.
	if (bWasConnected && !bNow) UE_LOG(LogVibeRideWatch, Log, TEXT("The Watch went quiet. So far: %s"), *Meter.Summary());
	bWasConnected = bNow;
}

bool FWatchLink::IsConnected() const { return WallClock() - LastAt < 6; }
std::optional<float> FWatchLink::Bpm() const { return IsConnected() && Last.IsFresh() ? std::optional<float>(float(Last.Bpm)) : std::nullopt; }

void FWatchLink::Tell(EPhase Phase, const FRideSample& Live)
{
	const double Now = WallClock();
	if (!Radio || Now - ToldAt < 1) return;
	ToldAt = Now;
	const uint16 Watts = uint16(FMath::Clamp(FMath::RoundToInt(Live.Watts), 0, 65535));
	const uint8 Bytes[] = { 1, uint8(Phase), uint8(Watts & 0xFF), uint8(Watts >> 8), uint8(FMath::Clamp(FMath::RoundToInt(Live.Rpm), 0, 255)) };
	@autoreleasepool
	{
		NSData* Data = [NSData dataWithBytes:Bytes length:sizeof(Bytes)];
		VibeRideWatchPeripheral* Target = Radio->Peripheral;
		dispatch_async(Radio->Queue, ^{ @autoreleasepool { [Target tell:Data]; } });
	}
}
