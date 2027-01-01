#include "TrainerSubsystem.h"
#include "BikeBluetooth.h"
#include "SimRider.h"
#include "Watch.h"
#include "Misc/ConfigCacheIni.h"

struct FTrainerImpl
{
	Bike::FSimRider Rider{FPlatformTime::Cycles()};
	Bike::FDeviceFeed RiderFeed{true};
	Bike::FControlQueue RiderControl;
	/** The simulator has its own clock, so a hitch cannot make its data look stale. */
	double RiderClock = 0;
	Bike::FErgController Erg;
	FBikeBluetooth Bluetooth;
	FWatchLink Watch;
	int32 SeenControls = 0;

	/** The simulated radio link: packets one way, commands and answers the other. */
	void TickRider(double DeltaTime)
	{
		RiderClock += DeltaTime;
		Rider.Tick(DeltaTime, [this](Bike::EChannel Channel, const Bike::Bytes& Data) { RiderFeed.Packet(Channel, Data.data(), Data.size(), RiderClock); });
		for (Bike::Bytes Command = RiderControl.Next(RiderClock); !Command.empty(); Command = RiderControl.Next(RiderClock))
		{
			RiderControl.OnWritten(true);
			const Bike::Bytes Reply = Rider.Write(Command);
			RiderControl.OnReply(Reply.data(), Reply.size());
		}
	}
	Bike::FReading ReadRider() const
	{
		Bike::FMixer Mixer;
		Mixer.Add(RiderFeed, RiderClock);
		return Mixer.Best;
	}
};

static const TCHAR* Section = TEXT("VibeRide.Devices");
static const TCHAR* RememberedKey = TEXT("Remembered");
static const TCHAR* KnownKey = TEXT("Known");
/** Only some trainers want to know, and only for the flat road, so nobody is asked. */
static constexpr float RiderKg = 75;

static FRideSample ToSample(const Bike::FReading& In)
{
	FRideSample Out;
	Out.bHasPower = In.Watts.has_value();
	Out.bHasCadence = In.Rpm.has_value();
	Out.bHasHeartRate = In.Bpm.has_value();
	Out.Watts = In.Watts.value_or(0);
	Out.Rpm = In.Rpm.value_or(0);
	Out.Bpm = In.Bpm.value_or(0);
	return Out;
}

UTrainerSubsystem::UTrainerSubsystem() = default;
UTrainerSubsystem::~UTrainerSubsystem() = default;

void UTrainerSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	if (GConfig) GConfig->GetArray(Section, RememberedKey, Remembered, GGameUserSettingsIni);
	TArray<FString> Lines;
	if (GConfig) GConfig->GetArray(Section, KnownKey, Lines, GGameUserSettingsIni);
	for (const FString& Line : Lines)
	{
		FString Id, Rest;
		if (Line.Split(TEXT(" "), &Id, &Rest) && Remembered.Contains(Id)) Known.Add(Id, Rest);
	}
	Impl = MakeShared<FTrainerImpl>();
	Impl->RiderControl.Open(Bike::ETrainerKind::Ftms);
}

void UTrainerSubsystem::Deinitialize()
{
	if (Impl) Impl->Bluetooth.Shutdown(RiderKg);
	Impl.Reset();
	OnButtons = nullptr; // Its captures may be gone already
	RealHeld = SimHeld = Held = 0;
	Super::Deinitialize();
}

void UTrainerSubsystem::SaveRemembered() const
{
	if (!GConfig) return;
	GConfig->SetArray(Section, RememberedKey, Remembered, GGameUserSettingsIni);
	TArray<FString> Lines;
	for (const auto& Each : Known) Lines.Add(Each.Key + TEXT(" ") + Each.Value);
	GConfig->SetArray(Section, KnownKey, Lines, GGameUserSettingsIni);
	GConfig->Flush(false, GGameUserSettingsIni);
}

