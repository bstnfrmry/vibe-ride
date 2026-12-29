#include "Voice/Voice.h"
#include "Async/Async.h"
#include "HAL/Event.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HAL/Runnable.h"
#include "HAL/RunnableThread.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Sound/SoundWave.h"
#include "Voice/Ear.h"
#include "Voice/VoiceLog.h"
#include "Voice/VoiceText.h"
#include <atomic>
#include <unistd.h>

THIRD_PARTY_INCLUDES_START
#include "transcribe.h"
THIRD_PARTY_INCLUDES_END

DEFINE_LOG_CATEGORY(LogVibeRideVoice);

struct FVoiceSentence
{
	TArray<float> Samples;
	double ReleasedAt = 0;
};

struct FVoicePending { bool bDropped = false; int32 Tag = INDEX_NONE; };

struct FVoiceImpl : FRunnable, TSharedFromThis<FVoiceImpl, ESPMode::ThreadSafe>
{
	/** Game thread only. Null once the owner is gone. */
	FVoice* Owner = nullptr;
	TUniquePtr<FEar> Ear;
	FString ModelFile, Language, Folder;
	FVoice::FGuide Guide = nullptr;
	/** Released sentences whose words have not been handed over yet. */
	std::atomic<int32> Pending{0};
	std::atomic<bool> bReady{false}, bNoModel{false}, bStop{false};
	bool bHeld = false, bDropHeld = false;
	int32 HeldTag = INDEX_NONE;
	/** One for each pending sentence, oldest first. */
	TArray<FVoicePending> Waiting;

	FCriticalSection Lock;
	TArray<FVoiceSentence> Queue;
	FString Hint;

	FEvent* Wake = FPlatformProcess::GetSynchEventFromPool(false);
	FRunnableThread* Thread = nullptr;

	/** The worker's alone: the library wants one thread per session. */
	transcribe_model* Model = nullptr;
	transcribe_session* Session = nullptr;

	virtual ~FVoiceImpl() override { FPlatformProcess::ReturnSynchEventToPool(Wake); }

	void Hear(TArray<float>&& Samples, double ReleasedAt)
	{
		{
			FScopeLock Guard(&Lock);
			Queue.Add({ MoveTemp(Samples), ReleasedAt });
		}
		Wake->Trigger();
	}

	/** Any thread. */
	void Tell(FVoice::FHeard Heard, double ReleasedAt)
	{
		AsyncTask(ENamedThreads::GameThread, [Weak = AsWeak(), Heard = MoveTemp(Heard), ReleasedAt]
		{
			const TSharedPtr<FVoiceImpl, ESPMode::ThreadSafe> Me = Weak.Pin();
			if (!Me || !Me->Owner) return;
			Me->Pending--;
			FVoicePending Asked;
			if (Me->Waiting.Num()) { Asked = Me->Waiting[0]; Me->Waiting.RemoveAt(0); }
			FVoice::FHeard Out;
			if (!Asked.bDropped) Out = Heard;
			Out.Tag = Asked.Tag;
			Out.Seconds = FPlatformTime::Seconds() - ReleasedAt;
			// A copy, because the listener may destroy the voice.
			const auto Listener = Me->Owner->OnHeard;
			if (Listener) Listener(Out);
		});
	}

	virtual uint32 Run() override
	{
		Load();
		while (!bStop)
		{
			FVoiceSentence Next;
			bool bAny = false;
			{
				FScopeLock Guard(&Lock);
				if (Queue.Num())
				{
					Next = MoveTemp(Queue[0]);
					Queue.RemoveAt(0);
					bAny = true;
				}
			}
			if (!bAny)
			{
				Wake->Wait();
				continue;
			}
			FVoice::FHeard Heard;
			if (Session)
			{
				const double From = FPlatformTime::Seconds();
				const float Length = float(Next.Samples.Num()) / FEar::Rate;
				if (!VoiceText::HasSpeech(Next.Samples))
				{
					UE_LOG(LogVibeRideVoice, Display, TEXT("%.1f s of silence"), Length);
				}
				else
				{
					FString Raw;
					if (Guide) Heard.Guided = Transcribe(Next.Samples, Guide, Heard.Cost);
					if (!Guide || Heard.Guided.IsEmpty() || Heard.Cost > FVoice::SureCost)
					{
						float Free = 0;
						Raw = Transcribe(Next.Samples, nullptr, Free);
						Heard.Text = VoiceText::Clean(Raw);
					}
					UE_LOG(LogVibeRideVoice, Display, TEXT("%.1f s heard in %.0f ms: \"%s\" at %.1f, \"%s\"%s"), Length, (FPlatformTime::Seconds() - From) * 1000, *Heard.Guided, Heard.Cost, *Raw, Heard.Text.IsEmpty() && !Raw.IsEmpty() ? TEXT(" (dropped)") : TEXT(""));
				}
				if (!Folder.IsEmpty()) Keep(Next.Samples, Heard);
			}
			if (!bStop) Tell(MoveTemp(Heard), Next.ReleasedAt);
		}
		transcribe_session_free(Session);
		transcribe_model_free(Model);
		return 0;
	}

