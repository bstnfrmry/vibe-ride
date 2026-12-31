// The ride, the pause and the end: the game with a line for what was said, and beside it a card for each number.
#include "UI/VibeRideHUD.h"
#include "App/VibeRideGameMode.h"
#include "UI/Style.h"

using namespace Ui;

void AVibeRideHUD::DrawRide(const FView& V)
{
	const FVector2D Corner = RideCorner(P), Inner = GridCorner(P);
	const bool bPaused = V.Phase == EPhase::Paused, bDone = V.Phase == EPhase::Done;
	const TCHAR* Levels[] = { TEXT("Easy"), TEXT("Medium"), TEXT("Hard") };

	const float Left = Corner.X + Gutter, Middle = Corner.Y + Head / 2, Foot = Corner.Y + RideHeight - SaidHeight;
	const float Long = P.Text(TEXT("Sudoku"), Left, Middle, 26, Bright, EFace::SemiBold);
	if (V.Sudoku) P.Text(Levels[int32(V.Sudoku->Level())], Left + Long + 14, FPainter::SameLine(Middle, 26, 20), 20, Dim);
	DrawTally(V, Left + GridSize, Middle);
	TalkBox = Area(Corner.X, Corner.Y + Head, GameWidth, RideHeight - Head);
	P.Alpha = Ease(TEXT("Dimmed"), bPaused ? 0.28f : 1, 6);
	DrawGrid(V, Inner.X, Inner.Y, !bPaused);
	Card(Area(Left, Foot, GridSize, SaidHeight), FString(), SaidHeight / 2);
	DrawSaid(V, Left + Pad, Foot + SaidHeight / 2, GridSize - Pad * 2);
	P.Alpha = 1;

	const float X = Corner.X + GameWidth + SideGap;
	if (bPaused) DrawPaused(V, X, Corner.Y, SideWidth);
	else if (bDone) DrawDone(V, X, Corner.Y, SideWidth);
	else DrawNumbers(V, X, Corner.Y, SideWidth);
}

namespace
{
	// Buttons at the bottom, level with the line for what was said. The numbers share the rest.
	constexpr float Flat = SaidHeight, Tall = 68, LowAt = RideHeight - Flat, TallAt = LowAt - CardGap - Tall;
	// One number on its card: its name, or what it waits for, the number and its gauge.
	constexpr float Slot = (LowAt - CardGap * 4) / 4, NameAt = 44, NumberAt = 110, GaugeAt = 172;
	constexpr int32 Big = 62, Small = 21;
}

void AVibeRideHUD::DrawTime(const FView& V, float X, float Y, float Width)
{
	Card(Area(X, Y, Width, Slot));
	X += Pad;
	Width -= Pad * 2;
	const bool bWaits = V.Phase == EPhase::Riding && !V.bPedalling;
	P.Text(V.Phase == EPhase::Paused ? TEXT("Paused") : V.bSimulator && !bWaits ? TEXT("Simulator") : TEXT(""), X + Width, Y + NameAt, Small, Dim, EFace::Regular, 1);
	P.Clock(V.SecondsLeft, X, Y + NumberAt, Big, V.Phase == EPhase::Riding && V.bPedalling ? Bright : Mid, EFace::SemiBold);
	const float Whole = V.Targets.Minutes * 60.f, Gone = Whole > 0 ? FMath::Clamp(1 - float(V.SecondsLeft) / Whole, 0.f, 1.f) : 0;
	Gauge(X, Y + GaugeAt, Width, 0, 1, 0, Gone, -1, Bright);
	const float Pedal = Ease(TEXT("Waiting"), bWaits && !V.bTrainerAway ? 1 : 0, 5), Away = Ease(TEXT("Away"), V.Phase == EPhase::Riding && V.bTrainerAway ? 1 : 0, 5);
	P.Text(TEXT("Time left"), X, Y + NameAt, Small, Fade(Mid, FMath::Max(0.f, 1 - 2 * FMath::Max(Pedal, Away))));
	P.Text(TEXT("Waiting for you to pedal"), X, Y + NameAt, Small, Fade(Mid, FMath::Max(0.f, 2 * Pedal - 1)));
	P.Text(TEXT("Waiting for the trainer"), X, Y + NameAt, Small, Fade(Mid, FMath::Max(0.f, 2 * Away - 1)));
}

