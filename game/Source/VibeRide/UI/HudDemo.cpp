// Development only: shows each screen with made-up, awkward data and saves pictures.
// VibeRide.uproject -game -HudDemo=<dir> writes setup.png, ride.png and so on, then quits. More flags:
// -HudOnly=ride,setup: only states whose name starts so. -HudHits: outlines every area that can be clicked, logs small or overlapping ones,
// clicks the middle of each and logs what it asks for. It also types on both kinds of keyboard and checks the outcome.
#include "UI/VibeRideHUD.h"
#if !UE_BUILD_SHIPPING
#include "App/VibeRideGameMode.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "UI/Style.h"
#include "UnrealClient.h"

using namespace Ui;

namespace
{
	/** Brings the screen along even when the game mode does not. */
	struct FInstall
	{
		FInstall()
		{
			FGameModeEvents::OnGameModePostLoginEvent().AddLambda([](AGameModeBase*, APlayerController* PC)
			{
				if (FCString::Strifind(FCommandLine::Get(), TEXT("-HudDemo=")) && PC && !Cast<AVibeRideHUD>(PC->GetHUD())) PC->ClientSetHUD(AVibeRideHUD::StaticClass());
			});
		}
	} Install;

	const TCHAR* Answer = TEXT("534678912672195348198342567859761423426853791713924856961537284287419635345286179");
	const TCHAR* Printed = TEXT("530070000600195000098000060800060003400803001700020006060000280000419005000080079");

	void Fill(FSudoku& S, bool bAll)
	{
		FSudoku::FPuzzle Puzzle;
		for (int32 i = 0; i < 81; ++i) { Puzzle.Givens[i] = Printed[i] - '0'; Puzzle.Solution[i] = Answer[i] - '0'; }
		S.Start(Puzzle, ELevel::Medium);
		FRandomStream Dice(11);
		for (int32 i = 0; i < 81; ++i)
		{
			if (S.At(i).bGiven) continue;
			if (bAll || Dice.FRand() < 0.35f) S.Write(i, Answer[i] - '0');
			else if (const float Kind = Dice.FRand(); Kind < 0.75f) { S.ToggleMark(i, Answer[i] - '0'); for (int32 k = 0; k < 2; ++k) if (const int32 D = Dice.RandRange(1, 9); !(S.At(i).Marks >> D & 1)) S.ToggleMark(i, D); }
		}
		if (bAll) return;
		S.Erase(15); S.ToggleMark(15, 3); S.ToggleMark(15, 5);
		for (const int32 Full : { 2, 16, 43, 44, 72 }) { S.Erase(Full); for (int32 D = 1; D <= 9; ++D) S.ToggleMark(Full, D); }
	}
}

