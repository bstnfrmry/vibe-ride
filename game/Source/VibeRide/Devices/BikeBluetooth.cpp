#include "BikeBluetooth.h"
#include "Containers/Queue.h"
#include "HAL/PlatformProcess.h"

THIRD_PARTY_INCLUDES_START
#define FVector FVectorWorkaround // Carbon has a type of this name too
#import <CoreBluetooth/CoreBluetooth.h>
#import <Foundation/Foundation.h>
#undef FVector
THIRD_PARTY_INCLUDES_END

DEFINE_LOG_CATEGORY(LogVibeRideDevices);

// Unreal compiles this file as Objective-C++ without ARC, so retains and releases are by hand.

enum class EBikeEvent : uint8 { State, Found, Connected, Dropped, Channel, Control, Packet, Written, Reply, Status, Handlebar, HandlebarReady, Keypad, Problem };

/** Something the Bluetooth queue tells the game thread. */
struct FBikeEvent
{
	EBikeEvent Type = EBikeEvent::State;
	FString Id, Text;
	/** Radio state, services, channel, trainer kind or success, depending on the type. */
	int32 Value = 0;
	int32 Rssi = 0;
	Bike::Bytes Data;
	double Time = 0;
};
/** Filled on the Bluetooth queue only and emptied on the game thread only. */
using FBikeEvents = TQueue<FBikeEvent, EQueueMode::Spsc>;

namespace BikeUuid
{
static NSString* const Ftms = @"1826";
static NSString* const Power = @"1818";
static NSString* const Cadence = @"1816";
static NSString* const Heart = @"180D";
static NSString* const Tacx = @"6E40FEC1-B5A3-F393-E0A9-E50E24DCCA9E";
/** Newer Wahoo trainers advertise this one. Their legacy control characteristic sits in the cycling power service. */
static NSString* const Wahoo = @"A026EE0B-0A7D-4AB3-97FA-F1500F9FEB8B";
static NSString* const FtmsControl = @"2AD9";
static NSString* const FtmsStatus = @"2ADA";
static NSString* const TacxWrite = @"6E40FEC3-B5A3-F393-E0A9-E50E24DCCA9E";
static NSString* const WahooControl = @"A026E005-0A7D-4AB3-97FA-F1500F9FEB8B";
/** The Zwift Ride handlebar, on new and on old firmware. */
static NSString* const Ride = @"FC82";
static NSString* const RideOld = @"00000001-19CA-4651-86E5-FA29DCDD09D1";
static NSString* const RideNotify = @"00000002-19CA-4651-86E5-FA29DCDD09D1";
static NSString* const RideWrite = @"00000003-19CA-4651-86E5-FA29DCDD09D1";
static NSString* const RideIndicate = @"00000004-19CA-4651-86E5-FA29DCDD09D1";
}

static FString FromApple(NSString* Text) { return FString(UTF8_TO_TCHAR(Text.UTF8String)); }
static bool IsBike(CBUUID* Uuid, NSString* Text) { return [Uuid isEqual:[CBUUID UUIDWithString:Text]]; }

/** What sensors and trainers advertise. The order matters to FBikeEvent::Value. */
static NSArray<CBUUID*>* BikeServices()
{
	NSMutableArray<CBUUID*>* Out = [NSMutableArray array];
	for (NSString* Text in @[BikeUuid::Ftms, BikeUuid::Power, BikeUuid::Cadence, BikeUuid::Heart, BikeUuid::Tacx, BikeUuid::Wahoo]) [Out addObject:[CBUUID UUIDWithString:Text]];
	return Out;
}

/** What to look for once connected. */
static NSArray<CBUUID*>* AllServices()
{
	return [BikeServices() arrayByAddingObjectsFromArray:@[[CBUUID UUIDWithString:BikeUuid::Ride], [CBUUID UUIDWithString:BikeUuid::RideOld]]];
}

static bool IsRideOutput(CBCharacteristic* Item) { return IsBike(Item.UUID, BikeUuid::RideNotify) || IsBike(Item.UUID, BikeUuid::RideIndicate); }

static Bike::EChannel BikeChannel(CBCharacteristic* Item)
{
	if (IsBike(Item.UUID, @"2AD2")) return Bike::EChannel::IndoorBike;
	if (IsBike(Item.UUID, @"2A63")) return Bike::EChannel::CyclingPower;
	if (IsBike(Item.UUID, @"2A5B")) return Bike::EChannel::SpeedCadence;
	if (IsBike(Item.UUID, @"2A37")) return Bike::EChannel::HeartRate;
	if (IsBike(Item.UUID, @"6E40FEC2-B5A3-F393-E0A9-E50E24DCCA9E")) return Bike::EChannel::TacxFec;
	return Bike::EChannel::Count;
}

