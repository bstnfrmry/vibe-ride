#include "App/VibeRideGameMode.h"
#include "App/VibeRidePlayerController.h"
#include "App/Ride.h"
#include "Async/Async.h"
#include "Devices/Health.h"
#include "Devices/RideSession.h"
#include "Devices/TrainerSubsystem.h"
#include "Engine/GameInstance.h"
#include "GameFramework/SpectatorPawn.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformApplicationMisc.h"
#include "Mind/Mind.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Puzzle/SpokenDigits.h"
#include "UI/VibeRideHUD.h"
#include "UnrealClient.h"
#include "Voice/Voice.h"

#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

DEFINE_LOG_CATEGORY_STATIC(LogVibeRide, Log, All);

namespace
{
	const TCHAR* const Section = TEXT("VibeRide.Ride");
	constexpr uint32 Bit(ERideButton B) { return uint32(B); }
	constexpr uint32 MoveButtons = Bit(ERideButton::Left) | Bit(ERideButton::Up) | Bit(ERideButton::Right) | Bit(ERideButton::Down);
	constexpr uint32 TalkButtons = Bit(ERideButton::A) | Bit(ERideButton::Y) | Bit(ERideButton::Z);
	constexpr uint32 EraseButtons = Bit(ERideButton::B);
	constexpr uint32 UndoButtons = Bit(ERideButton::LeverL) | Bit(ERideButton::ShiftUpL) | Bit(ERideButton::ShiftDownL) | Bit(ERideButton::PowerUpL);
	constexpr uint32 RedoButtons = Bit(ERideButton::LeverR) | Bit(ERideButton::ShiftUpR) | Bit(ERideButton::ShiftDownR) | Bit(ERideButton::PowerUpR);
	constexpr uint32 PauseButtons = Bit(ERideButton::OnOffL) | Bit(ERideButton::OnOffR);

	FString PuzzleFile() { return FPaths::Combine(FPlatformProcess::UserSettingsDir(), TEXT("VibeRide"), TEXT("sudoku.txt")); }
	template<class T> int32 Limit(int32 V, T Low, T High) { return FMath::Clamp(V, int32(Low), int32(High)); }
}

struct FVibeRideImpl
{
	FSudoku Sudoku;
	FVoice Voice;
	FMind Mind;
	FRide Ride;
	FRideSession Session;
	/** Some of this ride was made up, so it stays out of Health. */
	bool bSimulated = false;

	/** Sentences are carried out in the order they were said, whichever is understood first. */
	struct FSentence { FString Said, Problem; TArray<FToolCall> Calls; bool bReady = false; };
	TArray<TSharedPtr<FSentence>> Sentences;

	bool bTalking = false;
	/** The d-pad: held down it moves on by itself. */
	uint32 Moving = 0;
	double MoveAt = 0;
	double SaidAt = -1e9;
	/** When the phase last changed or the legs last turned. The screen may sleep some time after everything went quiet. */
	double PhaseAt = 0;
	bool bAwake = false;
	int32 SavedVersion = -1;
	double NextRideSave = 300;
	/** A puzzle that arrives after a newer one was asked for is dropped. */
	TSharedPtr<int32> Making = MakeShared<int32>(0);

	// Rehearsal: rides by itself and speaks WAV files, to test everything without a person.
	TArray<FString> Lines;
	FString ShotFolder;
	int32 NextLine = 0;
	double NextLineAt = 0;
	bool bRehearsal = false;
	/** -Orders=2:Start,40:Finish gives orders by themselves at these seconds, to test the real thing, with its files and settings. */
	TArray<TPair<float, TFunction<void()>>> Orders;
};

AVibeRideGameMode::AVibeRideGameMode()
{
	PrimaryActorTick.bCanEverTick = true;
	HUDClass = AVibeRideHUD::StaticClass();
	PlayerControllerClass = AVibeRidePlayerController::StaticClass();
	DefaultPawnClass = nullptr;
}