void UTrainerSubsystem::Learn()
{
	bool bNew = false;
	for (const FTrainerDevice& Device : Devices())
	{
		if (!Device.bConnected || !Remembered.Contains(Device.Id)) continue;
		// Letters and not a number, so that the settings stay readable.
		const FString Now = FString::Printf(TEXT("-%s%s%s%s %s"), Device.bPower ? TEXT("p") : TEXT(""), Device.bCadence ? TEXT("c") : TEXT(""),
			Device.bHeartRate ? TEXT("h") : TEXT(""), Device.bButtons ? TEXT("b") : TEXT(""), *Device.Name);
		FString& Old = Known.FindOrAdd(Device.Id);
		if (Old.Equals(Now)) continue;
		Old = Now;
		bNew = true;
	}
	if (bNew) SaveRemembered();
}

void UTrainerSubsystem::Tick(float DeltaTime)
{
	if (!Impl) return;
	// The game may do anything in OnButtons, even shut this down.
	const TSharedPtr<FTrainerImpl> Keep = Impl;
	Impl->Bluetooth.Tick();
	Impl->Watch.Tick();
	Learn();
	for (const uint32 Now : Impl->Bluetooth.TakeButtons())
	{
		RealHeld = Now;
		UpdateButtons();
		if (!Impl) return;
	}
	const bool bSimulator = CurrentSource == ETrainerSource::Simulator;
	if (bSimulator) Impl->TickRider(DeltaTime);

	Bike::FReading Reading = bSimulator ? Impl->ReadRider() : Impl->Bluetooth.Read();
	// A strap is more exact, so the Watch only fills in.
	if (!bSimulator && !Reading.Bpm) Reading.Bpm = Impl->Watch.Bpm();
	Sample = ToSample(Reading);

	if (Impl->SeenControls != Impl->Bluetooth.ControlCount())
	{
		Impl->SeenControls = Impl->Bluetooth.ControlCount();
		if (!bSimulator) Impl->Erg.Resend();
	}
	// Without a trainer nothing would hear the commands, and the controller would believe they arrived.
	if (!CanControl()) { bReleased = false; return; }
	using ECommand = Bike::FErgController::ECommand;
	const Bike::FErgController::FCommand Command = Impl->Erg.Tick(DeltaTime, Reading);
	bReleased = Impl->Erg.Released();
	if (Command.Type == ECommand::Power)
	{
		if (bSimulator) Impl->RiderControl.SetPower(Command.Watts);
		else Impl->Bluetooth.SetPower(Command.Watts);
	}
	else if (Command.Type == ECommand::FlatRoad)
	{
		if (bSimulator) Impl->RiderControl.SetFlatRoad(RiderKg);
		else Impl->Bluetooth.SetFlatRoad(RiderKg);
	}
}

void UTrainerSubsystem::SetSource(ETrainerSource NewSource)
{
	if (!Impl || NewSource == CurrentSource) return;
	// Nobody steers the old source from here on, so do not leave it holding watts.
	if (CurrentSource == ETrainerSource::Bluetooth) Impl->Bluetooth.SetFlatRoad(RiderKg);
	else Impl->RiderControl.SetFlatRoad(RiderKg);
	CurrentSource = NewSource;
	Sample = {};
	Impl->Erg.Resend();
}

void UTrainerSubsystem::SetErg(bool bOn, int32 Watts) { if (Impl) Impl->Erg.Set(bOn, Watts); }
bool UTrainerSubsystem::CanControl() const { return Impl && (CurrentSource == ETrainerSource::Simulator || Impl->Bluetooth.CanControl()); }

