#include "UI/VibeRideHUD.h"
#include "UI/Style.h"

using namespace Ui;

void AVibeRideHUD::DrawSetup(const FView& V)
{
	constexpr float Left = 560, Right = 700, Height = 804, Upper = 140;
	const float X = (P.W - Left - PlateGap - Right) / 2, Y = (P.H - 1080) / 2 + 90, Rx = X + Left + PlateGap;
	Panel(Area(X, Y, Left, Height), TEXT("Ride"), V.bTrainerReady || V.bSimulator ? TEXT("") : TEXT("No trainer yet"));
	DrawTargets(V, X + Pad, Y + Head + 68, Left - Pad * 2, 114, true);

	Panel(Area(Rx, Y, Right, Upper), TEXT("Sudoku"));
	DrawPuzzleChoice(V, Rx + Pad, Y, Right - Pad * 2);
	Panel(Area(Rx, Y + Upper + PlateGap, Right, Height - Upper - PlateGap), TEXT("Devices"));
	DrawDevices(V, Rx + Pad, Y + Upper + PlateGap + Head + 46, Right - Pad * 2);

	if (Button(TEXT("Start"), Area(X + Pad, Y + Height - Pad - 88, Left - Pad * 2, 88), true) || EnterIsFree()) Order(EDo::Start);
	if (!PLATFORM_IOS && Word(TEXT("Quit"), Rx + Right, Y + Height + 50, 26, EWord::Quiet, 1)) Order(EDo::Quit);
	P.Text(V.bButtonsReady ? TEXT("Hold a d-pad, letter or power-up button to talk. A shifter undoes.") : PLATFORM_IOS ? TEXT("While riding, hold a finger on the Sudoku to talk.") : TEXT("While riding, hold Space to talk. Shift and a digit writes a candidate."), X, Y + Height + 50, 26, Dim);
}

void AVibeRideHUD::DrawPuzzleChoice(const FView& V, float X, float Y, float Width)
{
	float At = X;
	const float Middle = Y + Head + 42;
	const TCHAR* Names[] = { TEXT("Easy"), TEXT("Medium"), TEXT("Hard") };
	for (int32 i = 0; i < 3; ++i)
	{
		if (Word(Names[i], At, Middle, 32, int32(V.NextLevel) == i ? EWord::Chosen : EWord::Quiet)) Order(EDo::SetLevel, i);
		At += P.Measure(Names[i], 32) + 44;
	}
	if (V.bMakingPuzzle) P.Text(TEXT("Making a puzzle"), X + Width, Middle, 28, Dim, EFace::Regular, 1);
	else if (Word(TEXT("New puzzle"), X + Width, Middle, 28, EWord::Quiet, 1)) Order(EDo::NewPuzzle);
}

float AVibeRideHUD::DrawDevices(const FView& V, float X, float Y, float Width)
{
	constexpr float Values = 190, Step = 60;
	const TCHAR* Roles[] = { TEXT("Trainer"), TEXT("Heart rate"), TEXT("Handlebar") };
	auto Has = [](const FDeviceLine& D, int32 Role) { return Role == 0 ? D.bPower : Role == 1 ? D.bHeartRate : D.bControls; };
	TArray<const FDeviceLine*> Lists[3];
	int32 Rows = 0;
	for (int32 r = 0; r < 3; ++r)
	{
		for (const FDeviceLine& D : V.Devices) if (Has(D, r)) Lists[r].Add(&D);
		// Once one is chosen the others are only noise.
		if (Lists[r].ContainsByPredicate([](const FDeviceLine* D) { return D->bConnected || D->bConnecting; })) Lists[r].RemoveAll([](const FDeviceLine* D) { return !D->bConnected && !D->bConnecting; });
		Rows += FMath::Clamp(Lists[r].Num(), 1, 3);
	}
	const int32 Most = Rows > 7 ? 1 : 2; // so that all of it stays on the plate
	for (int32 r = 0; r < 3; ++r)
	{
		P.Text(Roles[r], X, Y, 32, Mid);
		if (V.bSimulator && r < 2)
		{
			P.Text(TEXT("simulated"), X + Values, FPainter::SameLine(Y, 32, 28), 28, Dim);
			Y += Step;
			continue;
		}
		const TArray<const FDeviceLine*>& Found = Lists[r];
		if (Found.IsEmpty())
		{
			P.Text(V.bScanning ? TEXT("looking") : TEXT("none found"), X + Values, FPainter::SameLine(Y, 32, 28), 28, Dim);
			Y += Step;
			continue;
		}
		const int32 Pages = FMath::DivideAndRoundUp(Found.Num(), Most), First = DevicePage[r] % Pages * Most;
		for (int32 i = First; i < FMath::Min(Found.Num(), First + Most); ++i)
		{
			const FDeviceLine& D = *Found[i];
			const FString Name = FString::Printf(TEXT("%d%s"), r, *D.Id);
			const FBox2D Box = Area(X + Values - 16, Y - 29, Width - Values + 32, 58);
			const bool bFocus = Focus(Name), bLit = bFocus || Under(Box), bOn = D.bConnected;
			const FString Says = bOn ? (bLit ? TEXT("disconnect") : TEXT("connected")) : D.bConnecting ? TEXT("connecting") : TEXT("connect");
			const float Room = P.Text(Says, X + Width, FPainter::SameLine(Y, 32, 26), 26, bLit ? Bright : Dim, EFace::Regular, 1);
			const float Long = P.TextFit(D.Name.IsEmpty() ? TEXT("No name") : D.Name, X + Values, FPainter::SameLine(Y, 32, 28), Width - Values - FMath::Max(Room, 130.f) - 24, 28, bOn || bLit ? Bright : Mid);
			if (bFocus) P.Rect(Area(X + Values, Y + 19, Long, 2), Bright);
			if (Tapped(Box) || (bFocus && bEnter)) Order(bOn || D.bConnecting ? EDo::Disconnect : EDo::Connect, 0, D.Id);
			Y += Step;
		}
		if (Pages > 1)
		{
			Y += (Most - FMath::Min(Most, Found.Num() - First)) * Step; // a short page must not pull the next word under the pointer
			if (Word(FString::Printf(TEXT("%d more"), Found.Num() - FMath::Min(Most, Found.Num() - First)), X + Values, Y, 26, EWord::Quiet, 0, FString::Printf(TEXT("more%d"), r))) ++DevicePage[r];
			Y += Step;
		}
	}
	Y += 12;
	if (V.bSimulator) { if (Word(TEXT("Use Bluetooth"), X + Values, Y, 26)) Order(EDo::UseBluetooth); }
	else
	{
		float At = X + Values;
		if (!V.bScanning) { if (Word(TEXT("Look again"), At, Y, 26)) Order(EDo::Scan); At += P.Measure(TEXT("Look again"), 26) + 44; }
		if (Word(TEXT("Use the simulator"), At, Y, 26)) Order(EDo::UseSimulator);
	}
	if (!V.BluetoothStatus.IsEmpty() && !V.bSimulator) P.TextFit(V.BluetoothStatus, X, Y + 60, Width, 26, Dim);
	return Y;
}
