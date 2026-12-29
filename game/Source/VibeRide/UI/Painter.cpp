#include "UI/Painter.h"
#include "CanvasItem.h"
#include "Engine/Canvas.h"
#include "Engine/Texture2D.h"
#include "EngineFontServices.h"
#include "Fonts/FontMeasure.h"
#include "Misc/Paths.h"

void FPainter::Begin(UCanvas* InCanvas)
{
	Canvas = InCanvas;
	if (!Carrier) { Carrier.Reset(NewObject<UFont>()); Carrier->FontCacheType = EFontCacheType::Runtime; }
	Scale = FMath::Max(0.1f, FMath::Min(Canvas->ClipX / 1440, Canvas->ClipY / 1080));
	W = Canvas->ClipX / Scale;
	H = Canvas->ClipY / Scale;
	Alpha = 1;
}

void FPainter::Flush()
{
	if (Triangles.IsEmpty()) return;
	if (!Canvas->DefaultTexture || !Canvas->DefaultTexture->GetResource()) { Triangles.Reset(); return; }
	FCanvasTriangleItem Item(Triangles, Canvas->DefaultTexture->GetResource()); // plain white
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
	Triangles.Reset();
}

void FPainter::Triangle(FVector2D A, FVector2D B, FVector2D C, const FLinearColor& Ca, const FLinearColor& Cb, const FLinearColor& Cc)
{
	FCanvasUVTri& T = Triangles.AddDefaulted_GetRef();
	T.V0_Pos = A; T.V1_Pos = B; T.V2_Pos = C;
	T.V0_Color = Fade(Ca, Alpha); T.V1_Color = Fade(Cb, Alpha); T.V2_Color = Fade(Cc, Alpha);
}

void FPainter::Rect(const FBox2D& Box, const FLinearColor& Color)
{
	if (Color.A * Alpha < 0.004f) return;
	const FVector2D A(FMath::RoundToDouble(Box.Min.X * Scale), FMath::RoundToDouble(Box.Min.Y * Scale));
	const FVector2D D(FMath::Max(A.X + 1, FMath::RoundToDouble(Box.Max.X * Scale)), FMath::Max(A.Y + 1, FMath::RoundToDouble(Box.Max.Y * Scale)));
	Triangle(A, FVector2D(D.X, A.Y), D, Color, Color, Color);
	Triangle(A, D, FVector2D(A.X, D.Y), Color, Color, Color);
}

void FPainter::Rule(FVector2D A, FVector2D B, float Width, const FLinearColor& Color)
{
	// The same number of pixels wherever it falls: rounding both edges apart would make some rules thicker than others.
	const double Px = FMath::Max(1.0, FMath::RoundToDouble(Width * Scale));
	auto Edge = [&](double At) { return (FMath::RoundToDouble(At * Scale - Px / 2)) / Scale; };
	if (A.Y == B.Y) Rect(FBox2D(FVector2D(Edge(A.X), Edge(A.Y)), FVector2D(Edge(B.X) + Px / Scale, Edge(A.Y) + Px / Scale)), Color);
	else Rect(FBox2D(FVector2D(Edge(A.X), Edge(A.Y)), FVector2D(Edge(A.X) + Px / Scale, Edge(B.Y) + Px / Scale)), Color);
}

void FPainter::Frame(const FBox2D& B, float Width, const FLinearColor& Color)
{
	const float T = FMath::Max(1.f, FMath::RoundToFloat(Width * Scale)) / Scale;
	Rect(FBox2D(B.Min, FVector2D(B.Max.X, B.Min.Y + T)), Color);
	Rect(FBox2D(FVector2D(B.Min.X, B.Max.Y - T), B.Max), Color);
	Rect(FBox2D(FVector2D(B.Min.X, B.Min.Y + T), FVector2D(B.Min.X + T, B.Max.Y - T)), Color);
	Rect(FBox2D(FVector2D(B.Max.X - T, B.Min.Y + T), FVector2D(B.Max.X, B.Max.Y - T)), Color);
}

