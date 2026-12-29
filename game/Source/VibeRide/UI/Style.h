#pragma once
#include "UI/Painter.h"

/** Two plates on one background, a few greys, and one tone that only ever means "out of target". */
namespace Ui
{
	inline const FLinearColor Ground = Hex(0x141414);
	inline const FLinearColor Plate = Hex(0x1C1C1C);
	inline const FLinearColor Strip = Hex(0x262626); // the head of a plate
	inline const FLinearColor Bright = Hex(0xEDEDED);
	inline const FLinearColor Mid = Hex(0xB2B2B2);
	inline const FLinearColor Own = Hex(0xC6C6C6); // the player's digits
	inline const FLinearColor Dim = Hex(0x858585);
	inline const FLinearColor Line = Hex(0x3A3A3A);
	inline const FLinearColor BoxLine = Hex(0x7C7C7C);
	inline const FLinearColor Lift = Hex(0x363636);
	inline const FLinearColor Astray = Hex(0xD0A483);

	inline FBox2D Area(float X, float Y, float W, float H) { return FBox2D(FVector2D(X, Y), FVector2D(X + W, Y + H)); }
	inline FBox2D Around(float X, float Y, float W, float H) { return Area(X - W / 2, Y - H / 2, W, H); }
	// The ride: the game on its plate, the numbers on theirs.
	constexpr float CellSize = 90, GridSize = CellSize * 9, Gutter = 62, GameWidth = GridSize + Gutter * 2, SideWidth = 400, PlateGap = 24, PlateHeight = 1024, Head = 56, Pad = 24;
	// The numbers keep to the right edge, as far from it as from the top at the usual shapes; the game is centred in what is left.
	inline float SideLeft(const FPainter& P) { return P.W - 28 - SideWidth; }
	inline FVector2D RideCorner(const FPainter& P) { return FVector2D((SideLeft(P) - GameWidth) / 2, (P.H - PlateHeight) / 2); }
	inline FVector2D GridCorner(const FPainter& P) { return RideCorner(P) + FVector2D(Gutter, Head + 52); }
	inline FString Num(float Value) { return FString::FromInt(FMath::RoundToInt(Value)); }
}