/** Everything in here runs on the Bluetooth queue. */
@interface VibeRideBikeCentral : NSObject <CBCentralManagerDelegate, CBPeripheralDelegate>
{
@public
	TSharedPtr<FBikeEvents, ESPMode::ThreadSafe> Events;
@private
	CBCentralManager* Manager;
	dispatch_queue_t Queue;
	NSMutableDictionary<NSString*, CBPeripheral*>* Peripherals;
	NSMutableDictionary<NSString*, CBCharacteristic*>* Controls;
	/** Services whose characteristics are still unknown, per device. */
	NSMutableDictionary<NSString*, NSMutableSet<CBUUID*>*>* Undiscovered;
	/** Where to greet a handlebar, until it has answered. */
	NSMutableDictionary<NSString*, CBCharacteristic*>* Greetings;
	uint32 Keypad; // what the handlebar said last
	/** Devices to stay connected to. */
	NSMutableSet<NSString*>* Wanted;
	BOOL bScan;
}
- (instancetype)initWithQueue:(dispatch_queue_t)InQueue;
- (void)start;
- (void)scan:(BOOL)bOn;
- (void)connect:(NSString*)Id;
- (void)disconnect:(NSString*)Id;
- (void)write:(NSData*)Data to:(NSString*)Id;
- (void)stop;
@end

@implementation VibeRideBikeCentral

- (instancetype)initWithQueue:(dispatch_queue_t)InQueue
{
	if ((self = [super init]))
	{
		Queue = InQueue;
		dispatch_retain(Queue);
		Peripherals = [[NSMutableDictionary alloc] init];
		Controls = [[NSMutableDictionary alloc] init];
		Undiscovered = [[NSMutableDictionary alloc] init];
		Greetings = [[NSMutableDictionary alloc] init];
		Wanted = [[NSMutableSet alloc] init];
	}
	return self;
}

- (void)dealloc
{
	[Manager release];
	[Peripherals release];
	[Controls release];
	[Undiscovered release];
	[Greetings release];
	[Wanted release];
	dispatch_release(Queue);
	[super dealloc];
}

- (void)send:(EBikeEvent)Type from:(NSString*)Id value:(int32)Value
{
	FBikeEvent Event;
	Event.Type = Type;
	if (Id) Event.Id = FromApple(Id);
	Event.Value = Value;
	Events->Enqueue(MoveTemp(Event));
}

- (void)problem:(NSString*)Text with:(CBPeripheral*)Peripheral error:(NSError*)Error
{
	FBikeEvent Event;
	Event.Type = EBikeEvent::Problem;
	Event.Text = FromApple([NSString stringWithFormat:@"%@: %@ (%@)", Peripheral.name ?: @"Sensor", Text, Error.localizedDescription ?: @"no reason given"]);
	UE_LOG(LogVibeRideDevices, Log, TEXT("%s"), *Event.Text);
	Events->Enqueue(MoveTemp(Event));
}

- (void)start
{
	// This is what makes macOS ask the player for permission.
	if (!Manager) Manager = [[CBCentralManager alloc] initWithDelegate:self queue:Queue options:nil];
}

- (void)found:(CBPeripheral*)Peripheral name:(NSString*)Name services:(NSArray<CBUUID*>*)Services handlebar:(bool)bHandlebar rssi:(int32)Rssi
{
	NSString* Id = Peripheral.identifier.UUIDString;
	// Keep the object of a device in use: a second one for the same device would lose its delegate.
	if (!Peripherals[Id]) Peripherals[Id] = Peripheral;
	FBikeEvent Event;
	Event.Type = EBikeEvent::Found;
	Event.Id = FromApple(Id);
	Event.Text = FromApple(Name ?: Peripheral.name ?: @"");
	Event.Rssi = Rssi;
	int32 Bit = 1;
	for (CBUUID* Service in BikeServices())
	{
		if ([Services containsObject:Service]) Event.Value |= Bit;
		Bit <<= 1;
	}
	if (bHandlebar) Event.Value |= Bit;
	Events->Enqueue(MoveTemp(Event));
}

/** Listens for advertisements while the player is choosing, or while a device to connect to is unknown to macOS. */
- (void)look
{
	if (Manager.state != CBManagerStatePoweredOn) return;
	bool bMissing = false;
	for (NSString* Id in Wanted) bMissing |= Peripherals[Id] == nil;
	// The handlebar does not reliably advertise a service, so take everything and choose in didDiscoverPeripheral.
	if (bScan || bMissing) [Manager scanForPeripheralsWithServices:nil options:nil];
	else [Manager stopScan];
}

- (void)scan:(BOOL)bOn
{
	bScan = bOn;
	if (Manager.state != CBManagerStatePoweredOn) return; // Starts by itself once the radio is on
	[self look];
	if (!bOn) return;
	// Devices another app already holds do not advertise. Ask per service, to know what each one offers.
	for (CBUUID* Service in BikeServices())
	{
		for (CBPeripheral* Peripheral in [Manager retrieveConnectedPeripheralsWithServices:@[Service]]) [self found:Peripheral name:nil services:@[Service] handlebar:false rssi:0];
	}
}