bool AVibeRideHUD::DrawDemo()
{
	static FString Folder, Only;
	static const bool bDemo = FParse::Value(FCommandLine::Get(), TEXT("HudDemo="), Folder), bHits = FParse::Param(FCommandLine::Get(), TEXT("HudHits"));
	if (!bDemo) return false;
	static FSudoku Half, Full, Empty;
	static FView Base;
	static FSudoku Told, Most;
	static int32 Frames = 0;
	if (!Base.Sudoku)
	{
		FParse::Value(FCommandLine::Get(), TEXT("HudOnly="), Only, false);
		Fill(Half, false);
		Fill(Full, true);
		Fill(Told, false);
		Told.Erase(15);
		Fill(Most, true);
		for (int32 i = 0; i < 81; ++i) if (Most.At(i).Digit % 3 == 0) Most.Erase(i);
		FSudoku::FPuzzle Blank;
		Empty.Start(Blank, ELevel::Easy);
		Base.Sudoku = &Half;
		Base.Phase = EPhase::Riding;
		Base.Targets = { 45, 180, 85, 95, 160 };
		Base.Live.Watts = 183; Base.Live.Rpm = 91; Base.Live.Bpm = 148;
		Base.Live.bHasPower = Base.Live.bHasCadence = Base.Live.bHasHeartRate = true;
		Base.SecondsLeft = 1522; Base.bPedalling = true; Base.bTrainerReady = Base.bHeartReady = true;
		Base.Stats.Seconds = 1178; Base.Stats.AvgWatts = 178; Base.Stats.AvgRpm = 89; Base.Stats.AvgBpm = 143; Base.Stats.Kilojoules = 211;
		Base.Voice = FView::EVoice::Ready;
	}
	static const auto Device = [](FView& V, const TCHAR* Name, int32 Role, bool bConnected, bool bConnecting = false)
	{
		FDeviceLine& D = V.Devices.AddDefaulted_GetRef();
		D.Id = FString::Printf(TEXT("id%d"), V.Devices.Num());
		D.Name = Name; D.bPower = D.bCadence = Role == 0; D.bHeartRate = Role == 1; D.bControls = Role == 2; D.bConnected = bConnected; D.bConnecting = bConnecting;
	};
	static const auto Say = [](FView& V, const TCHAR* Heard, const TCHAR* Did, double Ago = 1) { V.Heard = Heard; V.Did = Did; V.SecondsSinceSaid = Ago; };
	using EVoice = FView::EVoice;

	const TArray<TPair<const TCHAR*, TFunction<void(FView&)>>> All = {
		{ TEXT("setup"), [](FView& V) { V.Phase = EPhase::Setup; Device(V, TEXT("KICKR CORE 5A21"), 0, true); Device(V, TEXT("Polar H10 A1B2C3D4"), 1, true); Device(V, TEXT("Zwift Click"), 2, true); V.bButtonsReady = true; } },
		{ TEXT("setup-choose"), [](FView& V)
		{
			V.Phase = EPhase::Setup; V.bTrainerReady = V.bHeartReady = false; V.bScanning = true; V.NextLevel = ELevel::Hard; V.bMakingPuzzle = true;
			V.Targets = { 120, 1000, 100, 120, 200 };
			for (const TCHAR* Name : { TEXT("KICKR CORE 5A21"), TEXT("Wahoo KICKR SNAP of the upstairs neighbour, second floor"), TEXT("") }) Device(V, Name, 0, false);
			Device(V, TEXT("Polar H10 A1B2C3D4 with a very long name"), 1, false, true); Device(V, TEXT("Zwift Ride handlebar"), 2, false); Device(V, TEXT("Zwift Click"), 2, false);
		} },
		{ TEXT("setup-asleep"), [](FView& V) { V.Phase = EPhase::Setup; V.bTrainerReady = V.bHeartReady = false; V.bTrainerAway = true; Device(V, TEXT("KICKR CORE 5A21"), 0, false, true); Device(V, TEXT("Polar H10"), 1, false, true); Device(V, TEXT("Zwift Ride"), 2, false, true); V.BluetoothStatus = TEXT("Connecting to KICKR CORE 5A21..."); } },
		{ TEXT("setup-none"), [](FView& V) { V.Phase = EPhase::Setup; V.bTrainerReady = V.bHeartReady = false; V.Targets = { 45, 150, 0, 0, 0 }; V.BluetoothStatus = TEXT("Bluetooth is off. Turn it on in System Settings."); } },
		{ TEXT("setup-simulator"), [](FView& V) { V.Phase = EPhase::Setup; V.bSimulator = true; V.Targets.RpmLow = V.Targets.RpmHigh = 0; V.NextLevel = ELevel::Easy; } },
		{ TEXT("setup-typing"), [this](FView& V) { V.Phase = EPhase::Setup; Focused = TEXT("Watts"); Typed = TEXT("21"); TypedAt = FPlatformTime::Seconds(); Device(V, TEXT("KICKR CORE 5A21"), 0, true); } },
		{ TEXT("ride"), [](FView& V) { V.Selected = 15; Say(V, TEXT("B7 is either 3 or 5"), TEXT("B7: 3 5")); } },
		{ TEXT("ride-said"), [](FView& V) { Say(V, TEXT("B7 is either 3 or 5"), TEXT("B7: 3 5")); V.Sudoku = &Told; if (Frames == 3) Told.ToggleMark(15, 3); if (Frames == 4) Told.ToggleMark(15, 5); } },
		{ TEXT("ride-start"), [](FView& V) { V.SecondsLeft = 7200; V.bPedalling = false; V.Live.Watts = V.Live.Rpm = 0; V.Live.Bpm = 71; V.Voice = EVoice::Loading; } },
		{ TEXT("ride-low"), [](FView& V) { V.Live.Watts = 96; V.Live.Rpm = 47; V.Off = { -1, -1, 0 }; V.bErgReleased = true; V.Selected = 43; Say(V, TEXT("cross out the seven everywhere in the middle box and then also put a four or maybe a nine in F8"), TEXT("D4 D6: no 7, F8: 4 9")); } },
		{ TEXT("ride-high"), [](FView& V) { V.SecondsLeft = 5021; V.Live.Watts = 1043; V.Live.Rpm = 121; V.Live.Bpm = 184; V.Off = { 1, 1, 1 }; V.Voice = EVoice::Listening; V.VoiceLevel = 0.6f; V.Selected = V.TalkingOf = 40; } },
		{ TEXT("ride-off"), [](FView& V) { V.Targets.RpmLow = V.Targets.RpmHigh = V.Targets.MaxBpm = 0; V.Voice = EVoice::Working; Say(V, TEXT("what is the weather"), TEXT(""), 0.5); } },
		{ TEXT("ride-bare"), [](FView& V) { V.Targets.RpmLow = V.Targets.RpmHigh = V.Targets.MaxBpm = 0; V.Live = FRideSample(); V.Live.bHasPower = true; V.Live.Watts = 178; V.Voice = EVoice::Off; V.VoiceProblem = TEXT("Microphone not allowed. Turn it on in System Settings."); } },
		{ TEXT("ride-lost"), [](FView& V) { V.Live = FRideSample(); V.bPedalling = false; V.bTrainerReady = false; V.bTrainerAway = true; V.VoiceProblem = TEXT("No internet, simple sentences still work"); } },
		{ TEXT("ride-fading"), [](FView& V) { Say(V, TEXT("undo"), TEXT("Undone"), 9); V.Targets.RpmLow = 0; } },
		{ TEXT("ride-selected"), [this](FView& V) { V.Selected = 74; Mouse = Ui::GridCorner(P) + FVector2D(2.83, 8.5) * Ui::CellSize; } },
		{ TEXT("ride-most"), [](FView& V) { V.Sudoku = &Most; V.Selected = 40; V.bButtonsReady = true; } },
		{ TEXT("ride-empty"), [](FView& V) { V.Sudoku = nullptr; V.bMakingPuzzle = true; } },
		{ TEXT("ride-won"), [](FView& V) { V.Sudoku = &Full; V.bWon = true; V.SecondsLeft = 9; } },
		{ TEXT("paused"), [](FView& V) { V.Phase = EPhase::Paused; V.SecondsLeft = 5021; V.Selected = 15; } },
		{ TEXT("paused-lost"), [this](FView& V) { V.Phase = EPhase::Paused; V.bTrainerReady = false; Device(V, TEXT("KICKR CORE 5A21"), 0, false); V.Targets.RpmLow = V.Targets.RpmHigh = V.Targets.MaxBpm = 0; Focused = TEXT("Watts"); } },
		{ TEXT("done"), [](FView& V) { V.Phase = EPhase::Done; V.SecondsLeft = 0; V.Stats.Seconds = 5400; V.Stats.Kilojoules = 1277; V.Selected = 15; } },
		{ TEXT("done-won"), [](FView& V) { V.Phase = EPhase::Done; V.SecondsLeft = 0; V.Stats = FRideStats(); V.Stats.Seconds = 312; V.Stats.AvgWatts = 1043; V.Sudoku = &Full; V.bWon = true; } } };

	static TArray<int32> Run;
	if (Run.IsEmpty())
	{
		TArray<FString> Wanted;
		Only.ParseIntoArray(Wanted, TEXT(","));
		for (int32 i = 0; i < All.Num(); ++i) if (Wanted.IsEmpty() || Wanted.ContainsByPredicate([&](const FString& W) { return FString(All[i].Key).StartsWith(W); })) Run.Add(i);
	}
	DemoTime += FMath::Min(FApp::GetDeltaTime(), 0.1); // a loading hitch must not skip a screen
	constexpr float Lead = 1, Each = 1;
	const int32 At = FMath::Clamp(int32((DemoTime - Lead) / Each), 0, FMath::Max(0, Run.Num() - 1));
	if (Run.IsEmpty() || DemoTime > Lead + Run.Num() * Each + 1)
	{
		if (bHits) TypeDemo();
		FPlatformMisc::RequestExit(false);
		return true;
	}
	const auto& [Name, Make] = All[Run[At]];
	if (DemoState != At) { DemoState = At; Eased.Reset(); SeenVersion = INDEX_NONE; FMemory::Memzero(Fresh); Frames = 0; if (FString(Name) == TEXT("ride-low")) Fresh[30] = Fresh[32] = Fresh[52] = 6; }

	++Frames;
	FView V = Base;
	Focused.Reset();
	Typed.Reset();
	LastPhase = EPhase(255);
	Mouse = FVector2D(-1, -1);
	bPressed = bRightPressed = bDown = false;
	FMemory::Memzero(DevicePage);
	bPointer = true;
	Hits.Reset();
	DemoView = &V;
	Make(V);
	LastPhase = V.Phase; // so that the state's own keyboard cursor stays
	DrawScreen(V);
	Asked.Reset();
	const bool bShoot = DemoTime > Lead + (At + 0.75f) * Each && DemoShot < At;
	if (bHits)
	{
		const auto Boxes = Hits;
		if (bShoot) PokeDemo(Name, V);
		for (const auto& [What, B] : Boxes) P.Frame(B, 1, Hex(0xFF00FF));
	}
	if (bShoot) { DemoShot = At; FScreenshotRequest::RequestScreenshot(Folder / Name + TEXT(".png"), true, false); }
	DemoView = nullptr;
	return true;
}

