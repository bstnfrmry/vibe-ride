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

void AVibeRideHUD::DrawGrid(const FView& V, float X, float Y, bool bLive)
{
	constexpr float Size = GridSize, Third = CellSize * 0.27f, Round = 12;
	const bool bAny = V.Selected >= 0 && V.Selected < 81 && bLive;
	const int32 Row = bAny ? V.Selected / 9 : -1, Column = bAny ? V.Selected % 9 : -1;
	auto CellBox = [&](int32 i) { return Area(X + CellStart(i % 9), Y + CellStart(i / 9), CellSize, CellSize).ExpandBy(-2); };

	// Which cell, and which of its nine places, the pointer is on.
	const FBox2D All = Area(X, Y, Size, Size);
	int32 Over = INDEX_NONE, Place = 0;
	if (bLive && Under(All))
	{
		// The space between two boxes belongs to the cell before it.
		auto Find = [](float At, int32& Cell) { Cell = 8; while (Cell && CellStart(Cell) > At) --Cell; return FMath::Clamp(int32((At - CellStart(Cell)) / CellSize * 3), 0, 2); };
		int32 Cx, Cy;
		const int32 Tx = Find(Mouse.X - X, Cx), Ty = Find(Mouse.Y - Y, Cy);
		Over = Cy * 9 + Cx;
		Place = Ty * 3 + Tx + 1;
	}

	// Where the last sentence went stays lit for some seconds, so that a mishearing is easy to find.
	float RowLit[9] = {}, ColumnLit[9] = {};
	for (int32 i = 0; i < 81; ++i) if (Fresh[i] > 0)
	{
		const float Lit = FMath::SmoothStep(0.f, 2.f, Fresh[i]);
		RowLit[i / 9] = FMath::Max(RowLit[i / 9], Lit);
		ColumnLit[i % 9] = FMath::Max(ColumnLit[i % 9], Lit);
	}
	if (bAny) { RowLit[Row] = ColumnLit[Column] = 1; }
	for (int32 i = 0; i < 81; ++i)
	{
		const FLinearColor Rest = bAny && (i / 9 == Row || i % 9 == Column) ? TileLit : Tile;
		P.Round(CellBox(i), Round, i == V.Selected && bAny ? Lift : FMath::Lerp(Rest, Lift, FMath::SmoothStep(0.f, 2.f, Fresh[i])));
	}
	if (bAny) P.Ring(CellBox(V.Selected), Round, 2, Accent);

	// Names on all four sides: from any cell the nearer one is at most half a grid away.
	for (int32 i = 0; i < 9; ++i)
	{
		const float Middle = CellStart(i) + CellSize / 2;
		const FString Letter = FString::Chr(TCHAR('A' + i)), Number = FString::FromInt(i + 1);
		for (const float Side : { X - 22, X + Size + 22 }) P.Text(Letter, Side, Y + Middle, 20, FMath::Lerp(Dim, Bright, RowLit[i]), EFace::SemiBold, 0.5f);
		for (const float Side : { Y - 20, Y + Size + 20 }) P.Text(Number, X + Middle, Side, 20, FMath::Lerp(Dim, Bright, ColumnLit[i]), EFace::SemiBold, 0.5f);
	}

	for (int32 i = 0; i < 81 && V.Sudoku; ++i)
	{
		const FSudoku::FCell& C = V.Sudoku->At(i);
		const FVector2D At = CellBox(i).GetCenter();
		if (C.Digit) { P.Text(FString::FromInt(C.Digit), At.X, At.Y, 44, C.bGiven ? Bright : Own, C.bGiven ? EFace::SemiBold : EFace::Regular, 0.5f); continue; }
		for (int32 D = 1; D <= 9; ++D)
		{
			if (C.Marks >> D & 1) P.Text(FString::FromInt(D), At.X + ((D - 1) % 3 - 1) * Third, At.Y + ((D - 1) / 3 - 1) * Third, 21, Mid, EFace::Regular, 0.5f);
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
	constexpr float Step = 30;
	for (int32 D = 1; D <= 9 && V.Sudoku; ++D)
	{
		const float X = Right - 6 - (9 - D) * Step;
		P.Text(FString::FromInt(D), X, Y, 22, V.Sudoku->Count(D) >= 9 ? Line : Bright, EFace::SemiBold, 0.5f);
	}
}
