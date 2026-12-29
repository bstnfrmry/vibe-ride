#pragma once
#include "BikeProtocols.h"
#include "TrainerSubsystem.h"

/** Verbose by default: the first rides with real hardware happen without a debugger. */
DECLARE_LOG_CATEGORY_EXTERN(LogVibeRideDevices, Verbose, All);

/** CoreBluetooth client. Use from the game thread only; Bluetooth itself runs on its own queue. */
class FBikeBluetooth
{
public:
	FBikeBluetooth();
	~FBikeBluetooth();
	/** Whether this app may use Bluetooth at all. macOS kills apps that try without a usage text in their Info.plist. */
	static bool Allowed();
	FString Status() const;
	void StartScan();
	void StopScan();
	bool IsScanning() const { return bScanning; }
	const TArray<FTrainerDevice>& Devices() const { return List; }
	void Connect(const FString& Id);
	/** Connects to devices from earlier launches as soon as they show up. */
	/** Each with its id, and the name and roles it had last time. */
	void Reconnect(const TArray<FTrainerDevice>& Known);
	void Disconnect(const FString& Id, float RiderKg);

	/** Handles everything that arrived since the last call, and sends what is due. */
	void Tick();
	Bike::FReading Read() const;
	bool CanControl() const;
	/** Goes up whenever a trainer becomes ready for commands, also after a reconnect. */
	int32 ControlCount() const { return Controls; }
	void SetPower(int32 Watts);
	void SetFlatRoad(float RiderKg);
	/** The handlebar answered and its buttons work. */
	bool ButtonsReady() const;
	/** Every state the buttons went through since the last call, so that a tap shorter than a frame still counts. */
	TArray<uint32> TakeButtons() { return MoveTemp(ButtonStates); }
	/** Releases resistance and disconnects. Waits for the trainer to confirm, but briefly. */
	void Shutdown(float RiderKg);

private:
	struct FLink;
	struct FPeer;
	FPeer* Controlled() const;
	void Pump();
	void Open();
	void UpdateButtons();
	TArray<FTrainerDevice> List;
	TMap<FString, TSharedPtr<FPeer>> Peers;
	TSharedPtr<FLink, ESPMode::ThreadSafe> Link;
	bool bScanning = false;
	int32 State = 0, Controls = 0;
	uint32 Pressed = 0;
	TArray<uint32> ButtonStates;
	/** The last thing that went wrong, shown for a few seconds. */
	FString Problem;
	double ProblemUntil = 0;
};