AVibeRideGameMode::~AVibeRideGameMode() = default;

static UTrainerSubsystem* TrainerOf(const AActor* Actor) { return Actor->GetGameInstance()->GetSubsystem<UTrainerSubsystem>(); }

static void Tidy(FTargets& T)
{
	T.Minutes = Limit(T.Minutes, 1, 300);
	T.Watts = Limit(T.Watts, 30, 600);
	T.MaxBpm = T.MaxBpm <= 0 ? 0 : Limit(T.MaxBpm, 80, 220);
	if (T.RpmHigh <= 0 || T.RpmLow <= 0) T.RpmLow = T.RpmHigh = 0;
	else { T.RpmLow = Limit(T.RpmLow, 50, 150); T.RpmHigh = Limit(T.RpmHigh, T.RpmLow, 150); }
}

void AVibeRideGameMode::BeginPlay()
{
	Super::BeginPlay();
	Impl = MakeShared<FVibeRideImpl>();
	FTargets& T = Shown.Targets;
	int32 Level = int32(Shown.NextLevel);
	bool bSimulator = false;
	GConfig->GetInt(Section, TEXT("Minutes"), T.Minutes, GGameUserSettingsIni);
	GConfig->GetInt(Section, TEXT("Watts"), T.Watts, GGameUserSettingsIni);
	GConfig->GetInt(Section, TEXT("RpmLow"), T.RpmLow, GGameUserSettingsIni);
	GConfig->GetInt(Section, TEXT("RpmHigh"), T.RpmHigh, GGameUserSettingsIni);
	GConfig->GetInt(Section, TEXT("MaxBpm"), T.MaxBpm, GGameUserSettingsIni);
	GConfig->GetInt(Section, TEXT("Level"), Level, GGameUserSettingsIni);
	GConfig->GetBool(Section, TEXT("Simulator"), bSimulator, GGameUserSettingsIni);
	Tidy(T);
	Shown.NextLevel = ELevel(Limit(Level, 0, 2));
	Shown.Sudoku = &Impl->Sudoku;

	FString Folder;
	Impl->bRehearsal = FParse::Value(FCommandLine::Get(), TEXT("Rehearse="), Folder);
	FParse::Value(FCommandLine::Get(), TEXT("RehearseShots="), Impl->ShotFolder);
	const bool bStaged = Impl->bRehearsal || FCString::Strifind(FCommandLine::Get(), TEXT("HudDemo="));

	FString Timed;
	TArray<FString> Parts;
	FParse::Value(FCommandLine::Get(), TEXT("Orders="), Timed, false);
	Timed.ParseIntoArray(Parts, TEXT(","));
	for (const FString& Part : Parts)
	{
		static const TPair<const TCHAR*, EDo> Names[] = { { TEXT("Start"), EDo::Start }, { TEXT("Pause"), EDo::TogglePause }, { TEXT("Finish"), EDo::Finish },
			{ TEXT("Setup"), EDo::BackToSetup }, { TEXT("Simulator"), EDo::UseSimulator }, { TEXT("New"), EDo::NewPuzzle }, { TEXT("Quit"), EDo::Quit } };
		const float At = FCString::Atof(*Part);
		for (const auto& [Name, Do] : Names) if (Part.EndsWith(Name)) Impl->Orders.Emplace(At, [this, What = Do] { Order({ What }); });
		if (Part.EndsWith(TEXT("Talk"))) Impl->Orders.Emplace(At, [this] { TalkDown(); });
		if (Part.EndsWith(TEXT("Hush"))) Impl->Orders.Emplace(At, [this] { TalkUp(); });
		if (Part.EndsWith(TEXT("Redo"))) Impl->Orders.Emplace(At, [this] { Redo(); });
		if (Part.EndsWith(TEXT("Undo"))) Impl->Orders.Emplace(At, [this] { Undo(); });
	}

	UTrainerSubsystem* Trainer = TrainerOf(this);
	Trainer->SetSource(bSimulator || bStaged ? ETrainerSource::Simulator : ETrainerSource::Bluetooth);
	Trainer->OnButtons = [this](uint32 Before, uint32 Now)
	{
		const uint32 New = Now & ~Before;
		if (New & UndoButtons) Undo();
		if (New & RedoButtons) Redo();
		if (New & EraseButtons && OnGrid()) Erase(Shown.Selected);
		Impl->Moving = Now & MoveButtons;
		if (New & MoveButtons) { Move(New); Impl->MoveAt = FPlatformTime::Seconds() + 0.4; }
		// Only during a ride: the same button wakes the handlebar up, which must not start one.
		if (Now & ~Before & PauseButtons && (Shown.Phase == EPhase::Riding || Shown.Phase == EPhase::Paused))
		{
			// A number half typed counts, and the targets lock on resuming.
			const APlayerController* PC = GetWorld()->GetFirstPlayerController();
			if (AVibeRideHUD* Hud = PC ? Cast<AVibeRideHUD>(PC->GetHUD()) : nullptr) Hud->Settle();
			Order({ EDo::TogglePause });
		}
		const bool bWas = (Before & TalkButtons) != 0, bIs = (Now & TalkButtons) != 0;
		if (bIs && !bWas) TalkDown();
		if (bWas && !bIs) TalkUp();
	};

	FString Text;
	if (bStaged || !FFileHelper::LoadFileToString(Text, *PuzzleFile()) || !Impl->Sudoku.Load(Text)) Order({ EDo::NewPuzzle });
	Impl->SavedVersion = Impl->Sudoku.Version();
	if (bStaged && !Impl->bRehearsal) return;

	if (!bSimulator && !bStaged && Trainer->HasRemembered()) Trainer->Reconnect();
	Impl->Mind.Start(Impl->Sudoku.Briefing(), Impl->Sudoku.Tools());
	Impl->Voice.SetHint(Impl->Sudoku.SpeechHint());
	Impl->Voice.SetGuide(&SpokenDigits::Next);
	if (!Impl->bRehearsal) Impl->Voice.KeepIn(FString(FPlatformProcess::UserDir()) / TEXT("VibeRide/Voice"));
	Impl->Voice.OnHeard = [this](const FVoice::FHeard& Heard)
	{
		if (Heard.Text.IsEmpty() && Heard.Guided.IsEmpty()) return;
		TSharedPtr<FVibeRideImpl::FSentence> S = MakeShared<FVibeRideImpl::FSentence>();
		FToolCall Call;
		TArray<FToolCall> Named;
		const FString Free = SpokenDigits::WithoutFillers(Heard.Text);
		// Digits for the selected cell, unless it sounds more like a whole sentence, such as "B6 is 3" or "new puzzle".
		const bool bPlain = SpokenDigits::Read(Free, Heard.Tag, Call);
		const bool bDigits = bPlain || (SpokenDigits::Read(Heard.Guided, Heard.Tag, Call)
			&& (Heard.Cost <= FVoice::SureCost || (Heard.Cost <= 10 && !SpokenDigits::NamesCell(Heard.Text) && !Impl->Sudoku.Quick(Heard.Text, Named))));
		const FString Said = bDigits && !bPlain ? Heard.Guided : Heard.Text;
		UE_LOG(LogVibeRide, Log, TEXT("Heard \"%s\" in %.2f s"), *Said, Heard.Seconds);
		if (Said.IsEmpty()) return;
		S->Said = Said;
		Impl->Sentences.Add(S);
		Shown.Heard = Said;
		Shown.Did.Reset();
		Impl->SaidAt = FPlatformTime::Seconds();
		if (bDigits) { S->Calls.Add(Call); S->bReady = true; return; }
		if (Impl->Sudoku.Quick(Said, S->Calls)) { S->bReady = true; return; }
		Impl->Mind.Ask(Said, [S](const TArray<FToolCall>& Calls, const FString& Problem, double Took)
		{
			UE_LOG(LogVibeRide, Log, TEXT("Understood \"%s\" in %.2f s: %d calls %s"), *S->Said, Took, Calls.Num(), *Problem);
			S->Calls = Calls;
			S->Problem = Problem;
			S->bReady = true;
		});
	};
	Impl->Voice.Start();
	if (!Impl->bRehearsal) Health::Ask();
	// macOS may ask before an app writes in Documents. Better now than in the middle of the ride, and not on this thread, which would stop.
	// Plain system calls, as the question may still be open when the app quits.
	if (!Impl->bRehearsal)
	{
		const std::string Rides = TCHAR_TO_UTF8(*(FString(FPlatformProcess::UserDir()) / TEXT("VibeRide")));
		dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
			mkdir(Rides.c_str(), 0755);
			const std::string File = Rides + "/.check";
			const int Handle = open(File.c_str(), O_CREAT | O_WRONLY, 0644);
			if (Handle >= 0) { close(Handle); unlink(File.c_str()); }
		});
	}

	if (Impl->bRehearsal)
	{
		IFileManager::Get().FindFiles(Impl->Lines, *(Folder / TEXT("*.wav")), true, false);
		Impl->Lines.Sort();
		for (FString& Line : Impl->Lines) Line = Folder / Line;
		Trainer->SimSetAuto(true);
		Shown.Targets = FTargets();
		Shown.Targets.RpmLow = 80; Shown.Targets.RpmHigh = 95; Shown.Targets.MaxBpm = 160;
		Order({ EDo::Start });
	}
}