- (void)connect:(NSString*)Id
{
	[Wanted addObject:Id];
	if (Manager.state != CBManagerStatePoweredOn) return; // centralManagerDidUpdateState comes back here
	if (!Peripherals[Id])
	{
		NSUUID* Uuid = [[[NSUUID alloc] initWithUUIDString:Id] autorelease];
		CBPeripheral* Known = Uuid ? [Manager retrievePeripheralsWithIdentifiers:@[Uuid]].firstObject : nil;
		if (!Known)
		{
			UE_LOG(LogVibeRideDevices, Log, TEXT("%s is unknown to macOS, waiting for it to show up"), *FromApple(Id));
			[self look];
			return;
		}
		[self found:Known name:nil services:nil handlebar:false rssi:0];
	}
	CBPeripheral* Peripheral = Peripherals[Id];
	UE_LOG(LogVibeRideDevices, Log, TEXT("Connecting to %s (%s)"), *FromApple(Peripheral.name ?: @"?"), *FromApple(Id));
	Peripheral.delegate = self;
	// Never times out: it stays pending until the device shows up again, which is also how reconnecting works.
	[Manager connectPeripheral:Peripheral options:nil];
}

- (void)disconnect:(NSString*)Id
{
	[Wanted removeObject:Id];
	[Controls removeObjectForKey:Id];
	[Greetings removeObjectForKey:Id];
	[self look];
	if (Peripherals[Id] && Manager.state == CBManagerStatePoweredOn) [Manager cancelPeripheralConnection:Peripherals[Id]];
}

- (void)write:(NSData*)Data to:(NSString*)Id
{
	CBCharacteristic* Control = Controls[Id];
	CBPeripheral* Peripheral = Peripherals[Id];
	if (!Control || Peripheral.state != CBPeripheralStateConnected) { [self send:EBikeEvent::Written from:Id value:0]; return; }
	const bool bAnswered = (Control.properties & CBCharacteristicPropertyWrite) != 0;
	[Peripheral writeValue:Data forCharacteristic:Control type:bAnswered ? CBCharacteristicWriteWithResponse : CBCharacteristicWriteWithoutResponse];
	if (!bAnswered) [self send:EBikeEvent::Written from:Id value:1];
}

- (void)stop
{
	[Wanted removeAllObjects];
	[Greetings removeAllObjects]; // Also ends greetLater
	Manager.delegate = nil;
	const bool bOn = Manager.state == CBManagerStatePoweredOn;
	if (bOn) [Manager stopScan];
	for (CBPeripheral* Peripheral in Peripherals.allValues)
	{
		if (bOn && Peripheral.delegate == self) [Manager cancelPeripheralConnection:Peripheral];
		Peripheral.delegate = nil;
	}
	[Manager release];
	Manager = nil;
}

// Central manager

- (void)centralManagerDidUpdateState:(CBCentralManager*)Central
{
	UE_LOG(LogVibeRideDevices, Log, TEXT("Bluetooth state %d (5 is on, 4 off, 3 not allowed)"), int32(Central.state));
	[self send:EBikeEvent::State from:nil value:int32(Central.state)];
	[Controls removeAllObjects];
	[Greetings removeAllObjects];
	// Devices known before the radio went off are no longer valid. connect: looks them up again.
	[Peripherals removeAllObjects];
	if (Central.state != CBManagerStatePoweredOn) return;
	for (NSString* Id in Wanted.allObjects) [self connect:Id];
	if (bScan) [self scan:YES];
}

- (void)centralManager:(CBCentralManager*)Central didDiscoverPeripheral:(CBPeripheral*)Peripheral advertisementData:(NSDictionary<NSString*, id>*)Data RSSI:(NSNumber*)Rssi
{
	NSString* Id = Peripheral.identifier.UUIDString;
	NSArray<CBUUID*>* Services = Data[CBAdvertisementDataServiceUUIDsKey];
	NSData* Maker = Data[CBAdvertisementDataManufacturerDataKey];
	const bool bHandlebar = Bike::IsRideHandlebar(static_cast<const uint8*>(Maker.bytes), Maker.length);
	const bool bKnown = Peripherals[Id] != nil, bWanted = [Wanted containsObject:Id];
	const bool bUseful = bKnown || bHandlebar || [Services firstObjectCommonWithArray:BikeServices()] != nil;
	if (!bWanted && !(bScan && bUseful)) return;
	if (!bKnown) UE_LOG(LogVibeRideDevices, Log, TEXT("Found %s (%s)%s, %d dBm"), *FromApple(Peripheral.name ?: @"?"), *FromApple(Id), bHandlebar ? TEXT(", a handlebar") : TEXT(""), Rssi.intValue);
	[self found:Peripheral name:Data[CBAdvertisementDataLocalNameKey] services:Services handlebar:bHandlebar rssi:Rssi.intValue];
	if (bWanted && !bKnown) { [self connect:Id]; [self look]; }
}

- (void)centralManager:(CBCentralManager*)Central didConnectPeripheral:(CBPeripheral*)Peripheral
{
	UE_LOG(LogVibeRideDevices, Log, TEXT("Connected to %s"), *FromApple(Peripheral.name ?: @"?"));
	[self send:EBikeEvent::Connected from:Peripheral.identifier.UUIDString value:0];
	[Peripheral discoverServices:AllServices()];
}

- (void)centralManager:(CBCentralManager*)Central didFailToConnectPeripheral:(CBPeripheral*)Peripheral error:(NSError*)Error
{
	NSString* Id = Peripheral.identifier.UUIDString;
	[self problem:@"could not connect" with:Peripheral error:Error];
	[self send:EBikeEvent::Dropped from:Id value:0];
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC), Queue, ^{ if ([Wanted containsObject:Id]) [self connect:Id]; });
}

