// The ride, the pause and the end: the game on one plate, with a line for what was said, and the numbers on another.
#include "UI/VibeRideHUD.h"
#include "App/VibeRideGameMode.h"
#include "UI/Style.h"

using namespace Ui;

void AVibeRideHUD::DrawRide(const FView& V)
{
	const FVector2D Corner = RideCorner(P), Inner = GridCorner(P);
	const bool bPaused = V.Phase == EPhase::Paused, bDone = V.Phase == EPhase::Done;
	const TCHAR* Levels[] = { TEXT("Easy"), TEXT("Medium"), TEXT("Hard") };

	Panel(Area(Corner.X, Corner.Y, GameWidth, PlateHeight), TEXT("Sudoku"), V.Sudoku ? Levels[int32(V.Sudoku->Level())] : TEXT(""));
	DrawTally(V, Corner.X + GameWidth - Pad, Corner.Y + Head / 2);
	const float Foot = Corner.Y + PlateHeight - Head;
	TalkBox = Area(Corner.X, Corner.Y + Head, GameWidth, PlateHeight - Head);
	P.Rect(Area(Corner.X + 2, Foot, GameWidth - 4, 2), Line);
	P.Alpha = Ease(TEXT("Dimmed"), bPaused ? 0.28f : 1, 6);
	DrawGrid(V, Inner.X, Inner.Y, CellSize, !bPaused);
	DrawSaid(V, Corner.X + Pad, Foot + Head / 2, GameWidth - Pad * 2);
	P.Alpha = 1;

	const float Sx = SideLeft(P);
	Panel(Area(Sx, Corner.Y, SideWidth, PlateHeight), TEXT("Ride"), bPaused ? TEXT("Paused") : bDone ? TEXT("Done") : V.bSimulator ? TEXT("Simulator") : TEXT(""));
	const float X = Sx + Pad, Y = Corner.Y + Head, Width = SideWidth - Pad * 2;
	if (bPaused) DrawPaused(V, X, Y, Width);
	else if (bDone) DrawDone(V, X, Y, Width);
	else DrawNumbers(V, X, Y, Width);
}

namespace
{
	// One number on the plate: its name, the number, its gauge and a line for remarks.
	constexpr float Slot = 218, NameAt = 32, NumberAt = 92, GaugeAt = 154, RemarkAt = 188;
	constexpr int32 Big = 76, Small = 24;
	// Buttons at the bottom, counted from under the head.
	constexpr float Bottom = PlateHeight - Head - Pad;
}

void AVibeRideHUD::DrawTime(const FView& V, float X, float Y, float Width)
{
	const bool bWaits = V.Phase == EPhase::Riding && !V.bPedalling;
	P.Text(TEXT("Time left"), X, Y + NameAt, Small, Mid);
	P.Clock(V.SecondsLeft, X, Y + NumberAt, Big, V.Phase == EPhase::Riding && V.bPedalling ? Bright : Mid);
	const float Whole = V.Targets.Minutes * 60.f, Gone = Whole > 0 ? FMath::Clamp(1 - float(V.SecondsLeft) / Whole, 0.f, 1.f) : 0;
	Gauge(X, Y + GaugeAt, Width, 0, 1, 0, Gone, -1, Bright);
	P.Text(TEXT("Waiting for you to pedal"), X, Y + RemarkAt, Small, Fade(Mid, Ease(TEXT("Waiting"), bWaits && !V.bTrainerAway ? 1 : 0, 5)));
	P.Text(TEXT("Waiting for the trainer"), X, Y + RemarkAt, Small, Fade(Mid, Ease(TEXT("Away"), V.Phase == EPhase::Riding && V.bTrainerAway ? 1 : 0, 5)));
}

