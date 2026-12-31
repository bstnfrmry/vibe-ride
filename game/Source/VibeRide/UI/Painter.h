#pragma once
#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "Engine/Font.h"
#include "Fonts/CompositeFont.h"
#include "Fonts/SlateFontInfo.h"
#include "UObject/StrongObjectPtr.h"

enum class EFace : uint8 { Regular, SemiBold };

/** A colour as it should look on the screen. The canvas shows its linear colours through a plain 2.2 curve, not sRGB: dark greys would come out too light. */
inline FLinearColor Hex(uint32 Rgb, float Alpha = 1)
{
	auto Part = [&](int32 Shift) { return FMath::Pow((Rgb >> Shift & 255) / 255.f, 2.2f); };
	return FLinearColor(Part(16), Part(8), Part(0), Alpha);
}
inline FLinearColor Fade(FLinearColor C, float Alpha) { C.A *= Alpha; return C; }

/** Crisp text, rules and dots on a canvas. The screen is at least 1440 x 1080 units; wider or taller ones get more room, not bigger things. */
class FPainter
{
public:
	void Begin(class UCanvas* InCanvas);
	void Flush();

	float W = 1440, H = 1080, Scale = 1;
	/** Multiplies everything drawn, for fading whole groups. */
	float Alpha = 1;

	/** Snaps to whole pixels, and never vanishes. */
	void Rect(const FBox2D& Box, const FLinearColor& Color);
	void Frame(const FBox2D& Box, float Width, const FLinearColor& Color);
	/** Rules between two points, level or upright, centred on them. */
	void Rule(FVector2D A, FVector2D B, float Width, const FLinearColor& Color);
	void Disc(FVector2D Center, float Radius, const FLinearColor& Color);
	/** A box with round corners, in one colour or from one at the top to another at the bottom. */
	void Round(const FBox2D& Box, float Radius, const FLinearColor& Top, const FLinearColor& Low);
	void Round(const FBox2D& Box, float Radius, const FLinearColor& Color) { Round(Box, Radius, Color, Color); }
	/** The edge of such a box, inside it. */
	void Ring(const FBox2D& Box, float Radius, float Width, const FLinearColor& Top, const FLinearColor& Low);
	void Ring(const FBox2D& Box, float Radius, float Width, const FLinearColor& Color) { Ring(Box, Radius, Width, Color, Color); }
	/** Light that fades out from its centre. */
	void Halo(FVector2D Center, FVector2D Reach, const FLinearColor& Color);

	// Y is the middle of the capitals and digits. Align is 0 left, 0.5 centre, 1 right. All return the width.
	float Text(const FString& String, float X, float Y, int32 Size, const FLinearColor& Color, EFace Face = EFace::Regular, float Align = 0);
	/** Cuts what does not fit. */
	float TextFit(FString String, float X, float Y, float MaxWidth, int32 Size, const FLinearColor& Color, EFace Face = EFace::Regular, float Align = 0);
	/** Hours, minutes and seconds, with the colons lifted to the middle of the digits. */
	float Clock(double Seconds, float X, float Y, int32 Size, const FLinearColor& Color, EFace Face = EFace::Regular, float Align = 0);
	float Measure(const FString& String, int32 Size, EFace Face = EFace::Regular) const;
	/** Where the middle of smaller text goes to stand on the same line as bigger text at Y. */
	static float SameLine(float Y, int32 Big, int32 Small) { return Y + Capitals / 2 * (Big - Small); }

	static constexpr float Capitals = 0.705f, Ascent = 1.011f; // Nunito, in em

private:
	FSlateFontInfo Font(EFace Face, int32 Size) const;
	void Triangle(FVector2D A, FVector2D B, FVector2D C, const FLinearColor& Ca, const FLinearColor& Cb, const FLinearColor& Cc);
	class UCanvas* Canvas = nullptr;
	TArray<FCanvasUVTri> Triangles;
	mutable TSharedPtr<const FCompositeFont> Fonts[2];
	/** Text items refuse to draw without a UFont, even when told which Slate font to use. */
	TStrongObjectPtr<class UFont> Carrier;
};