	void Load()
	{
		if (access(TCHAR_TO_UTF8(*ModelFile), R_OK) != 0)
		{
			UE_LOG(LogVibeRideVoice, Error, TEXT("No speech model at %s: run scripts/models.sh, or scripts/ipad.sh for the iPad"), *ModelFile);
			bNoModel = true;
			return;
		}
		const double From = FPlatformTime::Seconds();
		transcribe_model_load_params Params;
		transcribe_model_load_params_init(&Params);
		transcribe_status Status = transcribe_model_load_file(TCHAR_TO_UTF8(*ModelFile), &Params, &Model);
		if (Status == TRANSCRIBE_OK) Status = transcribe_session_init(Model, nullptr, &Session);
		if (Status != TRANSCRIBE_OK)
		{
			UE_LOG(LogVibeRideVoice, Error, TEXT("The speech model does not load: %s"), UTF8_TO_TCHAR(transcribe_status_string(Status)));
			bNoModel = true;
			return;
		}
		transcribe_set_abort_callback(Session, [](void* Me) { return static_cast<FVoiceImpl*>(Me)->bStop.load(); }, this);
		const double Loaded = FPlatformTime::Seconds();
		if (bStop) return;

		// The first runs compile the shaders, and short and long sentences use different ones. Faint noise, as pure zeros may take a shortcut.
		FRandomStream Random(1);
		for (const float Length : { 1.2f, 4.f })
		{
			TArray<float> Noise;
			for (int32 i = 0; i < FEar::Rate * Length; i++) Noise.Add(Random.FRandRange(-0.01f, 0.01f));
			float Cost = 0;
			Transcribe(Noise, Guide, Cost);
		}
		if (bStop) return;
		bReady = true;
		UE_LOG(LogVibeRideVoice, Display, TEXT("%s on %s: loaded in %.2f s, warm after %.2f s"), *FPaths::GetCleanFilename(ModelFile), UTF8_TO_TCHAR(transcribe_model_backend(Model)), Loaded - From, FPlatformTime::Seconds() - From);
	}

	/** The newest 300, oldest out first. */
	void Keep(const TArray<float>& Samples, const FVoice::FHeard& Heard)
	{
		TArray<uint8> Data;
		TArray<int16> Whole;
		for (const float Sample : Samples) Whole.Add(int16(FMath::Clamp(Sample, -1.f, 1.f) * 32767));
		SerializeWaveFile(Data, reinterpret_cast<const uint8*>(Whole.GetData()), Whole.Num() * 2, 1, FEar::Rate);
		FString Words;
		for (const TCHAR C : Heard.Text.IsEmpty() ? Heard.Guided : Heard.Guided + TEXT(" - ") + Heard.Text) if (FChar::IsAlnum(C) || C == ' ' || C == '-') Words += C;
		IFileManager& Files = IFileManager::Get();
		TArray<FString> Old;
		Files.FindFiles(Old, *(Folder / TEXT("*.wav")), true, false);
		Old.Sort();
		for (int32 i = 0; i <= Old.Num() - 300; ++i) Files.Delete(*(Folder / Old[i]), false, false, true);
		FFileHelper::SaveArrayToFile(Data, *(Folder / FDateTime::Now().ToString(TEXT("%Y-%m-%d %H.%M.%S.%s ")) + Words.Left(60).TrimEnd() + TEXT(".wav")));
	}