void AVibeRideHUD::DrawNumbers(const FView& V, float X, float Y, float Width)
{
	DrawTime(V, X, Y, Width);
	const float Wide = Width;
	X += Pad;
	Width -= Pad * 2;

	const float Digits = P.Measure(TEXT("000"), Big, EFace::SemiBold);
	auto Value = [&](int32 Place, const TCHAR* Name, bool bHas, float Number, int32 Off, const FString& Target, float Told, float Least, float Most, float Low, float High)
	{
		const float Top = Y + Place * (Slot + CardGap);
		Card(Area(X - Pad, Top, Wide, Slot));
		P.Text(Name, X, Top + NameAt, Small, Mid);
		P.Text(Target, X + Width, Top + NameAt, Small, Fade(Dim, Told), EFace::Regular, 1);
		const float Out = Ease(FString(Name) + TEXT("Out"), bHas && Off ? 1 : 0, 4);
		const FLinearColor Color = FMath::Lerp(Bright, Astray, Out);
		const float Room = P.Text(bHas ? Num(Number) : TEXT("\u2013"), X, Top + NumberAt, Big, bHas ? Color : Dim, EFace::SemiBold);
		// The word keeps still while the digits change.
		float& Way = Eased.FindOrAdd(GetTypeHash(FString(Name) + TEXT("Way"))); // it fades away after the reason is gone
		if (Off) Way = Off;
		if (Way) P.Text(Way < 0 ? TEXT("low") : TEXT("high"), X + FMath::Max(Digits, Room) + 14, FPainter::SameLine(Top + NumberAt, Big, 24), 24, Fade(Astray, Out), EFace::SemiBold);
		Gauge(X, Top + GaugeAt, Width, Least, Most, Low, High, bHas ? Number : -1, Color);
	};

	const FTargets& T = V.Targets;
	const FRideSample& L = V.Live;
	const float Released = Ease(TEXT("Released"), V.bErgReleased ? 1 : 0, 5);
	Value(1, TEXT("Watts"), L.bHasPower, L.Watts, V.Off.Watts, FString::Printf(TEXT("target %d"), T.Watts), FMath::Max(0.f, 1 - 2 * Released), 0, T.Watts * 2, T.Watts - T.Slack(), T.Watts + T.Slack());
	P.Text(TEXT("resistance released"), X + Width, Y + Slot + CardGap + NameAt, Small, Fade(Mid, FMath::Max(0.f, 2 * Released - 1)), EFace::Regular, 1);
	const bool bRpm = T.HasRpm(), bBpm = T.HasBpm();
	Value(2, TEXT("Rpm"), L.bHasCadence, L.Rpm, bRpm ? V.Off.Rpm : 0, !bRpm ? FString() : T.RpmLow > 0 ? FString::Printf(TEXT("%d to %d"), T.RpmLow, T.RpmHigh) : FString::Printf(TEXT("up to %d"), T.RpmHigh), 1,
		FMath::Clamp(bRpm ? T.RpmLow - 20 : 40, 0, 40), FMath::Max(130, T.RpmHigh + 20), T.RpmLow, T.RpmHigh);
	Value(3, TEXT("Bpm"), L.bHasHeartRate, L.Bpm, bBpm ? V.Off.Bpm : 0, bBpm ? FString::Printf(TEXT("up to %d"), T.MaxBpm) : FString(), 1,
		50, bBpm ? T.MaxBpm + 20 : 200, bBpm ? 50 : 0, T.MaxBpm);

	if (Button(TEXT("Pause"), Area(X - Pad, Y + LowAt, Wide, Flat), false, false)) Order(EDo::TogglePause);
}

void AVibeRideHUD::DrawPaused(const FView& V, float X, float Y, float Width)
{
	DrawTime(V, X, Y, Width);
	const float Top = Slot + CardGap;
	Card(Area(X, Y + Top, Width, TallAt - CardGap - Top));
	DrawTargets(V, X + Pad, Y + Top + 62, Width - Pad * 2, V.bTrainerReady || V.bSimulator ? 114 : 92, false); // leaves room for the line about the trainer
	if (!V.bTrainerReady && !V.bSimulator)
	{
		const float At = Y + TallAt - CardGap - 46, Left = X + Pad, Right = X + Width - Pad;
		const FDeviceLine* Found = V.Devices.FindByPredicate([](const FDeviceLine& D) { return D.bPower && !D.bConnected && !D.bConnecting; });
		if (Found && !V.bTrainerAway)
		{
			if (Word(TEXT("Connect ") + (Found->Name.Len() > 16 ? Found->Name.Left(15) + TEXT("\u2026") : Found->Name), Left, At, 0, TEXT("Found"))) Order(EDo::Connect, 0, Found->Id);
		}
		else
		{
			P.Text(TEXT("No trainer"), Left, At, Small, Mid);
			const FDeviceLine* Asleep = V.Devices.FindByPredicate([](const FDeviceLine& D) { return D.bPower && D.bConnecting; });
			if (Asleep) { if (Word(TEXT("Stop waiting"), Right, At, 1)) Order(EDo::Disconnect, 0, Asleep->Id); }
			else if (V.bScanning) P.Text(TEXT("looking"), Right, At, Small, Dim, EFace::Regular, 1);
			else if (Word(TEXT("Look again"), Right, At, 1)) Order(EDo::Scan);
		}
	}
	if (Button(TEXT("Resume"), Area(X, Y + TallAt, Width, Tall), true) || EnterIsFree()) Order(EDo::TogglePause);
	if (Button(TEXT("Finish"), Area(X, Y + LowAt, Width, Flat), false)) Order(EDo::Finish);
}