void AVibeRideHUD::PokeDemo(const TCHAR* State, const FView& V)
{
	const auto Boxes = Hits;
	for (int32 i = 0; i < Boxes.Num(); ++i)
	{
		const FBox2D B = Boxes[i].Value;
		if (B.GetSize().Y < 56 || B.GetSize().X < 50) UE_LOG(LogTemp, Display, TEXT("HudDemo: %s SMALL %.0f x %.0f at %.0f, %.0f"), State, B.GetSize().X, B.GetSize().Y, B.Min.X, B.Min.Y);
		if (B.Min.X < 0 || B.Min.Y < 0 || B.Max.X > P.W || B.Max.Y > P.H) UE_LOG(LogTemp, Display, TEXT("HudDemo: %s OUTSIDE at %.0f, %.0f"), State, B.Min.X, B.Min.Y);
		for (int32 k = 0; k < i; ++k) if (B.Intersect(Boxes[k].Value) && B.Overlap(Boxes[k].Value).GetArea() > 1) UE_LOG(LogTemp, Display, TEXT("HudDemo: %s OVERLAP at %.0f, %.0f"), State, B.Min.X, B.Min.Y);
	}
	// A click in the middle of each area and near its corners. Drawn unseen, as the pointer would find it.
	const float Was = P.Alpha;
	for (const auto& [What, B] : Boxes)
	{
		FString Out;
		for (const FVector2D Part : { FVector2D(0.5, 0.5), FVector2D(0.03, 0.03), FVector2D(0.97, 0.97) })
		{
			Asked.Reset();
			FMemory::Memzero(DevicePage);
			Mouse = B.Min + B.GetSize() * Part;
			bPressed = true;
			Held.Reset();
			Focused.Reset();
			DrawScreen(V);
			FString Did;
			for (const auto& [Words, Do] : Asked) Did += Words.TrimEnd() + TEXT("; ");
			if (!Focused.IsEmpty()) Did += TEXT("focus ") + Focused;
			for (const int32 Page : DevicePage) if (Page) Did += TEXT("next page");
			Out += TEXT(" | ") + (Did.IsEmpty() ? FString(TEXT("NOTHING")) : Did);
		}
		UE_LOG(LogTemp, Display, TEXT("HudDemo: %s click %.0f,%.0f%s"), State, B.GetCenter().X, B.GetCenter().Y, *Out);
	}
	if (FString(State) == TEXT("ride-selected") && Boxes.Num())
	{
		// Each of the nine places: the other button, in C9.
		const FBox2D Grid = Boxes[0].Value;
		const double Cell = Grid.GetSize().X / 9;
		for (int32 D = 1; D <= 9; ++D)
		{
			constexpr int32 At = 26;
			Asked.Reset();
			Mouse = Grid.Min + FVector2D(At % 9 + ((D - 1) % 3 + 0.5) / 3, At / 9 + ((D - 1) / 3 + 0.5) / 3) * Cell;
			bRightPressed = true;
			DrawScreen(V);
			const bool bGood = Asked.Num() && Asked[0].Key == FString::Printf(TEXT("mark %d at %d"), D, At);
			UE_LOG(LogTemp, Display, TEXT("HudDemo: key %s: right click candidate %d"), bGood ? TEXT("ok") : TEXT("WRONG"), D);
		}
	}
	Mouse = FVector2D(-1, -1);
	P.Alpha = Was;
	FMemory::Memzero(DevicePage);
	Focused.Reset();
	Eased.Reset();
	P.Rect(Area(0, 0, P.W + 1, P.H + 1), Ground);
	DrawScreen(V);
	Asked.Reset();
}