- (void)centralManager:(CBCentralManager*)Central didDisconnectPeripheral:(CBPeripheral*)Peripheral error:(NSError*)Error
{
	NSString* Id = Peripheral.identifier.UUIDString;
	UE_LOG(LogVibeRideDevices, Log, TEXT("Lost %s: %s"), *FromApple(Peripheral.name ?: @"?"), *FromApple(Error.localizedDescription ?: @"hung up"));
	[Controls removeObjectForKey:Id];
	[Greetings removeObjectForKey:Id];
	[self send:EBikeEvent::Dropped from:Id value:0];
	if ([Wanted containsObject:Id]) [self connect:Id];
}

// Peripheral

- (void)peripheral:(CBPeripheral*)Peripheral didDiscoverServices:(NSError*)Error
{
	if (Error || Peripheral.services.count == 0) { [self problem:@"offers nothing this game can read" with:Peripheral error:Error]; return; }
	NSMutableSet<CBUUID*>* Left = [NSMutableSet set];
	for (CBService* Service in Peripheral.services) [Left addObject:Service.UUID];
	Undiscovered[Peripheral.identifier.UUIDString] = Left;
	for (CBService* Service in Peripheral.services) [Peripheral discoverCharacteristics:nil forService:Service];
}

- (void)peripheral:(CBPeripheral*)Peripheral didModifyServices:(NSArray<CBService*>*)Services
{
	[Controls removeObjectForKey:Peripheral.identifier.UUIDString];
	[Greetings removeObjectForKey:Peripheral.identifier.UUIDString];
	[Peripheral discoverServices:AllServices()];
}

- (void)peripheral:(CBPeripheral*)Peripheral didDiscoverCharacteristicsForService:(CBService*)Service error:(NSError*)Error
{
	NSString* Id = Peripheral.identifier.UUIDString;
	if (Error) [self problem:@"did not say what it can do" with:Peripheral error:Error];
	for (CBCharacteristic* Item in Service.characteristics)
	{
		UE_LOG(LogVibeRideDevices, Log, TEXT("%s: service %s, characteristic %s, properties 0x%x"), *FromApple(Peripheral.name ?: @"?"), *FromApple(Service.UUID.UUIDString), *FromApple(Item.UUID.UUIDString), uint32(Item.properties));
		if (BikeChannel(Item) != Bike::EChannel::Count || IsBike(Item.UUID, BikeUuid::FtmsStatus)) [Peripheral setNotifyValue:YES forCharacteristic:Item];
	}

	[Undiscovered[Id] removeObject:Service.UUID];
	if (Undiscovered[Id].count > 0) return;

	// Everything is known now, so the best control characteristic can be chosen: FTMS, then Tacx, then Wahoo.
	CBCharacteristic *Bike = nil, *Ftms = nil, *Tacx = nil, *Wahoo = nil, *Ride = nil, *Meter = nil;
	for (CBService* Each in Peripheral.services)
	{
		for (CBCharacteristic* Item in Each.characteristics)
		{
			if (BikeChannel(Item) == Bike::EChannel::IndoorBike) Bike = Item;
			else if (IsBike(Item.UUID, BikeUuid::FtmsControl)) Ftms = Item;
			else if (IsBike(Item.UUID, BikeUuid::TacxWrite)) Tacx = Item;
			else if (IsBike(Item.UUID, BikeUuid::WahooControl)) Wahoo = Item;
			else if (IsBike(Item.UUID, BikeUuid::RideWrite)) Ride = Item;
			else if (BikeChannel(Item) == Bike::EChannel::CyclingPower) Meter = Item;
		}
	}
	// Some trainers carry Zwift's service too, for virtual gears. Only the handlebar has nothing else.
	if (Ride && !Bike && !Ftms && !Tacx && !Wahoo && !Meter) { [self handlebar:Peripheral greeting:Ride]; return; }
	// Treadmills and rowers have an FTMS control point too, but no indoor bike data.
	CBCharacteristic* Control = Bike && Ftms ? Ftms : Tacx ? Tacx : Wahoo;
	if (!Control || Controls[Id] == Control) return;
	Controls[Id] = Control;
	// The trainer has to be able to answer before the first command, so wait for the subscription.
	if (Control.properties & (CBCharacteristicPropertyIndicate | CBCharacteristicPropertyNotify)) [Peripheral setNotifyValue:YES forCharacteristic:Control];
	else [self controlReady:Id];
}

- (void)handlebar:(CBPeripheral*)Peripheral greeting:(CBCharacteristic*)Write
{
	NSString* Id = Peripheral.identifier.UUIDString;
	if (Greetings[Id] == Write) return;
	Greetings[Id] = Write;
	[self send:EBikeEvent::Handlebar from:Id value:0];
	for (CBCharacteristic* Item in Write.service.characteristics) if (IsRideOutput(Item)) [Peripheral setNotifyValue:YES forCharacteristic:Item];
	// Normally the subscriptions trigger the greeting. This covers one that is never confirmed.
	[self greetLater:Id at:Write after:1.5];
}