bool UTrainerSubsystem::BluetoothAvailable() const { return FBikeBluetooth::Allowed(); }
FString UTrainerSubsystem::BluetoothStatus() const { return Impl ? Impl->Bluetooth.Status() : FString(); }
void UTrainerSubsystem::StartScan() { if (!Impl) return; Impl->Bluetooth.StartScan(); if (BluetoothAvailable()) Impl->Watch.Start(); }
bool UTrainerSubsystem::WatchConnected() const { return Impl && Impl->Watch.IsConnected(); }
void UTrainerSubsystem::TellWatch(EPhase Phase, const FRideSample& Live) { if (Impl) Impl->Watch.Tell(Phase, Live); }
void UTrainerSubsystem::StopScan() { if (Impl) Impl->Bluetooth.StopScan(); }
bool UTrainerSubsystem::IsScanning() const { return Impl && Impl->Bluetooth.IsScanning(); }
const TArray<FTrainerDevice>& UTrainerSubsystem::Devices() const
{
	static const TArray<FTrainerDevice> None;
	return Impl ? Impl->Bluetooth.Devices() : None;
}
void UTrainerSubsystem::Connect(const FString& Id)
{
	if (!Impl || !Devices().ContainsByPredicate([&](const FTrainerDevice& Each) { return Each.Id == Id; })) return;
	Impl->Bluetooth.Connect(Id);
	if (Remembered.Contains(Id)) return;
	Remembered.Add(Id);
	SaveRemembered();
}
void UTrainerSubsystem::Disconnect(const FString& Id)
{
	if (Impl) Impl->Bluetooth.Disconnect(Id, RiderKg);
	Known.Remove(Id);
	if (Remembered.Remove(Id)) SaveRemembered();
}
void UTrainerSubsystem::Reconnect()
{
	if (!Impl) return;
	TArray<FTrainerDevice> List;
	for (const FString& Id : Remembered)
	{
		FTrainerDevice& Device = List.AddDefaulted_GetRef();
		Device.Id = Id;
		FString Roles;
		if (const FString* Line = Known.Find(Id)) Line->Split(TEXT(" "), &Roles, &Device.Name);
		if (Device.Name.IsEmpty()) Device.Name = TEXT("Remembered device");
		Device.bPower = Roles.Contains(TEXT("p"));
		Device.bCadence = Roles.Contains(TEXT("c"));
		Device.bHeartRate = Roles.Contains(TEXT("h"));
		Device.bButtons = Roles.Contains(TEXT("b"));
	}
	Impl->Bluetooth.Reconnect(List);
	if (BluetoothAvailable()) Impl->Watch.Start();
}
bool UTrainerSubsystem::ButtonsReady() const { return bSimButtons || (Impl && Impl->Bluetooth.ButtonsReady()); }

void UTrainerSubsystem::UpdateButtons()
{
	const uint32 Before = Held;
	Held = RealHeld | SimHeld;
	if (Held == Before || !OnButtons) return;
	// A copy, because the callback may replace itself.
	const TFunction<void(uint32, uint32)> Call = OnButtons;
	Call(Before, Held);
}

void UTrainerSubsystem::SimButtons(uint32 Now)
{
	bSimButtons = true;
	SimHeld = Now;
	UE_LOG(LogVibeRideDevices, Verbose, TEXT("Pretending buttons %04x"), Now);
	UpdateButtons();
}

void UTrainerSubsystem::SimNudgeEffort(float Watts) { if (Impl) Impl->Rider.NudgeEffort(Watts); }
void UTrainerSubsystem::SimNudgeCadence(float Rpm) { if (Impl) Impl->Rider.NudgeCadence(Rpm); }
void UTrainerSubsystem::SimSetAuto(bool bOn) { if (Impl) Impl->Rider.SetAuto(bOn); }
bool UTrainerSubsystem::SimAuto() const { return Impl && Impl->Rider.IsAuto(); }
void UTrainerSubsystem::SimForce(float Watts, float Rpm, float Bpm)
{
	if (!Impl) return;
	Impl->Rider.Force(Watts, Rpm, Bpm);
	if (CurrentSource != ETrainerSource::Simulator) return;
	// Send the packets now, so Live() is right in this very frame.
	Impl->TickRider(0);
	Sample = ToSample(Impl->ReadRider());
}