void AVibeRideHUD::TypeDemo()
{
	// As the Mac sends them: key code, then the character without Command or Option.
	FSlateApplication& App = FSlateApplication::Get();
	FView V;
	V.Phase = EPhase::Riding;
	V.Selected = 14;
	DemoView = &V;
	auto Try = [&](const TCHAR* What, uint32 Code, TCHAR Letter, bool bShift, bool bCommand, const TCHAR* Want, bool bRepeat = false)
	{
		Asked.Reset();
		const FKeyEvent Event(FInputKeyManager::Get().GetKeyFromCodes(Code, Letter), FModifierKeysState(bShift, false, false, false, false, false, bCommand, false, false), 0, bRepeat, Letter, Code);
		App.ProcessKeyDownEvent(Event);
		FString Got;
		for (const auto& [Words, Do] : Asked) Got += Words.TrimEnd() + TEXT("; ");
		App.ProcessKeyUpEvent(Event);
		UE_LOG(LogTemp, Display, TEXT("HudDemo: key %s: %s %s"), Got == Want ? TEXT("ok") : TEXT("WRONG"), What, *Got);
	};
	Try(TEXT("qwerty 3"), 0x14, '3', false, false, TEXT("write 3 at 14; "));
	Try(TEXT("qwerty shift 3"), 0x14, '3', true, false, TEXT("mark 3 at 14; "));
	Try(TEXT("azerty \" (3)"), 0x14, '"', false, false, TEXT("write 3 at 14; "));
	Try(TEXT("azerty shift 3"), 0x14, '3', true, false, TEXT("mark 3 at 14; "));
	Try(TEXT("azerty paragraph (6)"), 0x16, 0xA7, false, false, TEXT("write 6 at 14; "));
	Try(TEXT("azerty e acute (2)"), 0x13, 0xE9, false, false, TEXT("write 2 at 14; "));
	Try(TEXT("azerty a grave (0)"), 0x1D, 0xE0, false, false, TEXT("erase 14; "));
	Try(TEXT("pad 9"), 0x5C, '9', false, false, TEXT("write 9 at 14; "));
	Try(TEXT("pad shift 9"), 0x5C, '9', true, false, TEXT("mark 9 at 14; "));
	Try(TEXT("held 9"), 0x19, '9', false, false, TEXT(""), true);
	Try(TEXT("backspace"), 0x33, 8, false, false, TEXT("erase 14; "));
	Try(TEXT("z"), 0x06, 'z', false, false, TEXT("undo; "));
	Try(TEXT("azerty z"), 0x0D, 'z', false, false, TEXT("undo; "));
	Try(TEXT("command z"), 0x06, 'z', false, true, TEXT("undo; "));
	Try(TEXT("shift z"), 0x06, 'Z', true, false, TEXT("redo; "));
	Try(TEXT("shift command z"), 0x06, 'z', true, true, TEXT("redo; "));
	Try(TEXT("command q"), 0x0C, 'q', false, true, TEXT(""));
	Try(TEXT("down"), 0x7D, 0, false, false, TEXT("order 16 value 23; "));
	Try(TEXT("space"), 0x31, ' ', false, false, TEXT("talk; "));
	Try(TEXT("p"), 0x23, 'p', false, false, TEXT("order 1 value 0; "));
	Try(TEXT("escape"), 0x35, 27, false, false, TEXT("order 1 value 0; "));
	V.Selected = INDEX_NONE;
	Try(TEXT("3 nowhere"), 0x14, '3', false, false, TEXT(""));
	Try(TEXT("up nowhere"), 0x7E, 0, false, false, TEXT("order 16 value 40; "));

	for (const EFace Face : { EFace::Regular, EFace::SemiBold }) for (const int32 Size : { 29, 64, 88 }) for (int32 D = 1; D <= 9; ++D)
		if (!FMath::IsNearlyEqual(P.Measure(FString::FromInt(D), Size, Face), P.Measure(TEXT("0"), Size, Face), 0.01f)) UE_LOG(LogTemp, Display, TEXT("HudDemo: key WRONG: digit %d is not as wide as 0"), D);

	// The form: Space alone does nothing. Down twice to watts, a new number, Enter keeps it, Enter again starts.
	V.Phase = EPhase::Setup;
	DrawScreen(V);
	DrawScreen(V);
	Try(TEXT("form space"), 0x31, ' ', false, false, TEXT(""));
	DrawScreen(V);
	UE_LOG(LogTemp, Display, TEXT("HudDemo: key %s: space does not start"), Asked.IsEmpty() ? TEXT("ok") : TEXT("WRONG"));
	Try(TEXT("form down"), 0x7D, 0, false, false, TEXT(""));
	Try(TEXT("form down"), 0x7D, 0, false, false, TEXT(""));
	Try(TEXT("form 2"), 0x13, 0xE9, false, false, TEXT(""));
	Try(TEXT("form 1"), 0x12, '&', false, false, TEXT(""));
	Try(TEXT("form 0"), 0x1D, 0xE0, false, false, TEXT(""));
	Try(TEXT("form enter"), 0x24, 13, false, false, TEXT("order 5 value 210; "));
	Asked.Reset();
	DrawScreen(V);
	UE_LOG(LogTemp, Display, TEXT("HudDemo: key %s: that enter does not start"), Asked.IsEmpty() ? TEXT("ok") : TEXT("WRONG"));
	Try(TEXT("form enter again"), 0x24, 13, false, false, TEXT(""));
	DrawScreen(V);
	UE_LOG(LogTemp, Display, TEXT("HudDemo: key %s: enter starts"), Asked.Num() == 1 && Asked[0].Key.StartsWith(TEXT("order 0 ")) ? TEXT("ok") : TEXT("WRONG"));
	Asked.Reset();
	Try(TEXT("form right"), 0x7C, 0, false, false, TEXT(""));
	DrawScreen(V);
	UE_LOG(LogTemp, Display, TEXT("HudDemo: key %s: right adds five watts"), Asked.Num() == 1 && Asked[0].Key.StartsWith(TEXT("order 5 value 155")) ? TEXT("ok") : TEXT("WRONG"));
	// Losing the keyboard while talking lets go.
	V.Phase = EPhase::Riding;
	DrawScreen(V);
	Asked.Reset();
	Talk(true);
	App.OnApplicationActivationStateChanged().Broadcast(false);
	UE_LOG(LogTemp, Display, TEXT("HudDemo: key %s: losing focus stops the talk"), Asked.Num() == 2 && Asked[1].Key == TEXT("hush") ? TEXT("ok") : TEXT("WRONG"));
	Asked.Reset();
	DemoView = nullptr;
}
#endif