void AVibeRideGameMode::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UTrainerSubsystem* Trainer = TrainerOf(this)) Trainer->OnButtons = nullptr;
	if (Impl && !Impl->bRehearsal && (Shown.Phase == EPhase::Riding || Shown.Phase == EPhase::Paused) && Impl->Session.Stats().Seconds >= 30) Impl->Session.SaveTcx();
	FPlatformApplicationMisc::ControlScreensaver(FGenericPlatformApplicationMisc::EScreenSaverAction::Enable);
	Shown.Sudoku = nullptr;
	Impl.Reset();
	Super::EndPlay(Reason);
}

void AVibeRideGameMode::Order(const FOrder& What)
{
	if (!Impl) return;
	UTrainerSubsystem* Trainer = TrainerOf(this);
	const EPhase Was = Shown.Phase;
	// The targets are locked while riding.
	const bool bMayTune = Was != EPhase::Riding;
	auto Tune = [&](int32& Value) { if (bMayTune) { Value = What.Value; Tidy(Shown.Targets); Impl->Ride.SetTargets(Shown.Targets); } };
	auto End = [&]
	{
		Shown.Phase = EPhase::Done;
		Trainer->SetErg(false, Shown.Targets.Watts);
		if (!Impl->bRehearsal && Impl->Session.Stats().Seconds >= 30) UE_LOG(LogVibeRide, Log, TEXT("Ride saved to %s"), *Impl->Session.SaveTcx());
		if (!Impl->bRehearsal && !Impl->bSimulated && Impl->Session.Stats().Seconds >= 30) Impl->Session.SaveToHealth();
	};
	switch (What.Do)
	{
	case EDo::Start:
		if (Was != EPhase::Setup) return;
		Impl->Ride.Start(Shown.Targets);
		Impl->Session.Reset();
		Impl->bSimulated = false;
		Impl->NextRideSave = 300;
		Trainer->StopScan();
		Shown.Phase = EPhase::Riding;
		if (Shown.Selected == INDEX_NONE) Shown.Selected = FSudoku::Beside(INDEX_NONE, 0, 0);
		break;
	case EDo::TogglePause:
		if (Was == EPhase::Riding) { Shown.Phase = EPhase::Paused; Trainer->SetErg(false, Shown.Targets.Watts); }
		else if (Was == EPhase::Paused) { Shown.Phase = EPhase::Riding; Trainer->StopScan(); Impl->Ride.Resume(); }
		break;
	case EDo::Finish: if (Was == EPhase::Riding || Was == EPhase::Paused) End(); break;
	case EDo::BackToSetup: if (Was == EPhase::Done) Shown.Phase = EPhase::Setup; break;
	case EDo::SetMinutes: Tune(Shown.Targets.Minutes); break;
	case EDo::SetWatts: Tune(Shown.Targets.Watts); break;
	case EDo::SetMaxBpm: Tune(Shown.Targets.MaxBpm); break;
	case EDo::SetRpmLow:
		if (bMayTune && What.Value > 0) Shown.Targets.RpmHigh = FMath::Max(Shown.Targets.RpmHigh, What.Value + 5);
		Tune(Shown.Targets.RpmLow);
		break;
	case EDo::SetRpmHigh:
		if (bMayTune && What.Value > 0) Shown.Targets.RpmLow = Shown.Targets.RpmLow > 0 ? FMath::Min(Shown.Targets.RpmLow, What.Value - 5) : What.Value - 10;
		Tune(Shown.Targets.RpmHigh);
		break;
	case EDo::UseSimulator: Trainer->StopScan(); Trainer->SetSource(ETrainerSource::Simulator); Trainer->SimSetAuto(true); break;
	case EDo::UseBluetooth: Trainer->SetSource(ETrainerSource::Bluetooth); if (Trainer->HasRemembered()) Trainer->Reconnect(); break;
	case EDo::Scan: Trainer->SetSource(ETrainerSource::Bluetooth); Trainer->IsScanning() ? Trainer->StopScan() : Trainer->StartScan(); break;
	case EDo::Connect: Trainer->Connect(What.Text); break;
	case EDo::Disconnect: Trainer->Disconnect(What.Text); break;
	case EDo::SetLevel:
	{
		Shown.NextLevel = ELevel(Limit(What.Value, 0, 2));
		// A grid nobody wrote on gives way at once. One with work in it stays until a new puzzle is asked for.
		bool bWritten = false;
		for (int32 i = 0; i < 81; ++i) { const FSudoku::FCell& C = Impl->Sudoku.At(i); bWritten |= !C.bGiven && (C.Digit || C.Marks); }
		if (!bWritten && Impl->Sudoku.Level() != Shown.NextLevel) Order({ EDo::NewPuzzle });
		break;
	}
	case EDo::Select: Shown.Selected = What.Value >= 0 && What.Value < 81 ? What.Value : INDEX_NONE; break;
	case EDo::Quit: FPlatformMisc::RequestExit(false); break;
	case EDo::NewPuzzle:
	{
		// What was said about the old grid must not land on the new one.
		if (!What.Value) { Impl->Sentences.Reset(); while (Impl->Voice.Cancel()) {} }
		const int32 Turn = ++*Impl->Making;
		const ELevel Level = Shown.NextLevel;
		const int32 Seed = Impl->bRehearsal ? 7 : int32(FPlatformTime::Cycles64() & MAX_int32);
		Shown.bMakingPuzzle = true;
		Async(EAsyncExecution::ThreadPool, [Weak = TWeakObjectPtr<AVibeRideGameMode>(this), Alive = Impl->Making.ToWeakPtr(), Turn, Level, Seed]
		{
			FSudoku::FPuzzle Puzzle = FSudoku::Make(Level, Seed);
			AsyncTask(ENamedThreads::GameThread, [Weak, Alive, Turn, Level, Puzzle]
			{
				const TSharedPtr<int32> Latest = Alive.Pin();
				AVibeRideGameMode* Me = Weak.Get();
				if (!Me || !Me->Impl || !Latest || *Latest != Turn) return;
				Me->Impl->Sudoku.Start(Puzzle, Level);
				Me->Shown.bMakingPuzzle = false;
			});
		});
		break;
	}
	}
	if (Shown.Phase != Was) Impl->PhaseAt = FPlatformTime::Seconds();
	if (Impl->bRehearsal) return;
	const FTargets& T = Shown.Targets;
	GConfig->SetInt(Section, TEXT("Minutes"), T.Minutes, GGameUserSettingsIni);
	GConfig->SetInt(Section, TEXT("Watts"), T.Watts, GGameUserSettingsIni);
	GConfig->SetInt(Section, TEXT("RpmLow"), T.RpmLow, GGameUserSettingsIni);
	GConfig->SetInt(Section, TEXT("RpmHigh"), T.RpmHigh, GGameUserSettingsIni);
	GConfig->SetInt(Section, TEXT("MaxBpm"), T.MaxBpm, GGameUserSettingsIni);
	GConfig->SetInt(Section, TEXT("Level"), int32(Shown.NextLevel), GGameUserSettingsIni);
	GConfig->SetBool(Section, TEXT("Simulator"), Trainer->Source() == ETrainerSource::Simulator, GGameUserSettingsIni);
	if (What.Do == EDo::Start || What.Do == EDo::Quit || What.Do == EDo::UseSimulator || What.Do == EDo::UseBluetooth) GConfig->Flush(false, GGameUserSettingsIni);
}