- (void)greetLater:(NSString*)Id at:(CBCharacteristic*)Write after:(double)Seconds
{
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64(Seconds * NSEC_PER_SEC)), Queue, ^{ @autoreleasepool {
		if (Greetings[Id] != Write) return;
		[self greet:Id];
		[self greetLater:Id at:Write after:3];
	} });
}

- (void)greet:(NSString*)Id
{
	CBCharacteristic* Write = Greetings[Id];
	CBPeripheral* Peripheral = Peripherals[Id];
	if (!Write || Peripheral.state != CBPeripheralStateConnected) return;
	UE_LOG(LogVibeRideDevices, Log, TEXT("Sending RideOn"));
	const bool bSilent = (Write.properties & CBCharacteristicPropertyWriteWithoutResponse) != 0;
	[Peripheral writeValue:[@"RideOn" dataUsingEncoding:NSASCIIStringEncoding] forCharacteristic:Write type:bSilent ? CBCharacteristicWriteWithoutResponse : CBCharacteristicWriteWithResponse];
}

- (void)controlReady:(NSString*)Id
{
	CBUUID* Uuid = Controls[Id].UUID;
	const Bike::ETrainerKind Kind = IsBike(Uuid, BikeUuid::FtmsControl) ? Bike::ETrainerKind::Ftms : IsBike(Uuid, BikeUuid::TacxWrite) ? Bike::ETrainerKind::TacxFec : Bike::ETrainerKind::Wahoo;
	[self send:EBikeEvent::Control from:Id value:int32(Kind)];
}

- (void)peripheral:(CBPeripheral*)Peripheral didUpdateNotificationStateForCharacteristic:(CBCharacteristic*)Item error:(NSError*)Error
{
	NSString* Id = Peripheral.identifier.UUIDString;
	if (Error) { [self problem:@"refused to send data" with:Peripheral error:Error]; return; }
	UE_LOG(LogVibeRideDevices, Log, TEXT("%s: %s to %s"), *FromApple(Peripheral.name ?: @"?"), Item.isNotifying ? TEXT("subscribed") : TEXT("unsubscribed"), *FromApple(Item.UUID.UUIDString));
	if (!Item.isNotifying) return;
	if (IsRideOutput(Item))
	{
		for (CBCharacteristic* Each in Item.service.characteristics) if (IsRideOutput(Each) && !Each.isNotifying) return;
		[self greet:Id];
		return;
	}
	if ([Item isEqual:Controls[Id]]) [self controlReady:Id];
	else if (BikeChannel(Item) != Bike::EChannel::Count) [self send:EBikeEvent::Channel from:Id value:int32(BikeChannel(Item))];
}

- (void)ride:(NSString*)Id said:(NSData*)Data
{
	const uint8* Raw = static_cast<const uint8*>(Data.bytes);
	const bool bKeypad = Raw[0] == 0x23, bHello = Data.length >= 6 && FMemory::Memcmp(Raw, "RideOn", 6) == 0;
	if (Raw[0] != 0x15 && Raw[0] != 0x19) UE_LOG(LogVibeRideDevices, Verbose, TEXT("Handlebar: %s"), *BytesToHex(Raw, Data.length));
	if ((bKeypad || bHello) && Greetings[Id])
	{
		UE_LOG(LogVibeRideDevices, Log, TEXT("The handlebar %s"), bHello ? TEXT("answered") : TEXT("sends buttons"));
		[Greetings removeObjectForKey:Id];
		[self send:EBikeEvent::HandlebarReady from:Id value:0];
	}
	if (!bKeypad) return;
	const std::optional<uint32_t> Buttons = Bike::ParseRideKeypad(Raw, Data.length, Keypad);
	if (Buttons) Keypad = *Buttons;
	if (Buttons) [self send:EBikeEvent::Keypad from:Id value:int32(*Buttons)];
}

- (void)peripheral:(CBPeripheral*)Peripheral didUpdateValueForCharacteristic:(CBCharacteristic*)Item error:(NSError*)Error
{
	NSData* Data = Item.value;
	if (Error || Data.length == 0) return;
	if (IsRideOutput(Item)) { [self ride:Peripheral.identifier.UUIDString said:Data]; return; }
	const Bike::EChannel Channel = BikeChannel(Item);
	const bool bStatus = IsBike(Item.UUID, BikeUuid::FtmsStatus);
	const bool bReply = [Item isEqual:Controls[Peripheral.identifier.UUIDString]];
	if (!bReply && !bStatus && Channel == Bike::EChannel::Count) return;
	FBikeEvent Event;
	Event.Type = bReply ? EBikeEvent::Reply : bStatus ? EBikeEvent::Status : EBikeEvent::Packet;
	Event.Id = FromApple(Peripheral.identifier.UUIDString);
	Event.Value = int32(Channel);
	const uint8* Raw = static_cast<const uint8*>(Data.bytes);
	Event.Data.assign(Raw, Raw + Data.length);
	Event.Time = FPlatformTime::Seconds();
	Events->Enqueue(MoveTemp(Event));
}

