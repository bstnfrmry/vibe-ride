#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Puzzle/SpokenDigits.h"
#include "Voice/Ear.h"
#include "Voice/Voice.h"
#include "Voice/VoiceText.h"

static constexpr EAutomationTestFlags VoiceFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter;

static FString VoiceAudio(const TCHAR* Name) { return FPaths::ProjectDir() / TEXT("Tests/Audio") / Name + TEXT(".wav"); }

static bool SkipsWithoutModel(FAutomationTestBase& Test)
{
	if (IFileManager::Get().FileExists(*(FPaths::ProjectDir() / TEXT("Models") / TEXT(VIBERIDE_VOICE_MODEL)))) return false;
	Test.AddInfo(TEXT("Skipped: no speech model, run scripts/models.sh"));
	return true;
}

struct FVoiceTalk
{
	FVoice Voice;
	TArray<FString> Heard;
	double From = FPlatformTime::Seconds();
};

/** Feeds files one after the other without waiting, then checks what came back, in order. */
static void Talk(FAutomationTestBase& Test, const TArray<FString>& Files, TFunction<void(const TArray<FString>&)> Check, TFunctionRef<void(FVoice&)> Then = [](FVoice&) {})
{
	TSharedRef<FVoiceTalk> Talk = MakeShared<FVoiceTalk>();
	Talk->Voice.OnHeard = [Heard = &Talk->Heard](const FVoice::FHeard& What) { Heard->Add(What.Text); };
	Talk->Voice.SetHint(TEXT("Sudoku by voice. Rows A to I, columns 1 to 9. B6 is either 3 or 5. D4 is a 9. Erase G2. Undo. H9 can be 1, 2 or 8."));
	Talk->Voice.Start();
	for (const FString& File : Files) Talk->Voice.Feed(File);
	Then(Talk->Voice);
	Test.AddCommand(new FFunctionLatentCommand([&Test, Talk, Check, Count = Files.Num()]
	{
		if (Talk->Heard.Num() < Count)
		{
			if (FPlatformTime::Seconds() - Talk->From < 60) return false;
			Test.AddError(TEXT("No answer in a minute"));
			return true;
		}
		Test.TestEqual(TEXT("Ready again"), int32(Talk->Voice.State()), int32(FVoice::EState::Ready));
		Check(Talk->Heard);
		return true;
	}));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVoiceHearsTest, "VibeRide.Voice.Hears", VoiceFlags)
