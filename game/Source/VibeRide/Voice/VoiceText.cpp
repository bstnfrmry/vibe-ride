#include "Voice/VoiceText.h"
#include "Internationalization/Regex.h"

bool VoiceText::HasSpeech(const TArray<float>& Samples)
{
	constexpr int32 Frame = 320; // 20 ms
	TArray<float> Loud;
	for (int32 At = 0; At + Frame <= Samples.Num(); At += Frame)
	{
		float Sum = 0;
		for (int32 i = 0; i < Frame; i++) Sum += FMath::Square(Samples[At + i]);
		Loud.Add(10 * FMath::LogX(10.f, Sum / Frame + 1e-10f));
	}
	if (Loud.Num() < 5) return false;
	Loud.Sort();
	const float High = Loud[int32(0.95f * (Loud.Num() - 1))], Low = Loud[int32(0.1f * (Loud.Num() - 1))];
	// Phrases in a fan's noise at 6 dB still span 8 dB; the fan alone spans 3.
	return High > -55 && High - Low > 5;
}

FString VoiceText::Clean(const FString& Raw)
{
	FString Out;
	int32 From = 0;
	const FRegexPattern Pattern(TEXT("\\[[^\\]]*\\]|\\([^)]*\\)|<[^>]*>|\\*[^*]*\\*|[\u266A\u266B]"));
	FRegexMatcher Sounds(Pattern, Raw);
	while (Sounds.FindNext())
	{
		Out += Raw.Mid(From, Sounds.GetMatchBeginning() - From);
		From = Sounds.GetMatchEnding();
	}
	Out += Raw.Mid(From);
	Out.TrimStartAndEndInline();

	FString Bare;
	for (const TCHAR Letter : Out.ToLower()) if (FChar::IsAlnum(Letter) || Letter == ' ') Bare += Letter;
	Bare.TrimStartAndEndInline();
	static const TSet<FString> Inventions = {
		TEXT("thank you"), TEXT("thank you very much"), TEXT("thank you so much"), TEXT("thanks"), TEXT("thanks for watching"), TEXT("thank you for watching"),
		TEXT("please subscribe"), TEXT("bye"), TEXT("bye bye"), TEXT("you"), TEXT("yeah"), TEXT("okay"), TEXT("hmm"), TEXT("mm"), TEXT("mmhmm"), TEXT("mhm"), TEXT("um"), TEXT("uh"), TEXT("oh"), TEXT("ah"),
		TEXT("the"), TEXT("so"), TEXT("merci"), TEXT("i"), TEXT("a"),
	};
	return Inventions.Contains(Bare) ? FString() : Out;
}