void AVibeRideHUD::DrawNumbers(const FView& V, float X, float Y, float Width)
{
	DrawTime(V, X, Y, Width);

	const float Digits = P.Measure(TEXT("000"), Big);
	auto Value = [&](int32 Place, const TCHAR* Name, bool bHas, float Number, int32 Off, const FString& Target, float Least, float Most, float Low, float High)
	{
		const float Top = Y + Place * Slot;
		P.Rect(Area(X - Pad + 2, Top, Width + Pad * 2 - 4, 2), Line);
		P.Text(Name, X, Top + NameAt, Small, Mid);
		P.Text(Target, X + Width, Top + NameAt, Small, Mid, EFace::Regular, 1);
		const float Out = Ease(FString(Name) + TEXT("Out"), bHas && Off ? 1 : 0, 4);
		const FLinearColor Color = FMath::Lerp(Bright, Astray, Out);
		const float Room = P.Text(bHas ? Num(Number) : TEXT("\u2013"), X, Top + NumberAt, Big, bHas ? Color : Dim);
		// The word keeps still while the digits change.
		float& Way = Eased.FindOrAdd(GetTypeHash(FString(Name) + TEXT("Way"))); // it fades away after the reason is gone
		if (Off) Way = Off;
		if (Way) P.Text(Way < 0 ? TEXT("low") : TEXT("high"), X + FMath::Max(Digits, Room) + 22, FPainter::SameLine(Top + NumberAt, Big, 34), 34, Fade(Astray, Out), EFace::SemiBold);
		Gauge(X, Top + GaugeAt, Width, Least, Most, Low, High, bHas ? Number : -1, Color);
	};

	const FTargets& T = V.Targets;
	const FRideSample& L = V.Live;
	Value(1, TEXT("Watts"), L.bHasPower, L.Watts, V.Off.Watts, FString::Printf(TEXT("target %d"), T.Watts), 0, T.Watts * 2, T.Watts - T.Slack(), T.Watts + T.Slack());
	P.Text(TEXT("Resistance released"), X, Y + Slot + RemarkAt, Small, Fade(Mid, Ease(TEXT("Released"), V.bErgReleased ? 1 : 0, 5)));
	const bool bRpm = T.HasRpm(), bBpm = T.HasBpm();
	Value(2, TEXT("Rpm"), L.bHasCadence, L.Rpm, bRpm ? V.Off.Rpm : 0, !bRpm ? FString() : T.RpmLow > 0 ? FString::Printf(TEXT("%d to %d"), T.RpmLow, T.RpmHigh) : FString::Printf(TEXT("up to %d"), T.RpmHigh),
		FMath::Clamp(bRpm ? T.RpmLow - 20 : 40, 0, 40), FMath::Max(130, T.RpmHigh + 20), T.RpmLow, T.RpmHigh);
	Value(3, TEXT("Bpm"), L.bHasHeartRate, L.Bpm, bBpm ? V.Off.Bpm : 0, bBpm ? FString::Printf(TEXT("up to %d"), T.MaxBpm) : FString(),
		50, bBpm ? T.MaxBpm + 20 : 200, bBpm ? 50 : 0, T.MaxBpm);

	if (Button(TEXT("Pause"), Area(X, Y + Bottom - 60, Width, 60), false, false)) Order(EDo::TogglePause);
}

void AVibeRideHUD::DrawPaused(const FView& V, float X, float Y, float Width)
{
	DrawTime(V, X, Y, Width);
	P.Rect(Area(X - Pad + 2, Y + Slot, Width + Pad * 2 - 4, 2), Line);
	DrawTargets(V, X, Y + Slot + 52, Width, 80, false);
	if (!V.bTrainerReady && !V.bSimulator)
	{
		const float At = Y + 700;
		const FDeviceLine* Found = V.Devices.FindByPredicate([](const FDeviceLine& D) { return D.bPower && !D.bConnected && !D.bConnecting; });
		if (Found && !V.bTrainerAway)
		{
			if (Word(TEXT("Connect ") + (Found->Name.Len() > 18 ? Found->Name.Left(17) + TEXT("\u2026") : Found->Name), X, At, 26, EWord::Quiet, 0, TEXT("Found"))) Order(EDo::Connect, 0, Found->Id);
		}
		else
		{
			P.Text(TEXT("No trainer"), X, At, 26, Mid);
			const FDeviceLine* Asleep = V.Devices.FindByPredicate([](const FDeviceLine& D) { return D.bPower && D.bConnecting; });
			if (Asleep) { if (Word(TEXT("Stop waiting"), X + Width, At, 26, EWord::Quiet, 1)) Order(EDo::Disconnect, 0, Asleep->Id); }
			else if (V.bScanning) P.Text(TEXT("looking"), X + Width, At, 26, Dim, EFace::Regular, 1);
			else if (Word(TEXT("Look again"), X + Width, At, 26, EWord::Quiet, 1)) Order(EDo::Scan);
		}
	}
	if (Button(TEXT("Resume"), Area(X, Y + Bottom - 60 - 16 - 84, Width, 84), true) || EnterIsFree()) Order(EDo::TogglePause);
	if (Button(TEXT("Finish"), Area(X, Y + Bottom - 60, Width, 60), false)) Order(EDo::Finish);
}

