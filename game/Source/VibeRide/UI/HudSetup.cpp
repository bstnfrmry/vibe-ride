#include "UI/VibeRideHUD.h"
#include "UI/Style.h"

using namespace Ui;

void AVibeRideHUD::DrawSetup(const FView& V)
{
	constexpr float Left = 540, Right = 700, Gap = 20, Title = 72, Height = 700, Upper = 148, Whole = Title + Height + 56;
	const float X = (P.W - Left - Gap - Right) / 2, Y = (P.H - Whole) / 2, Rx = X + Left + Gap, Top = Y + Title;
	const float Long = P.Text(TEXT("Ride"), X + 4, Y + 24, 44, Bright, EFace::SemiBold);
	if (!V.bTrainerReady && !V.bSimulator) P.Text(TEXT("No trainer yet"), X + Long + 24, FPainter::SameLine(Y + 24, 44, 22), 22, Dim);

	Card(Area(X, Top, Left, Height));
	DrawTargets(V, X + Pad, Top + 72, Left - Pad * 2, 108, true);

	Card(Area(Rx, Top, Right, Upper), TEXT("Sudoku"));
	DrawPuzzleChoice(V, Rx + Pad, Top + 98, Right - Pad * 2);
	const FBox2D Devices = Area(Rx, Top + Upper + Gap, Right, Height - Upper - Gap);
	Card(Devices, TEXT("Devices"));
	DrawDevices(V, Devices.ExpandBy(FVector2D(-Pad, 0)));

	if (Button(TEXT("Start"), Area(X + Pad, Top + Height - Pad - 72, Left - Pad * 2, 72), true) || EnterIsFree()) Order(EDo::Start);
	if (!PLATFORM_IOS && Word(TEXT("Quit"), Rx + Right, Y + 24, 1)) Order(EDo::Quit);
	P.Text(V.bButtonsReady ? TEXT("Hold a d-pad, letter or power-up button to talk. A shifter undoes.") : PLATFORM_IOS ? TEXT("While riding, hold a finger on the Sudoku to talk.") : TEXT("While riding, hold Space to talk. Shift and a digit writes a candidate."), P.W / 2, Top + Height + 40, 20, Dim, EFace::Regular, 0.5f);
}

void AVibeRideHUD::DrawPuzzleChoice(const FView& V, float X, float Y, float Width)
{
	constexpr float Each = 112, High = 48;
	const TCHAR* Names[] = { TEXT("Easy"), TEXT("Medium"), TEXT("Hard") };
	P.Round(Area(X, Y - High / 2, Each * 3, High), High / 2, Ground);
	for (int32 i = 0; i < 3; ++i)
	{
		const FBox2D Box = Area(X + i * Each, Y - 28, Each, 56), Shape = Area(X + i * Each, Y - High / 2, Each, High).ExpandBy(-4);
		const bool bFocus = Focus(Names[i]), bChosen = int32(V.NextLevel) == i;
		if (bChosen) P.Round(Shape, High / 2, Lift);
		if (bFocus) P.Ring(Shape, High / 2, 2, Bright);
		P.Text(Names[i], Box.GetCenter().X, Y, 21, bChosen || bFocus || Under(Box) ? Bright : Dim, bChosen ? EFace::SemiBold : EFace::Regular, 0.5f);
		if (Tapped(Box) || (bFocus && bEnter)) Order(EDo::SetLevel, i);
	}
	if (V.bMakingPuzzle) P.Text(TEXT("Making a puzzle"), X + Width, Y, 21, Dim, EFace::Regular, 1);
	else if (Word(TEXT("New puzzle"), X + Width, Y, 1)) Order(EDo::NewPuzzle);
}

void AVibeRideHUD::DrawDevices(const FView& V, const FBox2D& Box)
{
	constexpr float Values = 150, Step = 56;
	constexpr int32 Size = 22, Small = 20;
	const float X = Box.Min.X, Width = Box.Max.X - Box.Min.X, Foot = Box.Max.Y - 44;
	float Y = Box.Min.Y + 94;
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
	const int32 Most = Rows > 7 ? 1 : 2; // so that all of it stays on the card
	for (int32 r = 0; r < 3; ++r)
	{
		P.Text(Roles[r], X, Y, Size, Mid);
		if (V.bSimulator && r < 2)
		{
			P.Text(TEXT("simulated"), X + Values, Y, Size, Dim);
			Y += Step;
			continue;
		}
		const TArray<const FDeviceLine*>& Found = Lists[r];
		if (Found.IsEmpty())
		{
			P.Text(V.bScanning ? TEXT("looking") : TEXT("none found"), X + Values, Y, Size, Dim);
			Y += Step;
			continue;
		}
		const int32 Pages = FMath::DivideAndRoundUp(Found.Num(), Most), First = DevicePage[r] % Pages * Most;
		for (int32 i = First; i < FMath::Min(Found.Num(), First + Most); ++i)
		{
			const FDeviceLine& D = *Found[i];
			const FString Name = FString::Printf(TEXT("%d%s"), r, *D.Id);
			const FBox2D Hit = Area(X + Values - 16, Y - 28, Width - Values + 32, 56);
			const bool bFocus = Focus(Name), bLit = bFocus || Under(Hit), bOn = D.bConnected;
			const FString Says = bOn ? (bLit ? TEXT("disconnect") : TEXT("connected")) : D.bConnecting ? TEXT("connecting") : TEXT("connect");
			const float Room = P.Text(Says, X + Width, Y, Small, bLit ? Bright : Dim, EFace::Regular, 1);
			if (bOn) P.Disc(FVector2D(X + Width - Room - 14, Y), 4, Accent);
			P.TextFit(D.Name.IsEmpty() ? TEXT("No name") : D.Name, X + Values, Y, Width - Values - FMath::Max(Room, 110.f) - 40, Size, bOn || bLit ? Bright : Mid);
			if (bFocus) P.Ring(Hit.ExpandBy(FVector2D(0, -5)), 23, 2, Bright);
			if (Tapped(Hit) || (bFocus && bEnter)) Order(bOn || D.bConnecting ? EDo::Disconnect : EDo::Connect, 0, D.Id);
			Y += Step;
		}
		if (Pages > 1)
		{
			Y += (Most - FMath::Min(Most, Found.Num() - First)) * Step; // a short page must not pull the next word under the pointer
			if (Word(FString::Printf(TEXT("%d more"), Found.Num() - FMath::Min(Most, Found.Num() - First)), X + Values, Y, 0, FString::Printf(TEXT("more%d"), r))) ++DevicePage[r];
			Y += Step;
		}
	}
	if (V.bSimulator) { if (Word(TEXT("Use Bluetooth"), X, Foot)) Order(EDo::UseBluetooth); return; }
	float At = X;
	if (!V.bScanning) { if (Word(TEXT("Look again"), At, Foot)) Order(EDo::Scan); At += WordStep(TEXT("Look again")); }
	if (Word(TEXT("Use the simulator"), At, Foot)) Order(EDo::UseSimulator);
	if (!V.BluetoothStatus.IsEmpty()) P.TextFit(V.BluetoothStatus, X + Width, Box.Min.Y + 38, Width - 120, Small, Dim, EFace::Regular, 1);
}