void AVibeRideGameMode::Write(int32 Cell, int32 Digit) { if (Impl && Shown.Phase != EPhase::Setup) Impl->Sudoku.Write(Cell, Digit); }
void AVibeRideGameMode::ToggleMark(int32 Cell, int32 Digit) { if (Impl && Shown.Phase != EPhase::Setup) Impl->Sudoku.ToggleMark(Cell, Digit); }
void AVibeRideGameMode::Erase(int32 Cell) { if (Impl && Shown.Phase != EPhase::Setup) Impl->Sudoku.Erase(Cell); }

void AVibeRideGameMode::Undo()
{
	if (!Impl || Shown.Phase == EPhase::Setup) return;
	Shown.Heard.Reset();
	// A sentence still being worked out is the last thing the player did, so that is what goes.
	if (Impl->Voice.Cancel()) Shown.Did = TEXT("cancelled");
	else if (Impl->Sentences.Num()) { Impl->Sentences.Pop(); Shown.Did = TEXT("cancelled"); }
	else Shown.Did = Impl->Sudoku.Undo() ? TEXT("undone") : TEXT("nothing to undo");
	Impl->SaidAt = FPlatformTime::Seconds();
}

void AVibeRideGameMode::Redo()
{
	if (!Impl || Shown.Phase == EPhase::Setup) return;
	Shown.Heard.Reset();
	Shown.Did = Impl->Sudoku.Redo() ? TEXT("redone") : TEXT("nothing to redo");
	Impl->SaidAt = FPlatformTime::Seconds();
}

