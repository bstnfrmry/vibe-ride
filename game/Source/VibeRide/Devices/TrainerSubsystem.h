#pragma once
#include "Core/Types.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "TrainerSubsystem.generated.h"

enum class ETrainerSource : uint8 { Simulator, Bluetooth };

/** The Zwift Ride handlebar. L and R are its two halves. */
enum class ERideButton : uint32
{
	Left = 0x1, Up = 0x2, Right = 0x4, Down = 0x8,
	A = 0x10, B = 0x20, Y = 0x40, Z = 0x80,
	ShiftUpL = 0x100, ShiftDownL = 0x200, PowerUpL = 0x400, OnOffL = 0x800,
	ShiftUpR = 0x1000, ShiftDownR = 0x2000, PowerUpR = 0x4000, OnOffR = 0x8000,
	LeverL = 0x10000, LeverR = 0x20000, // the brake levers, once pulled far enough
};

struct FTrainerDevice
{
	FString Id, Name;
	int32 Rssi = 0;
	bool bPower = false, bCadence = false, bHeartRate = false, bErgControl = false, bButtons = false;
	bool bConnecting = false, bConnected = false;
};

/** The one place the game gets rider data from and controls resistance through. */
UCLASS()
class UTrainerSubsystem : public UGameInstanceSubsystem, public FTickableGameObject
{
	GENERATED_BODY()
public:
	UTrainerSubsystem();
	virtual ~UTrainerSubsystem();
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UTrainerSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickable() const override { return !IsTemplate(); }
	virtual bool IsTickableWhenPaused() const override { return true; }

	const FRideSample& Live() const { return Sample; }
	ETrainerSource Source() const { return CurrentSource; }
	void SetSource(ETrainerSource NewSource);

	/** Holds the trainer at a wattage. Off means free riding on a flat road. Safe to call every frame. */
	void SetErg(bool bOn, int32 Watts);
	bool ErgReleased() const { return bReleased; }
	/** True once a source that takes ERG commands is ready. */
	bool CanControl() const;

	/** The trainer takes commands. Always true for the simulator. */
	bool TrainerReady() const { return CanControl(); }
	/** A heart rate came in during the last seconds. */
	bool HeartReady() const { return Sample.bHasHeartRate; }
	/** The handlebar answered, or SimButtons was used. */
	bool ButtonsReady() const;

	/** The buttons held down, as ERideButton bits, whatever the source. */
	uint32 Buttons() const { return Held; }
	/** Called on the game thread for every change, in order, also when a lost handlebar lets go of everything. */
	TFunction<void(uint32 Before, uint32 Now)> OnButtons;

	// Bluetooth. Never starts on its own, because macOS asks the player for permission.
	bool BluetoothAvailable() const;
	FString BluetoothStatus() const;
	void StartScan();
	void StopScan();
	bool IsScanning() const;
	const TArray<FTrainerDevice>& Devices() const;
	/** Also remembers the device for Reconnect(). */
	void Connect(const FString& Id);
	/** Also forgets it. */
	void Disconnect(const FString& Id);
	bool HasRemembered() const { return Remembered.Num() > 0; }
	/** Connects to the remembered devices as they show up. Does nothing, and asks for nothing, when there are none. */
	void Reconnect();

	/** The Apple Watch app sends its heart rate. It counts when no strap does. iPad only, and starts along with the rest of Bluetooth. */
	bool WatchConnected() const;
	void TellWatch(EPhase Phase, const FRideSample& Live);

	// Simulated rider.
	void SimNudgeEffort(float Watts);
	void SimNudgeCadence(float Rpm);
	/** Rides by itself, with surges and breathers. */
	void SimSetAuto(bool bOn);
	bool SimAuto() const;
	/** For screenshots and tests: jump to these values at once. */
	void SimForce(float Watts, float Rpm, float Bpm);
	/** Pretends that exactly these buttons are held. */
	void SimButtons(uint32 Now);

private:
	FRideSample Sample;
	ETrainerSource CurrentSource = ETrainerSource::Simulator;
	bool bReleased = false, bSimButtons = false;
	void SaveRemembered() const;
	/** Keeps the name and the roles of remembered devices, so they can be shown before they wake up. */
	void Learn();
	void UpdateButtons();
	TArray<FString> Remembered;
	TMap<FString, FString> Known; // by id: the roles, a space, the name
	/** What the handlebar and the simulator hold, and both together. */
	uint32 RealHeld = 0, SimHeld = 0, Held = 0;
	TSharedPtr<struct FTrainerImpl> Impl; // shared, because generated code cannot delete an incomplete type
};