- (void)peripheral:(CBPeripheral*)Peripheral didWriteValueForCharacteristic:(CBCharacteristic*)Item error:(NSError*)Error
{
	if (IsBike(Item.UUID, BikeUuid::RideWrite))
	{
		if (Error) [self problem:@"refused the greeting" with:Peripheral error:Error];
		return;
	}
	if (Error) [self problem:@"refused a resistance command" with:Peripheral error:Error];
	[self send:EBikeEvent::Written from:Peripheral.identifier.UUIDString value:Error ? 0 : 1];
}

@end

struct FBikeBluetooth::FLink
{
	TSharedPtr<FBikeEvents, ESPMode::ThreadSafe> Events = MakeShared<FBikeEvents, ESPMode::ThreadSafe>();
	dispatch_queue_t Queue;
	VibeRideBikeCentral* Central;

	FLink()
	{
		Queue = dispatch_queue_create("viberide.bluetooth", DISPATCH_QUEUE_SERIAL);
		Central = [[VibeRideBikeCentral alloc] initWithQueue:Queue];
		Central->Events = Events;
	}
	~FLink()
	{
		// Afterwards no callback can come any more.
		dispatch_sync(Queue, ^{ @autoreleasepool { [Central stop]; } });
		[Central release];
		dispatch_release(Queue);
	}
	/** Runs a call on the Bluetooth queue. */
	void Do(void (^Call)(VibeRideBikeCentral*))
	{
		VibeRideBikeCentral* Target = Central;
		dispatch_async(Queue, ^{ @autoreleasepool { Call(Target); } });
	}
	void Do(const FString& Id, void (^Call)(VibeRideBikeCentral*, NSString*))
	{
		@autoreleasepool
		{
			NSString* Name = [NSString stringWithUTF8String:TCHAR_TO_UTF8(*Id)];
			Do(^(VibeRideBikeCentral* Target) { Call(Target, Name); });
		}
	}
};

struct FBikeBluetooth::FPeer
{
	Bike::FDeviceFeed Feed;
	Bike::FControlQueue Control;
	/** The buttons held down, if this is the handlebar. */
	uint32 Buttons = 0;
	bool bButtonsReady = false;
	/** When to hang up, after resistance was released. 0 while in use. */
	double CloseAt = 0;
};

FBikeBluetooth::FBikeBluetooth() = default;
FBikeBluetooth::~FBikeBluetooth() = default;

bool FBikeBluetooth::Allowed()
{
	@autoreleasepool { return [[NSBundle mainBundle] objectForInfoDictionaryKey:@"NSBluetoothAlwaysUsageDescription"] != nil; }
}

FString FBikeBluetooth::Status() const
{
	if (!Allowed()) return TEXT("Bluetooth only works in the packaged VibeRide app. macOS does not let the Unreal editor use it.");
	const TCHAR* Denied = PLATFORM_IOS ? TEXT("Bluetooth is not allowed. Turn it on in Settings, VibeRide.") : TEXT("Bluetooth is not allowed. Turn it on for VibeRide in System Settings > Privacy & Security > Bluetooth.");
	const TCHAR* Off = PLATFORM_IOS ? TEXT("Bluetooth is off. Turn it on in Settings.") : TEXT("Bluetooth is off. Turn it on in System Settings or the menu bar.");
	if (!Link)
	{
		// Reading this does not ask the player for anything.
		const CBManagerAuthorization Permission = [CBManager authorization];
		return Permission == CBManagerAuthorizationDenied || Permission == CBManagerAuthorizationRestricted ? Denied : TEXT("Scan to find trainers and sensors nearby.");
	}
	switch (CBManagerState(State))
	{
	case CBManagerStateUnauthorized: return Denied;
	case CBManagerStatePoweredOff: return Off;
	case CBManagerStateUnsupported: return TEXT("There is no Bluetooth LE here.");
	case CBManagerStatePoweredOn: break;
	default: return TEXT("Waiting for Bluetooth...");
	}
	if (!Problem.IsEmpty() && FPlatformTime::Seconds() < ProblemUntil) return Problem;
	TArray<FString> Connected;
	for (const FTrainerDevice& Device : List)
	{
		if (Device.bConnecting) return FString::Printf(TEXT("Connecting to %s..."), *Device.Name);
		if (Device.bConnected) Connected.Add(Device.Name);
	}
	if (Connected.Num()) return TEXT("Connected: ") + FString::Join(Connected, TEXT(", "));
	if (bScanning) return List.Num() ? TEXT("Choose your trainer and sensors.") : TEXT("Searching. Turn the pedals to wake your trainer.");
	return TEXT("Scan to find trainers and sensors nearby.");
}

void FBikeBluetooth::Open()
{
	if (Link) return;
	Link = MakeShared<FLink, ESPMode::ThreadSafe>();
	Link->Do(^(VibeRideBikeCentral* Central) { [Central start]; });
}

void FBikeBluetooth::Reconnect(const TArray<FTrainerDevice>& Known)
{
	if (Known.IsEmpty()) return;
	UE_LOG(LogVibeRideDevices, Log, TEXT("Reconnecting to %d devices%s"), Known.Num(), Allowed() ? TEXT("") : TEXT(": impossible, this app has no Bluetooth usage text"));
	if (!Allowed()) return;
	Open();
	for (const FTrainerDevice& Device : Known)
	{
		if (!List.ContainsByPredicate([&](const FTrainerDevice& Each) { return Each.Id == Device.Id; })) List.Add(Device);
		Connect(Device.Id);
	}
}