void AVibeRideGameMode::Move(uint32 Buttons)
{
	if (!OnGrid()) return;
	const auto Is = [&](ERideButton B) { return (Buttons & Bit(B)) != 0; };
	Shown.Selected = FSudoku::Beside(Shown.Selected, Is(ERideButton::Right) - Is(ERideButton::Left), Is(ERideButton::Down) - Is(ERideButton::Up));
}

void AVibeRideGameMode::TalkDown()
{
	if (!Impl || Impl->bTalking || Shown.Phase == EPhase::Setup) return;
	Impl->bTalking = true;
	// Digits go to the cell that is selected now, wherever the player moves while they are worked out.
	Shown.TalkingOf = Shown.Selected;
	Impl->Voice.Press(Shown.Selected);
	Impl->Mind.Warm();
}

void AVibeRideGameMode::TalkUp()
{
	if (!Impl || !Impl->bTalking) return;
	Impl->bTalking = false;
	Impl->Voice.Release();
}

void AVibeRideGameMode::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Impl) return;
	while (Impl->Orders.Num() && GetWorld()->GetRealTimeSeconds() > Impl->Orders[0].Key)
	{
		const TFunction<void()> Do = MoveTemp(Impl->Orders[0].Value);
		Impl->Orders.RemoveAt(0);
		Do();
		UE_LOG(LogVibeRide, Log, TEXT("Ordered: phase %d, %.0f s left, voice %d, \"%s\" %s %s"), int32(Shown.Phase), Shown.SecondsLeft, int32(Shown.Voice), *Shown.Heard, *Shown.Did, *Shown.VoiceProblem);
	}
	if (Impl->Moving && FPlatformTime::Seconds() >= Impl->MoveAt) { Move(Impl->Moving); Impl->MoveAt = FPlatformTime::Seconds() + 0.15; }
	UTrainerSubsystem* Trainer = TrainerOf(this);
	FView& V = Shown;
	const FRideSample& Live = Trainer->Live();

	V.bTrainerAway = Trainer->Source() == ETrainerSource::Bluetooth && !Trainer->TrainerReady() && !Live.bHasPower
		&& Trainer->Devices().ContainsByPredicate([](const FTrainerDevice& D) { return D.bPower && (D.bConnecting || (D.bConnected && D.bErgControl)); });
	if (V.Phase == EPhase::Riding)
	{
		Trainer->SetErg(true, V.Targets.Watts);
		Impl->Ride.Tick(DeltaTime, Live, V.bTrainerAway);
		if (Impl->Ride.IsPedalling()) { Impl->Session.Tick(DeltaTime, Live); Impl->bSimulated |= Trainer->Source() == ETrainerSource::Simulator; }
		if (!Impl->bRehearsal && Impl->Session.Stats().Seconds > Impl->NextRideSave) { Impl->NextRideSave += 300; Impl->Session.SaveTcx(); }
		if (Impl->Ride.IsOver()) Order({ EDo::Finish });
	}
	V.Live = V.Phase == EPhase::Riding ? Impl->Ride.Shown() : Live;
	V.Off = V.Phase == EPhase::Riding ? Impl->Ride.Off() : FOffTarget();
	V.Stats = Impl->Session.Stats();
	V.SecondsLeft = V.Phase == EPhase::Setup ? V.Targets.Minutes * 60. : Impl->Ride.SecondsLeft();
	V.bPedalling = Impl->Ride.IsPedalling();
	V.bErgReleased = V.Phase == EPhase::Riding && Trainer->ErgReleased();
	V.bSimulator = Trainer->Source() == ETrainerSource::Simulator;
	V.bScanning = Trainer->IsScanning();
	V.BluetoothStatus = Trainer->BluetoothStatus();
	V.bTrainerReady = Trainer->TrainerReady();
	V.bHeartReady = Trainer->HeartReady();
	V.bButtonsReady = Trainer->ButtonsReady();
	V.Devices.Reset();
	for (const FTrainerDevice& D : Trainer->Devices())
	{
		FDeviceLine& L = V.Devices.AddDefaulted_GetRef();
		L.Id = D.Id; L.Name = D.Name;
		L.bPower = D.bPower; L.bCadence = D.bCadence; L.bHeartRate = D.bHeartRate; L.bControls = D.bButtons;
		L.bConnecting = D.bConnecting; L.bConnected = D.bConnected;
	}
	if (Trainer->WatchConnected())
	{
		FDeviceLine& L = V.Devices.AddDefaulted_GetRef();
		L.Id = TEXT("watch"); L.Name = TEXT("Apple Watch");
		L.bHeartRate = L.bConnected = true;
	}
	Trainer->TellWatch(V.Phase, Live);

	while (!V.bMakingPuzzle && !Impl->Sudoku.WantsNew && Impl->Sentences.Num() && Impl->Sentences[0]->bReady)
	{
		const TSharedPtr<FVibeRideImpl::FSentence> S = Impl->Sentences[0];
		Impl->Sentences.RemoveAt(0);
		const FString Did = Impl->Sudoku.Apply(S->Calls);
		V.Heard = S->Said;
		V.Did = !S->Problem.IsEmpty() ? S->Problem : Did.IsEmpty() ? TEXT("nothing done") : Did;
		Impl->SaidAt = FPlatformTime::Seconds();
		UE_LOG(LogVibeRide, Log, TEXT("\"%s\" -> %s"), *V.Heard, *V.Did);
	}
	if (Impl->Sudoku.WantsNew)
	{
		V.NextLevel = *Impl->Sudoku.WantsNew;
		Impl->Sudoku.WantsNew.Reset();
		Order({ EDo::NewPuzzle, 1 });
	}
	V.SecondsSinceSaid = FPlatformTime::Seconds() - Impl->SaidAt;
	V.bWon = Impl->Sudoku.IsWon();

	// The handlebar and the voice do not count as activity for macOS.
	if (V.Phase == EPhase::Riding && V.bPedalling) Impl->PhaseAt = FPlatformTime::Seconds();
	// An iPad that sleeps would also lose the Watch.
	const bool bAwake = Trainer->WatchConnected() || (V.Phase != EPhase::Setup && FPlatformTime::Seconds() - FMath::Max(Impl->SaidAt, Impl->PhaseAt) < 900);
	if (bAwake != Impl->bAwake)
	{
		Impl->bAwake = bAwake;
		FPlatformApplicationMisc::ControlScreensaver(bAwake ? FGenericPlatformApplicationMisc::EScreenSaverAction::Disable : FGenericPlatformApplicationMisc::EScreenSaverAction::Enable);
	}

	const FVoice::EState State = Impl->Voice.State();
	V.VoiceProblem = Impl->Voice.Problem();
	if (V.VoiceProblem.IsEmpty() && Impl->Mind.Route() == FMind::ERoute::None) V.VoiceProblem = PLATFORM_IOS ? TEXT("Hold the Sudoku to talk, in simple sentences: Claude is not set up") : TEXT("No way to reach Claude: only simple sentences will work");
	V.VoiceLevel = Impl->Voice.Level();
	V.Voice = State == FVoice::EState::Listening ? FView::EVoice::Listening
		: State == FVoice::EState::Thinking || Impl->Sentences.Num() ? FView::EVoice::Working
		: State == FVoice::EState::Loading ? FView::EVoice::Loading
		: State == FVoice::EState::Ready ? FView::EVoice::Ready : FView::EVoice::Off;

	if (Impl->SavedVersion != Impl->Sudoku.Version() && !Impl->bRehearsal)
	{
		Impl->SavedVersion = Impl->Sudoku.Version();
		FFileHelper::SaveStringToFile(Impl->Sudoku.Save(), *PuzzleFile(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	if (!Impl->bRehearsal || V.Voice != FView::EVoice::Ready || V.bMakingPuzzle || GetWorld()->GetRealTimeSeconds() < Impl->NextLineAt) return;
	Impl->NextLineAt = GetWorld()->GetRealTimeSeconds() + 1;
	if (Impl->NextLine > 0 && !Impl->ShotFolder.IsEmpty()) FScreenshotRequest::RequestScreenshot(Impl->ShotFolder / FString::Printf(TEXT("%02d.png"), Impl->NextLine), false, false);
	if (Impl->NextLine < Impl->Lines.Num()) { Impl->Mind.Warm(); Impl->Voice.Feed(Impl->Lines[Impl->NextLine], Shown.Selected); }
	else if (Impl->NextLine > Impl->Lines.Num()) Order({ EDo::Quit });
	++Impl->NextLine;
}