bool FVoiceHearsTest::RunTest(const FString&)
{
	if (SkipsWithoutModel(*this)) return true;
	Talk(*this, { VoiceAudio(TEXT("b6-either-3-or-5")), VoiceAudio(TEXT("undo")), VoiceAudio(TEXT("erase-g2-fan")) }, [this](const TArray<FString>& Heard)
	{
		for (const FString& Text : Heard) AddInfo(Text);
		TestTrue(TEXT("The cell"), Heard[0].Replace(TEXT(" "), TEXT("")).Contains(TEXT("B6")));
		TestTrue(TEXT("The digits"), (Heard[0].Contains(TEXT("3")) || Heard[0].Contains(TEXT("three"))) && (Heard[0].Contains(TEXT("5")) || Heard[0].Contains(TEXT("five"))));
		TestTrue(TEXT("Undo"), Heard[1].Contains(TEXT("undo")));
		TestTrue(TEXT("Through a fan"), Heard[2].Contains(TEXT("erase")) && Heard[2].Contains(TEXT("G2")));
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVoiceCancelTest, "VibeRide.Voice.Cancel", VoiceFlags)
bool FVoiceCancelTest::RunTest(const FString&)
{
	if (SkipsWithoutModel(*this)) return true;
	const FString Undo = VoiceAudio(TEXT("undo"));
	Talk(*this, { Undo, Undo, Undo }, [this](const TArray<FString>& Heard)
	{
		TestTrue(TEXT("The older one stays"), Heard[0].Contains(TEXT("undo")));
		TestTrue(TEXT("Two are gone"), Heard[1].IsEmpty() && Heard[2].IsEmpty());
	}, [this](FVoice& Voice)
	{
		TestTrue(TEXT("The newest"), Voice.Cancel());
		TestTrue(TEXT("The one before"), Voice.Cancel());
	});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVoiceSilenceTest, "VibeRide.Voice.Silence", VoiceFlags)
bool FVoiceSilenceTest::RunTest(const FString&)
{
	if (SkipsWithoutModel(*this)) return true;
	Talk(*this, { VoiceAudio(TEXT("silence")), VoiceAudio(TEXT("fan")), VoiceAudio(TEXT("breath")) }, [this](const TArray<FString>& Heard)
	{
		for (const FString& Text : Heard) TestEqual(TEXT("Nothing was said"), Text, FString());
	});
	return true;
}

/** French voices reading English digits, which the model alone hears as "Faith", "Oh" or nothing. */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVoiceGuidedTest, "VibeRide.Voice.Guided", VoiceFlags)
bool FVoiceGuidedTest::RunTest(const FString&)
{
	if (SkipsWithoutModel(*this)) return true;
	const TArray<FString> Said = { TEXT("one"), TEXT("four"), TEXT("five"), TEXT("eight"), TEXT("three or five"), TEXT("four five eight") };
	struct FState { FVoice Voice; TArray<FVoice::FHeard> Heard; double From = FPlatformTime::Seconds(); };
	TSharedRef<FState> State = MakeShared<FState>();
	State->Voice.OnHeard = [Heard = &State->Heard](const FVoice::FHeard& What) { Heard->Add(What); };
	State->Voice.SetGuide(&SpokenDigits::Next);
	State->Voice.Start();
	for (int32 i = 0; i < Said.Num(); ++i) State->Voice.Feed(VoiceAudio(*(TEXT("digits-") + Said[i].Replace(TEXT(" "), TEXT("-")))), i + 10);
	State->Voice.Feed(VoiceAudio(TEXT("b6-either-3-or-5")));
	AddCommand(new FFunctionLatentCommand([this, State, Said]
	{
		if (State->Heard.Num() <= Said.Num())
		{
			if (FPlatformTime::Seconds() - State->From < 60) return false;
			AddError(TEXT("No answer in a minute"));
			return true;
		}
		for (int32 i = 0; i < Said.Num(); ++i)
		{
			const FVoice::FHeard& H = State->Heard[i];
			FString Words = H.Guided.Replace(TEXT(","), TEXT("")).Replace(TEXT("."), TEXT(""));
			const TCHAR* const Names[] = { TEXT("one"), TEXT("two"), TEXT("three"), TEXT("four"), TEXT("five"), TEXT("six"), TEXT("seven"), TEXT("eight"), TEXT("nine") };
			for (int32 D = 1; D <= 9; ++D) Words.ReplaceInline(*FString::FromInt(D), Names[D - 1]);
			TestEqual(TEXT("The words"), Words, Said[i]);
			TestTrue(FString::Printf(TEXT("%s costs %.1f"), *Said[i], H.Cost), H.Cost <= FVoice::SureCost);
			TestEqual(TEXT("The tag"), H.Tag, i + 10);
		}
		TestTrue(TEXT("A sentence does not fit, and is heard freely"), State->Heard.Last().Cost > 10 && State->Heard.Last().Text.Contains(TEXT("either")));
		return true;
	}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVoiceTextTest, "VibeRide.Voice.Text", VoiceFlags)
bool FVoiceTextTest::RunTest(const FString&)
{
	TestEqual(TEXT("Made up"), VoiceText::Clean(TEXT(" Thank you.")), FString());
	TestEqual(TEXT("A sound"), VoiceText::Clean(TEXT("[BLANK_AUDIO] (wind blowing)")), FString());
	TestEqual(TEXT("A real sentence stays as it is"), VoiceText::Clean(TEXT(" B6 is 3. Thank you.")), FString(TEXT("B6 is 3. Thank you.")));
	TestFalse(TEXT("Nothing at all"), VoiceText::HasSpeech({}));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVoiceButtonTest, "VibeRide.Voice.Button", VoiceFlags)
bool FVoiceButtonTest::RunTest(const FString&)
{
	struct FHeard { FCriticalSection Lock; TArray<TArray<float>> All; } Heard;
	FEar Ear([&Heard](TArray<float>&& Samples, double) { FScopeLock Guard(&Heard.Lock); Heard.All.Add(MoveTemp(Samples)); });
	const auto Sound = [](float Seconds, float Value) { TArray<float> Out; Out.Init(Value, FMath::RoundToInt32(Seconds * FEar::Rate)); return Out; };
	const auto Seconds = [&Heard](int32 At) { return float(Heard.All[At].Num()) / FEar::Rate; };

	Ear.Pretend(Sound(2, 0.1f), 0);
	Ear.Press();
	TestFalse(TEXT("A short press says nothing"), Ear.Release());

	Ear.Press();
	Ear.Pretend(Sound(1, 0.2f), 0);
	FPlatformProcess::Sleep(0.3f);
	TestTrue(TEXT("A sentence"), Ear.Release());
	TestEqual(TEXT("It waits for the end of the word"), Heard.All.Num(), 0);
	Ear.Pretend(Sound(0.5f, 0.3f), 0.4);
	if (!TestEqual(TEXT("It came"), Heard.All.Num(), 1)) return true;
	TestEqual(TEXT("Memory, sentence and tail"), Seconds(0), 0.5f + 1 + 0.3f, 0.02f);
	TestEqual(TEXT("The memory comes first"), Heard.All[0][0], 0.1f);

	Ear.Press();
	FPlatformProcess::Sleep(0.3f);
	Ear.Pretend(Sound(30, 0.4f), 0);
	TestTrue(TEXT("A long one"), Ear.Release());
	Ear.Press();
	if (!TestEqual(TEXT("Pressing again ends the last one at once"), Heard.All.Num(), 2)) return true;
	TestEqual(TEXT("Twenty seconds at most"), Seconds(1), 20.f, 0.01f);
	const int32 Old = Heard.All[1].IndexOfByKey(0.4f);
	TestEqual(TEXT("Nothing twice"), float(Old) / FEar::Rate, 0.2f, 0.02f);

	FPlatformProcess::Sleep(0.3f);
	TestTrue(TEXT("The microphone goes away"), Ear.Release());
	FPlatformProcess::Sleep(1);
	FScopeLock Guard(&Heard.Lock);
	TestEqual(TEXT("The sentence still ends"), Heard.All.Num(), 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVoiceLeavesTest, "VibeRide.Voice.LeavesWhileLoading", VoiceFlags)
bool FVoiceLeavesTest::RunTest(const FString&)
{
	if (SkipsWithoutModel(*this)) return true;
	for (const float Wait : { 0.f, 0.05f, 0.4f, 1.5f })
	{
		TUniquePtr<FVoice> Voice = MakeUnique<FVoice>();
		Voice->OnHeard = [this](const FVoice::FHeard&) { AddError(TEXT("Called after it was gone")); };
		Voice->Start();
		Voice->Feed(VoiceAudio(TEXT("b6-either-3-or-5")));
		FPlatformProcess::Sleep(Wait);
		Voice.Reset();
	}
	FVoice Unstarted;
	return true;
}
#endif
