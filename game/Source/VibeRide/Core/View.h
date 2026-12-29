#pragma once
#include "Core/Types.h"
#include "Puzzle/Sudoku.h"

struct FDeviceLine
{
	FString Id, Name;
	bool bPower = false, bCadence = false, bHeartRate = false, bControls = false; // bControls: handlebar buttons
	bool bConnecting = false, bConnected = false;
};

/** Everything the screens show. Filled by the game mode each frame. */
struct FView
{
	EPhase Phase = EPhase::Setup;
	FTargets Targets;
	FRideSample Live;         // smoothed for reading, about 3 s for watts
	FOffTarget Off;           // already steadied: only after some seconds out of the target
	FRideStats Stats;
	double SecondsLeft = 0;   // the countdown
	bool bPedalling = false;  // the countdown waits while the rider does not pedal
	bool bErgReleased = false;// resistance let go because the legs were too slow
	bool bSimulator = false;

	bool bScanning = false;
	FString BluetoothStatus;
	TArray<FDeviceLine> Devices;
	bool bTrainerReady = false, bHeartReady = false, bButtonsReady = false;
	bool bTrainerAway = false; // one was chosen, but it is not there now

	/** The one grey line: what was heard, what was done. */
	FString Heard, Did;
	double SecondsSinceSaid = 1e9;
	enum class EVoice : uint8 { Off, Loading, Ready, Listening, Working } Voice = EVoice::Off;
	float VoiceLevel = 0;
	FString VoiceProblem;     // a few words, empty when all is well

	bool bMakingPuzzle = false;
	ELevel NextLevel = ELevel::Medium;
	const FSudoku* Sudoku = nullptr;
	int32 Selected = INDEX_NONE; // the cell that digits go to, said or typed
	int32 TalkingOf = INDEX_NONE; // the one selected when the talk button went down
	bool bWon = false;
};

enum class EDo : uint8
{
	Start, TogglePause, Finish, BackToSetup,
	SetMinutes, SetWatts, SetRpmLow, SetRpmHigh, SetMaxBpm, // Value is the new number, 0 turns an optional one off
	UseSimulator, UseBluetooth, Scan, Connect, Disconnect,   // Text is the device id
	SetLevel, NewPuzzle, Select, Quit                         // Value: ELevel, 1 when asked for by voice, cell
};

struct FOrder { EDo Do; int32 Value = 0; FString Text; };