	/** Cost says how much the guide had to bend it. */
	FString Transcribe(const TArray<float>& Samples, FVoice::FGuide By, float& Cost)
	{
		FString Now;
		{
			FScopeLock Guard(&Lock);
			Now = Hint;
		}
		transcribe_run_params Params;
		transcribe_run_params_init(&Params);
		Params.timestamps = TRANSCRIBE_TIMESTAMPS_NONE;
		const FTCHARToUTF8 Tongue(*Language), Prompt(*Now);
		if (!Language.IsEmpty()) Params.language = Tongue.Get();
		if (!Now.IsEmpty() && transcribe_model_supports(Model, TRANSCRIBE_FEATURE_CONTEXT_PROMPT)) Params.prompt = Prompt.Get();
		transcribe_poueg_guide(Session, By ? +[](void* Next, const char* const* Written, int32_t Num, const char** Allowed, int32_t Room, bool* bMayEnd) -> int32_t
		{
			return reinterpret_cast<FVoice::FGuide>(Next)(Written, Num, Allowed, Room, *bMayEnd);
		} : nullptr, reinterpret_cast<void*>(By));
		const transcribe_status Status = transcribe_run(Session, Samples.GetData(), Samples.Num(), &Params);
		if (Status != TRANSCRIBE_OK && !bStop) UE_LOG(LogVibeRideVoice, Warning, TEXT("Transcription: %s"), UTF8_TO_TCHAR(transcribe_status_string(Status)));
		Cost = transcribe_poueg_guide_cost(Session);
		// A sentence never fills the model's output, so one that does is the model repeating itself.
		if (Status == TRANSCRIBE_ERR_OUTPUT_TRUNCATED) return {};
		return FString(UTF8_TO_TCHAR(transcribe_full_text(Session))).TrimStartAndEnd();
	}
};

FVoice::FVoice() : Impl(MakeShared<FVoiceImpl, ESPMode::ThreadSafe>())
{
	Impl->Owner = this;
}

FVoice::~FVoice()
{
	Impl->Owner = nullptr;
	Impl->bStop = true;
	Impl->Ear.Reset();
	if (Impl->Thread)
	{
		// Waits for a load to finish, a second at most: Metal does not survive the app closing around it.
		Impl->Wake->Trigger();
		Impl->Thread->WaitForCompletion();
		delete Impl->Thread;
	}
}

void FVoice::Start()
{
	if (Impl->Thread) return;
	static const bool bLogs = []
	{
		transcribe_log_set([](transcribe_log_level Level, const char* Text, void*)
		{
			const FString Line = FString(UTF8_TO_TCHAR(Text)).TrimEnd();
			if (Line.IsEmpty()) return;
			if (Level == TRANSCRIBE_LOG_LEVEL_ERROR || Level == TRANSCRIBE_LOG_LEVEL_WARN)
			{
				UE_LOG(LogVibeRideVoice, Warning, TEXT("%s"), *Line);
			}
			else
			{
				UE_LOG(LogVibeRideVoice, Verbose, TEXT("%s"), *Line);
			}
		}, nullptr);
		return true;
	}();

	FString Name = TEXT(VIBERIDE_VOICE_MODEL);
	GConfig->GetString(TEXT("Voice"), TEXT("Model"), Name, GGameIni);
	Impl->Language = TEXT("en");
	GConfig->GetString(TEXT("Voice"), TEXT("Language"), Impl->Language, GGameIni);
	if (Impl->Language == TEXT("auto")) Impl->Language.Reset();
	FParse::Value(FCommandLine::Get(), TEXT("VoiceModel="), Name);
	// The library opens the file itself, so it needs the real path, in the editor and inside the app.
#if PLATFORM_IOS
	if (FPaths::IsRelative(Name)) Name = FString(FPlatformProcess::UserSettingsDir()) / TEXT("VibeRide/Models") / Name;
#endif
	if (FPaths::IsRelative(Name)) Name = IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*(FPaths::ProjectDir() / TEXT("Models") / Name));
	Impl->ModelFile = Name;

	FVoiceImpl* Me = Impl.Get();
	// Automated runs must not make macOS ask for the microphone.
	if (!FApp::IsUnattended())
	{
		Impl->Ear = MakeUnique<FEar>([Me](TArray<float>&& Samples, double ReleasedAt) { Me->Hear(MoveTemp(Samples), ReleasedAt); });
		Impl->Ear->Open();
	}
	Impl->Thread = FRunnableThread::Create(Me, TEXT("VibeRideVoice"), 8 * 1024 * 1024, TPri_AboveNormal);
}

void FVoice::SetHint(const FString& Hint)
{
	FScopeLock Guard(&Impl->Lock);
	Impl->Hint = Hint;
}