void FPainter::Disc(FVector2D C, float Radius, const FLinearColor& Color)
{
	// Without canvas antialiasing, one fading pixel around it does the job.
	constexpr int32 Sides = 40;
	C *= Scale;
	const float In = FMath::Max(0.f, Radius * Scale - 0.5f);
	auto At = [&](int32 i, float R) { const float A = i * 2 * PI / Sides; return C + FVector2D(FMath::Cos(A), FMath::Sin(A)) * R; };
	const FLinearColor Gone = Fade(Color, 0);
	for (int32 i = 0; i < Sides; ++i)
	{
		Triangle(C, At(i, In), At(i + 1, In), Color, Color, Color);
		Triangle(At(i, In), At(i, In + 1), At(i + 1, In + 1), Color, Gone, Gone);
		Triangle(At(i, In), At(i + 1, In + 1), At(i + 1, In), Color, Gone, Color);
	}
}

FSlateFontInfo FPainter::Font(EFace Face, int32 Size) const
{
	TSharedPtr<const FCompositeFont>& F = Fonts[int32(Face)];
	if (!F)
	{
		const TCHAR* Files[] = { TEXT("Regular"), TEXT("SemiBold") };
		F = MakeShared<FStandaloneCompositeFont>(NAME_None, FPaths::ProjectContentDir() / FString::Printf(TEXT("Fonts/IBMPlexSans-%s.ttf"), Files[int32(Face)]), EFontHinting::None, EFontLoadingPolicy::LazyLoad);
	}
	// Slate sizes are points at 96 dpi. Whole pixels keep the glyph atlas small.
	return FSlateFontInfo(F, FMath::Max(1, FMath::RoundToInt(Size * Scale)) * 0.75f);
}

float FPainter::Measure(const FString& S, int32 Size, EFace Face) const
{
	const TSharedPtr<FSlateFontMeasure> M = FEngineFontServices::Get().GetFontMeasure();
	return M ? float(FVector2D(M->Measure(S, Font(Face, Size))).X) / Scale : 0;
}

float FPainter::Text(const FString& S, float X, float Y, int32 Size, const FLinearColor& Color, EFace Face, float Align)
{
	const float Width = Measure(S, Size, Face);
	if (S.IsEmpty() || Alpha * Color.A < 0.004f) return Width;
	Flush();
	const FVector2D Pos(FMath::RoundToDouble((X - Width * Align) * Scale), FMath::RoundToDouble((Y + (Capitals / 2 - Ascent) * Size) * Scale));
	FCanvasTextItem Item(Pos, FText::AsCultureInvariant(S), Font(Face, Size), Fade(Color, Alpha));
	Item.Font = Carrier.Get();
	Canvas->DrawItem(Item);
	return Width;
}

float FPainter::TextFit(FString S, float X, float Y, float MaxWidth, int32 Size, const FLinearColor& Color, EFace Face, float Align)
{
	if (Measure(S, Size, Face) > MaxWidth)
	{
		while (S.Len() > 1 && Measure(S.TrimEnd() + TEXT("\u2026"), Size, Face) > MaxWidth) S.LeftChopInline(1);
		S = S.TrimEnd() + TEXT("\u2026");
	}
	return Text(S, X, Y, Size, Color, Face, Align);
}

float FPainter::Clock(double Seconds, float X, float Y, int32 Size, const FLinearColor& Color, EFace Face, float Align)
{
	const int32 S = FMath::Max(0, FMath::CeilToInt(Seconds - 0.001));
	const FString All = S >= 3600 ? FString::Printf(TEXT("%d:%02d:%02d"), S / 3600, S / 60 % 60, S % 60) : FString::Printf(TEXT("%d:%02d"), S / 60, S % 60);
	TArray<FString> Parts;
	All.ParseIntoArray(Parts, TEXT(":"));
	const float Colon = Measure(TEXT(":"), Size, Face);
	float Width = Colon * (Parts.Num() - 1);
	for (const FString& Part : Parts) Width += Measure(Part, Size, Face);
	X -= Width * Align;
	for (int32 i = 0; i < Parts.Num(); ++i)
	{
		if (i) X += Text(TEXT(":"), X, Y - 0.09f * Size, Size, Color, Face);
		X += Text(Parts[i], X, Y, Size, Color, Face);
	}
	return Width;
}
