#include "UI/VibeRideHUD.h"
#include "App/VibeRideGameMode.h"
#include "UI/Style.h"

using namespace Ui;

void AVibeRideHUD::Watch(const FView& V)
{
	for (float& F : Fresh) F = FMath::Max(0.f, F - float(FApp::GetDeltaTime()));
	if (!V.Sudoku || V.Sudoku->Version() == SeenVersion) return;
	// Only the last sentence counts. A selected cell is already marked.
	if (SeenVersion != INDEX_NONE)
	{
		for (float& F : Fresh) F = 0;
		for (const int32 i : V.Sudoku->Touched()) if (i != V.Selected) Fresh[i] = 6;
	}
	SeenVersion = V.Sudoku->Version();
}

void AVibeRideHUD::DrawGrid(const FView& V, float X, float Y, float Cell, bool bLive)
{
	const float Size = Cell * 9, Third = Cell * 0.3f;
	const bool bAny = V.Selected >= 0 && V.Selected < 81 && bLive;
	const int32 Row = bAny ? V.Selected / 9 : -1, Column = bAny ? V.Selected % 9 : -1;
	auto CellBox = [&](int32 i) { return Area(X + i % 9 * Cell, Y + i / 9 * Cell, Cell, Cell); };

	P.Rect(Area(X, Y, Size, Size), Ground);

	// Which cell, and which of its nine places, the pointer is on.
	const FBox2D All = Area(X, Y, Size, Size);
	int32 Over = INDEX_NONE, Place = 0;
	if (bLive && Under(All))
	{
		const FVector2D At = (Mouse - All.Min) / Cell;
		const int32 Cx = FMath::Clamp(int32(At.X), 0, 8), Cy = FMath::Clamp(int32(At.Y), 0, 8);
		Over = Cy * 9 + Cx;
		Place = FMath::Clamp(int32((At.Y - Cy) * 3), 0, 2) * 3 + FMath::Clamp(int32((At.X - Cx) * 3), 0, 2) + 1;
	}

	// Where the last sentence went stays lit for some seconds, so that a mishearing is easy to find.
	float RowLit[9] = {}, ColumnLit[9] = {};
	for (int32 i = 0; i < 81; ++i) if (Fresh[i] > 0)
	{
		const float Lit = FMath::SmoothStep(0.f, 2.f, Fresh[i]);
		P.Rect(CellBox(i), Fade(Lift, Lit));
		RowLit[i / 9] = FMath::Max(RowLit[i / 9], Lit);
		ColumnLit[i % 9] = FMath::Max(ColumnLit[i % 9], Lit);
	}
	if (bAny) { RowLit[Row] = ColumnLit[Column] = 1; }
	if (bAny) P.Rect(CellBox(V.Selected), Lift);

	for (int32 i = 0; i <= 9; ++i) if (i % 3)
	{
		P.Rule(FVector2D(X, Y + i * Cell), FVector2D(X + Size, Y + i * Cell), 1, Line);
		P.Rule(FVector2D(X + i * Cell, Y), FVector2D(X + i * Cell, Y + Size), 1, Line);
	}
	for (int32 i = 0; i <= 9; i += 3)
	{
		P.Rule(FVector2D(X, Y + i * Cell), FVector2D(X + Size, Y + i * Cell), 3, BoxLine);
		P.Rule(FVector2D(X + i * Cell, Y), FVector2D(X + i * Cell, Y + Size), 3, BoxLine);
	}
	if (bAny) P.Frame(CellBox(V.Selected), 3, Bright);

	// Names on all four sides: from any cell the nearer one is at most half a grid away.
	for (int32 i = 0; i < 9; ++i)
	{
		const float Middle = (i + 0.5f) * Cell;
		const FString Letter = FString::Chr(TCHAR('A' + i)), Number = FString::FromInt(i + 1);
		for (const float Side : { X - 30, X + Size + 30 }) P.Text(Letter, Side, Y + Middle, 30, FMath::Lerp(Dim, Bright, RowLit[i]), EFace::Regular, 0.5f);
		for (const float Side : { Y - 28, Y + Size + 28 }) P.Text(Number, X + Middle, Side, 30, FMath::Lerp(Dim, Bright, ColumnLit[i]), EFace::Regular, 0.5f);
	}

	for (int32 i = 0; i < 81 && V.Sudoku; ++i)
	{
		const FSudoku::FCell& C = V.Sudoku->At(i);
		const FVector2D At = CellBox(i).GetCenter();
		if (C.Digit) { P.Text(FString::FromInt(C.Digit), At.X, At.Y, 60, C.bGiven ? Bright : Own, C.bGiven ? EFace::SemiBold : EFace::Regular, 0.5f); continue; }
		for (int32 D = 1; D <= 9; ++D)
		{
			if (C.Marks >> D & 1) P.Text(FString::FromInt(D), At.X + ((D - 1) % 3 - 1) * Third, At.Y + ((D - 1) / 3 - 1) * Third, 28, Mid, EFace::Regular, 0.5f);
		}
	}

	if (!bLive) return;
	const bool bMark = bRightPressed && Over != INDEX_NONE;
	const bool bTap = Tapped(All);
	if (!bMark && !bTap) return;
	if (Over == INDEX_NONE) return;
	// The other button writes a candidate where it is clicked.
	const bool bRoom = V.Sudoku && !V.Sudoku->At(Over).Digit;
	if (bRoom && bMark) Ask(FString::Printf(TEXT("mark %d at %d"), Place, Over), [=](AVibeRideGameMode& M) { M.ToggleMark(Over, Place); });
	if (Over != V.Selected) Order(EDo::Select, Over);
}

void AVibeRideHUD::DrawTally(const FView& V, float Right, float Y)
{
	constexpr float Step = 38;
	for (int32 D = 1; D <= 9 && V.Sudoku; ++D)
	{
		const float X = Right - 10 - (9 - D) * Step;
		const bool bAll = V.Sudoku->Count(D) >= 9;
		P.Text(FString::FromInt(D), X, Y, 28, bAll ? Dim : Bright, EFace::Regular, 0.5f);
		if (bAll) P.Rect(Around(X, Y, 28, 3), Mid);
	}
}
