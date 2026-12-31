#pragma once
#include "UI/Painter.h"

/** Rounded cards on near black, warm greys, and one quiet red. Its bright tone only ever means "out of target". */
namespace Ui
{
	inline const FLinearColor Ground = Hex(0x0B090A);
	inline const FLinearColor Plate = Hex(0x1C1517), PlateLow = Hex(0x131011); // a card, from its top to its bottom
	inline const FLinearColor Edge = Hex(0x5C2A34), EdgeLow = Hex(0x262022); // its border catches the light above
	inline const FLinearColor Tile = Hex(0x181415), TileLit = Hex(0x221B1D); // a cell of the Sudoku, and one in line with the selected one
	inline const FLinearColor Strip = Hex(0x2A2325); // a lesser button
	inline const FLinearColor Bright = Hex(0xF0ECED);
	inline const FLinearColor Mid = Hex(0xB5AEB0);
	inline const FLinearColor Own = Hex(0xCAC3C5); // the player's digits
	inline const FLinearColor Dim = Hex(0x8A8285);
	inline const FLinearColor Line = Hex(0x352F31);
	inline const FLinearColor Lift = Hex(0x3A2329);
	inline const FLinearColor Accent = Hex(0xC43A4D);
	inline const FLinearColor Deep = Hex(0x7C1728), DeepTop = Hex(0x9E2438); // the main button
	inline const FLinearColor Astray = Hex(0xFF7480);

	inline FBox2D Area(float X, float Y, float W, float H) { return FBox2D(FVector2D(X, Y), FVector2D(X + W, Y + H)); }
	inline FBox2D Around(float X, float Y, float W, float H) { return Area(X - W / 2, Y - H / 2, W, H); }
	// The ride: the game, and beside it a card for each number. Both are as high as each other, and the pair is centred.
	constexpr float CellSize = 88, BoxGap = 10, GridSize = CellSize * 9 + BoxGap * 2, Gutter = 44, GameWidth = GridSize + Gutter * 2, SideWidth = 372, SideGap = 40;
	constexpr float Head = 40, GridTop = Head + 38, SaidHeight = 56, RideHeight = GridTop + GridSize + 42 + SaidHeight, Pad = 24, CardGap = 14, Corners = 28;
	inline FVector2D RideCorner(const FPainter& P) { return FVector2D((P.W - GameWidth - SideGap - SideWidth) / 2, (P.H - RideHeight) / 2); }
	inline FVector2D GridCorner(const FPainter& P) { return RideCorner(P) + FVector2D(Gutter, GridTop); }
	/** Where a row or column of the grid begins. */
	inline float CellStart(int32 i) { return i * CellSize + i / 3 * BoxGap; }
	inline FString Num(float Value) { return FString::FromInt(FMath::RoundToInt(Value)); }
}