void FBikeBluetooth::StartScan()
{
	UE_LOG(LogVibeRideDevices, Log, TEXT("Scanning%s"), Allowed() ? TEXT("") : TEXT(": impossible, this app has no Bluetooth usage text"));
	if (!Allowed()) return;
	Open();
	Problem.Reset();
	bScanning = true;
	Link->Do(^(VibeRideBikeCentral* Central) { [Central scan:YES]; });
}

void FBikeBluetooth::StopScan()
{
	bScanning = false;
	if (Link) Link->Do(^(VibeRideBikeCentral* Central) { [Central scan:NO]; });
}

void FBikeBluetooth::Connect(const FString& Id)
{
	FTrainerDevice* Device = List.FindByPredicate([&](const FTrainerDevice& Each) { return Each.Id == Id; });
	if (!Link || !Device) return;
	if (const TSharedPtr<FPeer> Peer = Peers.FindRef(Id))
	{
		// Changed their mind while it was being let go: keep the connection, and start control over.
		if (Peer->CloseAt <= 0) return;
		Peer->CloseAt = 0;
		if (Peer->Control.IsOpen()) { Peer->Control.Reopen(); ++Controls; }
		return;
	}
	Peers.Add(Id, MakeShared<FPeer>());
	Device->bConnecting = true;
	Problem.Reset();
	Link->Do(Id, ^(VibeRideBikeCentral* Central, NSString* Name) { [Central connect:Name]; });
}

void FBikeBluetooth::Disconnect(const FString& Id, float RiderKg)
{
	const TSharedPtr<FPeer> Peer = Peers.FindRef(Id);
	if (!Peer || Peer->CloseAt > 0) return;
	UE_LOG(LogVibeRideDevices, Log, TEXT("Letting go of %s"), *Id);
	// Pump() hangs up once the trainer has confirmed the flat road, or when it takes too long.
	Peer->Control.Finish(RiderKg);
	Peer->CloseAt = FPlatformTime::Seconds() + 1.5;
	UpdateButtons();
}

void FBikeBluetooth::UpdateButtons()
{
	uint32 Now = 0;
	for (const auto& Peer : Peers) if (Peer.Value->CloseAt <= 0) Now |= Peer.Value->Buttons;
	if (Now == Pressed) return;
	Pressed = Now;
	ButtonStates.Add(Now);
}

bool FBikeBluetooth::ButtonsReady() const
{
	for (const auto& Peer : Peers) if (Peer.Value->bButtonsReady && Peer.Value->CloseAt <= 0) return true;
	return false;
}