void AVibeRideHUD::DrawDone(const FView& V, float X, float Y, float Width)
{
	const FRideStats& S = V.Stats;
	constexpr int32 Size = 40, Name = 26;
	constexpr float Step = 88;
	float At = Y + Step / 2;
	auto Row = [&](const TCHAR* What, const FString& Value)
	{
		P.Text(What, X, FPainter::SameLine(At, Size, Name), Name, Mid);
		if (!Value.IsEmpty()) P.Text(Value, X + Width, At, Size, Bright, EFace::Regular, 1);
		P.Rect(Area(X - Pad + 2, At + Step / 2, Width + Pad * 2 - 4, 2), Line);
		At += Step;
	};
	const FString None = TEXT("\u2013");
	P.Clock(S.Seconds, X + Width, At, Size, Bright, EFace::Regular, 1);
	Row(TEXT("Time"), FString());
	Row(TEXT("Average watts"), S.AvgWatts > 0 ? Num(S.AvgWatts) : None);
	Row(TEXT("Average rpm"), S.AvgRpm > 0 ? Num(S.AvgRpm) : None);
	Row(TEXT("Average bpm"), S.AvgBpm > 0 ? Num(S.AvgBpm) : None);
	Row(TEXT("Kilojoules"), Num(S.Kilojoules));

	if (Button(TEXT("New ride"), Area(X, Y + Bottom - 60 - 16 - 84, Width, 84), true, false)) Order(EDo::BackToSetup);
	if (!PLATFORM_IOS && Button(TEXT("Quit"), Area(X, Y + Bottom - 60, Width, 60), false, false)) Order(EDo::Quit);
}

void AVibeRideHUD::DrawSaid(const FView& V, float X, float Y, float Width)
{
	using EVoice = FView::EVoice;
	constexpr int32 Size = 28;
	const float Alpha = P.Alpha;
	if (V.bMakingPuzzle) { P.Text(TEXT("Making a puzzle"), X, Y, Size, Mid); return; }
	if (V.Voice == EVoice::Listening)
	{
		P.Disc(FVector2D(X + 11, Y), 7 + 4 * Ease(TEXT("Level"), FMath::Clamp(V.VoiceLevel, 0.f, 1.f), 6), Bright);
		P.Text(V.TalkingOf == INDEX_NONE ? FString(TEXT("Listening")) : TEXT("Listening for ") + FSudoku::CellName(V.TalkingOf), X + 36, Y, Size, Mid);
		return;
	}
	if (V.Voice == EVoice::Working) { P.Disc(FVector2D(X + 11, Y), 7, Dim); P.TextFit(V.Heard.IsEmpty() || V.SecondsSinceSaid > 10 ? TEXT("One moment") : *V.Heard, X + 36, Y, Width - 36, Size, Dim); return; }

	if (V.bWon)
	{
		const float After = P.Text(TEXT("Solved"), X, Y, 34, Bright, EFace::SemiBold);
		if (V.Phase != EPhase::Paused && Word(TEXT("New puzzle"), X + After + 40, Y, Size, EWord::Quiet, 0, FString(), false)) Order(EDo::NewPuzzle);
		return;
	}
	const float Said = V.Did.IsEmpty() && (V.Heard.IsEmpty() || !V.VoiceProblem.IsEmpty()) ? 0 : 1 - FMath::SmoothStep(8.f, 10.f, float(V.SecondsSinceSaid));
	if (Said > 0)
	{
		// What was done matters more than what was heard, so the sentence gives way.
		P.Alpha = Alpha * Said;
		const float Done = FMath::Min(P.Measure(V.Did, Size), Width * 0.6f), Space = Done > 0 ? 36 : 0;
		const float Heard = P.TextFit(V.Heard, X, Y, Width - Done - Space, Size, Dim);
		P.TextFit(V.Did, X + (Heard > 0 ? Heard + Space : 0), Y, Width * 0.6f + 1, Size, Bright);
		P.Alpha = Alpha;
		return;
	}
	if (!V.VoiceProblem.IsEmpty()) P.TextFit(V.VoiceProblem, X, Y, Width, Size, Mid);
	else if (V.Voice == EVoice::Loading) P.Text(TEXT("Voice is getting ready"), X, Y, Size, Dim);
	else if (V.Voice == EVoice::Ready && V.Phase != EPhase::Paused) P.Text(V.bButtonsReady ? TEXT("Hold A and say the digits") : PLATFORM_IOS ? TEXT("Hold a cell and say the digits") : TEXT("Hold Space and say the digits"), X, Y, Size, Dim);
}