void FVoice::SetGuide(FGuide Guide) { if (!Impl->Thread) Impl->Guide = Guide; }
void FVoice::KeepIn(const FString& Folder) { if (!Impl->Thread) Impl->Folder = Folder; }

void FVoice::Press(int32 Tag)
{
	if (!Impl->Ear) return;
	Impl->bHeld = true;
	Impl->bDropHeld = false;
	Impl->HeldTag = Tag;
	Impl->Ear->Press();
}

void FVoice::Release()
{
	if (!Impl->bHeld) return;
	Impl->bHeld = false;
	Impl->Pending++; // before, as the sentence may come back at once
	Impl->Waiting.Add({ Impl->bDropHeld, Impl->HeldTag });
	if (!Impl->Ear->Release()) { Impl->Pending--; Impl->Waiting.Pop(); }
}

bool FVoice::Cancel()
{
	if (Impl->bHeld) { const bool bNew = !Impl->bDropHeld; Impl->bDropHeld = true; return bNew; }
	const int32 Last = Impl->Waiting.FindLastByPredicate([](const FVoicePending& P) { return !P.bDropped; });
	if (Last == INDEX_NONE) return false;
	Impl->Waiting[Last].bDropped = true;
	return true;
}

FVoice::EState FVoice::State() const
{
	if (Impl->bNoModel) return EState::NoModel;
	if (Impl->Ear)
	{
		if (Impl->Ear->State() == FEar::EState::NotAllowed) return EState::NotAllowed;
		if (Impl->Ear->State() == FEar::EState::NoMicrophone) return EState::NoMicrophone;
	}
	if (Impl->bHeld) return EState::Listening;
	if (!Impl->bReady || (Impl->Ear && Impl->Ear->State() == FEar::EState::Opening)) return EState::Loading;
	return Impl->Pending > 0 ? EState::Thinking : EState::Ready;
}

float FVoice::Level() const { return Impl->bHeld && Impl->Ear ? Impl->Ear->Level() : 0; }

FString FVoice::Problem() const
{
	switch (State())
	{
	case EState::NoMicrophone: return TEXT("No microphone");
	case EState::NotAllowed: return PLATFORM_IOS ? TEXT("Allow the microphone in Settings, Vibe Ride") : TEXT("Allow the microphone in System Settings, Privacy");
	case EState::NoModel: return TEXT("The speech model is missing");
	// The question of macOS can wait behind another window.
	case EState::Loading: return Impl->bReady ? TEXT("Waiting for the microphone") : TEXT("");
	default: return {};
	}
}

void FVoice::Feed(const FString& WavFile, int32 Tag)
{
	TArray<uint8> Bytes;
	FWaveModInfo Wave;
	FString Error;
	TArray<float> Samples;
	if (FFileHelper::LoadFileToArray(Bytes, *WavFile) && Wave.ReadWaveInfo(Bytes.GetData(), Bytes.Num(), &Error)
		&& *Wave.pSamplesPerSec == FEar::Rate && *Wave.pChannels == 1 && *Wave.pBitsPerSample == 16)
	{
		const int16* Data = reinterpret_cast<const int16*>(Wave.SampleDataStart);
		const int32 Count = FMath::Min(int32(Wave.SampleDataSize / 2), int32(FEar::LongestSentence * FEar::Rate));
		Samples.Reserve(Count);
		for (int32 i = 0; i < Count; i++) Samples.Add(Data[i] / 32768.f);
	}
	else UE_LOG(LogVibeRideVoice, Warning, TEXT("%s is not a 16 kHz mono 16-bit WAV %s"), *WavFile, *Error);
	Impl->Pending++;
	Impl->Waiting.Add({ false, Tag });
	Impl->Hear(MoveTemp(Samples), FPlatformTime::Seconds());
}

#if !UE_BUILD_SHIPPING
static FAutoConsoleCommand VoiceFeed(TEXT("Voice.Feed"), TEXT("Voice.Feed file.wav: transcribes a file and logs the words. To check a packaged app."),
	FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
	{
		static TUniquePtr<FVoice> Voice;
		if (!Voice) FCoreDelegates::OnEnginePreExit.AddLambda([] { Voice.Reset(); });
		if (!Voice) Voice = MakeUnique<FVoice>();
		Voice->Start();
		Voice->Feed(FString::Join(Args, TEXT(" ")));
	}));
#endif