void FBikeBluetooth::Tick()
{
	if (!Link) return;
	FBikeEvent Event;
	while (Link->Events->Dequeue(Event))
	{
		FTrainerDevice* Device = List.FindByPredicate([&](const FTrainerDevice& Each) { return Each.Id == Event.Id; });
		const TSharedPtr<FPeer> Peer = Peers.FindRef(Event.Id);
		const auto Drop = [this](FTrainerDevice& Lost, FPeer* LostPeer)
		{
			Lost.bConnected = false;
			// CoreBluetooth keeps trying until told otherwise.
			Lost.bConnecting = LostPeer && LostPeer->CloseAt <= 0;
			if (!LostPeer) return;
			LostPeer->Feed.Clear();
			LostPeer->Control.Open(Bike::ETrainerKind::None);
			// Nobody would tell us about the release any more.
			LostPeer->Buttons = 0;
			LostPeer->bButtonsReady = false;
			UpdateButtons();
		};

		if (Event.Type == EBikeEvent::State)
		{
			State = Event.Value;
			if (State == CBManagerStatePoweredOn) continue;
			for (FTrainerDevice& Each : List) Drop(Each, Peers.FindRef(Each.Id).Get());
			if (State == CBManagerStateUnauthorized || State == CBManagerStateUnsupported) bScanning = false;
			continue;
		}
		if (Event.Type == EBikeEvent::Problem) { Problem = Event.Text; ProblemUntil = FPlatformTime::Seconds() + 10; continue; }
		if (Event.Type == EBikeEvent::Found)
		{
			if (!Device)
			{
				Device = &List.AddDefaulted_GetRef();
				Device->Id = Event.Id;
				Device->Name = TEXT("Unnamed sensor");
			}
			if (!Event.Text.IsEmpty()) Device->Name = Event.Text;
			if (Event.Rssi != 0) Device->Rssi = Event.Rssi;
			// What it advertises, in the order of BikeServices(). Corrected by what it really has once connected.
			Device->bPower |= (Event.Value & (1 | 2 | 16 | 32)) != 0;
			Device->bCadence |= (Event.Value & (1 | 4 | 16)) != 0;
			Device->bHeartRate |= (Event.Value & 8) != 0;
			Device->bErgControl |= (Event.Value & (1 | 16 | 32)) != 0;
			Device->bButtons |= (Event.Value & 64) != 0;
			continue;
		}
		if (!Device || !Peer) { if (Device && Event.Type == EBikeEvent::Dropped) Drop(*Device, nullptr); continue; }

		const Bike::EChannel Channel = Bike::EChannel(Event.Value);
		switch (Event.Type)
		{
		case EBikeEvent::Connected:
			Device->bConnecting = false;
			Device->bConnected = true;
			Device->bErgControl = false;
			Problem.Reset();
			break;
		case EBikeEvent::Dropped: Drop(*Device, Peer.Get()); break;
		case EBikeEvent::Channel:
			if (Channel == Bike::EChannel::IndoorBike || Channel == Bike::EChannel::TacxFec) { Device->bPower = Device->bCadence = Peer->Feed.bTrainer = true; }
			if (Channel == Bike::EChannel::CyclingPower) Device->bPower = true;
			if (Channel == Bike::EChannel::SpeedCadence) Device->bCadence = true;
			if (Channel == Bike::EChannel::HeartRate) Device->bHeartRate = true;
			break;
		case EBikeEvent::Control:
			if (Peer->CloseAt > 0) break;
			Device->bErgControl = Peer->Feed.bTrainer = true;
			Peer->Control.Open(Bike::ETrainerKind(Event.Value));
			++Controls;
			break;
		case EBikeEvent::Packet: Peer->Feed.Packet(Channel, Event.Data.data(), Event.Data.size(), Event.Time); break;
		case EBikeEvent::Written: Peer->Control.OnWritten(Event.Value != 0); break;
		case EBikeEvent::Reply:
			UE_LOG(LogVibeRideDevices, Verbose, TEXT("%s answers %s"), *Device->Name, *BytesToHex(Event.Data.data(), Event.Data.size()));
			Peer->Control.OnReply(Event.Data.data(), Event.Data.size());
			break;
		case EBikeEvent::Status:
			UE_LOG(LogVibeRideDevices, Verbose, TEXT("%s status %s"), *Device->Name, *BytesToHex(Event.Data.data(), Event.Data.size()));
			// 1 is a reset, 0xFF means another app took over.
			if (Event.Data[0] == 0x01 || Event.Data[0] == 0xFF) Peer->Control.OnLostControl();
			break;
		case EBikeEvent::Handlebar: Device->bButtons = true; break;
		case EBikeEvent::HandlebarReady: Peer->bButtonsReady = true; break;
		case EBikeEvent::Keypad: Peer->Buttons = uint32(Event.Value); UpdateButtons(); break;
		default: break;
		}
	}
	Pump();
}

void FBikeBluetooth::Pump()
{
	const double Now = FPlatformTime::Seconds();
	for (auto It = Peers.CreateIterator(); It; ++It)
	{
		FPeer& Peer = *It.Value();
		const Bike::Bytes Command = Peer.Control.Next(Now);
		if (!Command.empty())
		{
			UE_LOG(LogVibeRideDevices, Verbose, TEXT("To trainer: %s"), *BytesToHex(Command.data(), Command.size()));
			@autoreleasepool
			{
				NSData* Data = [NSData dataWithBytes:Command.data() length:Command.size()];
				Link->Do(It.Key(), ^(VibeRideBikeCentral* Central, NSString* Name) { [Central write:Data to:Name]; });
			}
		}
		if (Peer.CloseAt > 0 && (Peer.Control.IsIdle() || Now > Peer.CloseAt))
		{
			Link->Do(It.Key(), ^(VibeRideBikeCentral* Central, NSString* Name) { [Central disconnect:Name]; });
			for (FTrainerDevice& Device : List) if (Device.Id == It.Key()) Device.bConnected = Device.bConnecting = false;
			It.RemoveCurrent();
		}
	}
}

Bike::FReading FBikeBluetooth::Read() const
{
	Bike::FMixer Mixer;
	const double Now = FPlatformTime::Seconds();
	for (const auto& Peer : Peers) if (Peer.Value->CloseAt <= 0) Mixer.Add(Peer.Value->Feed, Now);
	return Mixer.Best;
}

FBikeBluetooth::FPeer* FBikeBluetooth::Controlled() const
{
	for (const auto& Peer : Peers) if (Peer.Value->Control.IsOpen() && Peer.Value->CloseAt <= 0) return Peer.Value.Get();
	return nullptr;
}

bool FBikeBluetooth::CanControl() const { return Controlled() != nullptr; }
void FBikeBluetooth::SetPower(int32 Watts) { if (FPeer* Peer = Controlled()) Peer->Control.SetPower(Watts); }
void FBikeBluetooth::SetFlatRoad(float RiderKg) { if (FPeer* Peer = Controlled()) Peer->Control.SetFlatRoad(RiderKg); }

void FBikeBluetooth::Shutdown(float RiderKg)
{
	if (!Link) return;
	TArray<FString> Ids;
	Peers.GetKeys(Ids);
	for (const FString& Id : Ids) Disconnect(Id, RiderKg);
	// Wait here, or the app would be gone before the trainer lets go. Pump() gives up after 1.5 s at the latest.
	while (Peers.Num())
	{
		Tick();
		FPlatformProcess::Sleep(0.01f);
	}
	Link.Reset();
	List.Reset();
	bScanning = false;
}