void AVibeRideHUD::DrawDone(const FView& V, float X, float Y, float Width)
{
	const FRideStats& S = V.Stats;
	constexpr int32 Size = 30;
	constexpr float Step = 76;
	Card(Area(X, Y, Width, Slot));
	P.Text(TEXT("Done"), X + Pad, Y + NameAt, Small, Mid);
	P.Clock(S.Seconds, X + Pad, Y + NumberAt, Big, Bright, EFace::SemiBold);
	Gauge(X + Pad, Y + GaugeAt, Width - Pad * 2, 0, 1, 0, 1, -1, Bright);
	const float Top = Y + Slot + CardGap;
	Card(Area(X, Top, Width, Step * 4 + 16));
	float At = Top + 8 + Step / 2;
	bool bFirst = true;
	auto Row = [&](const TCHAR* What, const FString& Value)
	{
		if (!bFirst) P.Rule(FVector2D(X + Pad, At - Step / 2), FVector2D(X + Width - Pad, At - Step / 2), 1, Line);
		bFirst = false;
		P.Text(What, X + Pad, FPainter::SameLine(At, Size, Small), Small, Mid);
		P.Text(Value, X + Width - Pad, At, Size, Bright, EFace::SemiBold, 1);
		At += Step;
	};
	const FString None = TEXT("\u2013");
	Row(TEXT("Average watts"), S.AvgWatts > 0 ? Num(S.AvgWatts) : None);
	Row(TEXT("Average rpm"), S.AvgRpm > 0 ? Num(S.AvgRpm) : None);
	Row(TEXT("Average bpm"), S.AvgBpm > 0 ? Num(S.AvgBpm) : None);
	Row(TEXT("Kilojoules"), Num(S.Kilojoules));

	if (Button(TEXT("New ride"), Area(X, Y + TallAt, Width, Tall), true, false)) Order(EDo::BackToSetup);
	if (!PLATFORM_IOS && Button(TEXT("Quit"), Area(X, Y + LowAt, Width, Flat), false, false)) Order(EDo::Quit);
}

void AVibeRideHUD::DrawSaid(const FView& V, float X, float Y, float Width)
{
	using EVoice = FView::EVoice;
	constexpr int32 Size = 22;
	const float Alpha = P.Alpha;
	if (V.bMakingPuzzle) { P.Text(TEXT("Making a puzzle"), X, Y, Size, Mid); return; }
	if (V.Voice == EVoice::Listening)
	{
		P.Disc(FVector2D(X + 9, Y), 6 + 4 * Ease(TEXT("Level"), FMath::Clamp(V.VoiceLevel, 0.f, 1.f), 6), Accent);
		P.Text(V.TalkingOf == INDEX_NONE ? FString(TEXT("Listening")) : TEXT("Listening for ") + FSudoku::CellName(V.TalkingOf), X + 30, Y, Size, Mid);
		return;
	}
	if (V.Voice == EVoice::Working) { P.Disc(FVector2D(X + 9, Y), 6, Dim); P.TextFit(V.Heard.IsEmpty() || V.SecondsSinceSaid > 10 ? TEXT("One moment") : *V.Heard, X + 30, Y, Width - 30, Size, Dim); return; }

	if (V.bWon)
	{
		const float After = P.Text(TEXT("Solved"), X, Y, 24, Bright, EFace::SemiBold);
		if (V.Phase != EPhase::Paused && Word(TEXT("New puzzle"), X + After + 20, Y, 0, FString(), false)) Order(EDo::NewPuzzle);
		return;
	}
	const float Said = V.Did.IsEmpty() && (V.Heard.IsEmpty() || !V.VoiceProblem.IsEmpty()) ? 0 : 1 - FMath::SmoothStep(8.f, 10.f, float(V.SecondsSinceSaid));
	if (Said > 0)
	{
		// What was done matters more than what was heard, so the sentence gives way.
		P.Alpha = Alpha * Said;
		const float Done = FMath::Min(P.Measure(V.Did, Size), Width * 0.6f), Space = Done > 0 ? 28 : 0;
		const float Heard = P.TextFit(V.Heard, X, Y, Width - Done - Space, Size, Dim);
		P.TextFit(V.Did, X + (Heard > 0 ? Heard + Space : 0), Y, Width * 0.6f + 1, Size, Bright);
		P.Alpha = Alpha;
		return;
	}
	if (!V.VoiceProblem.IsEmpty()) P.TextFit(V.VoiceProblem, X, Y, Width, Size, Mid);
	else if (V.Voice == EVoice::Loading) P.Text(TEXT("Voice is getting ready"), X, Y, Size, Dim);
	else if (V.Voice == EVoice::Ready && V.Phase != EPhase::Paused) P.Text(V.bButtonsReady ? TEXT("Hold A and say the digits") : PLATFORM_IOS ? TEXT("Hold a cell and say the digits") : TEXT("Hold Space and say the digits"), X, Y, Size, Dim);
}
