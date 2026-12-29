#include "Mind/Mind.h"
#include "Mind/MindImpl.h"
#include "Mind/MindLog.h"
#include "HttpModule.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include <unistd.h>

/** More at once would only slow each other down. */
static constexpr int32 MaxRunning = 3;
static constexpr double SpareLife = 600;

FMindSettings FMindSettings::Find()
{
	FMindSettings Out;
	const FString Home = FPlatformProcess::UserHomeDir();
#if PLATFORM_IOS
	const FString KeyFile = FString(FPlatformProcess::UserSettingsDir()) / TEXT("VibeRide/key");
#else
	const FString KeyFile = Home / TEXT(".config/viberide/key");
#endif
	FString Key;
	if (FFileHelper::LoadFileToString(Key, *KeyFile, FFileHelper::EHashOptions::None, FILEREAD_Silent))
	{
		Key.TrimStartAndEndInline();
		bool bClean = !Key.IsEmpty();
		for (const TCHAR C : Key) bClean &= C > ' ' && C < 127;
		if (bClean) Out.Key = Key;
		else UE_LOG(LogVibeRideMind, Warning, TEXT("The key file does not hold a key"));
	}
	// An app started from the Finder does not have the shell's PATH.
	if (!PLATFORM_IOS) for (const FString& Command : {Home / TEXT(".local/bin/claude"), FString(TEXT("/opt/homebrew/bin/claude")), FString(TEXT("/usr/local/bin/claude"))})
	{
		if (access(TCHAR_TO_UTF8(*Command), X_OK) == 0) { Out.Command = Command; break; }
	}
	FParse::Value(FCommandLine::Get(), TEXT("VibeRideClaudeUrl="), Out.Url);
	FParse::Value(FCommandLine::Get(), TEXT("VibeRideClaude="), Out.Command);
	return Out;
}

void FMindImpl::Start(const FMindSettings& Where, const FString& Briefing, const TArray<FToolSpec>& Tools)
{
	Settings = Where;
	Prompt = {Briefing, Tools};
	Arguments = Wire::CliArguments(Prompt);
	Spare.Reset();
	NextSpare = SparesLost = 0;
	Route = !Settings.Key.IsEmpty() ? FMind::ERoute::ApiKey : !Settings.Command.IsEmpty() ? FMind::ERoute::ClaudeCli : FMind::ERoute::None;
	UE_LOG(LogVibeRideMind, Log, TEXT("Reaching Claude through %s"), Route == FMind::ERoute::ApiKey ? TEXT("the API") : Route == FMind::ERoute::ClaudeCli ? *Settings.Command : TEXT("nothing"));
	if (!Ticker.IsValid()) Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSPLambda(this, [this](float) { return Tick(); }));
	Warm();
}

void FMindImpl::Warm()
{
	if (bClosed) return;
	if (Route == FMind::ERoute::ClaudeCli) { NextSpare = 0; KeepSpare(); }
	if (Route != FMind::ERoute::ApiKey || Opening || FPlatformTime::Seconds() - LastTraffic < 20) return;
	// Any reply will do, even "not found": what counts is the open connection. It needs no key and costs nothing.
	LastTraffic = FPlatformTime::Seconds();
	Opening = FHttpModule::Get().CreateRequest();
	Opening->SetURL(Settings.Url);
	Opening->SetVerb(TEXT("HEAD"));
	Opening->SetTimeout(Settings.Timeout);
	Opening->OnProcessRequestComplete().BindSPLambda(this, [this](FHttpRequestPtr, FHttpResponsePtr, bool) { Opening.Reset(); });
	Opening->ProcessRequest();
}

void FMindImpl::Ask(const FString& Said, FDone Done)
{
	const TSharedRef<FSentence> Sentence = MakeShared<FSentence>();
	Sentence->Said = Said.TrimStartAndEnd();
	Sentence->Done = MoveTemp(Done);
	Sentence->Asked = FPlatformTime::Seconds();
	Sentences.Add(Sentence);
	if (Route == FMind::ERoute::None) Finish(Sentence, {{}, TEXT("Claude is not set up")});
	else if (Sentence->Said.IsEmpty()) Finish(Sentence, {});
	else
	{
		int32 Running = 0;
		for (const auto& Other : Sentences) Running += Other->bRunning;
		if (Running < MaxRunning) Send(Sentence);
	}
	// Answers wait for the next tick, so that Done never runs inside Ask.
	if (!Ticker.IsValid()) Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateSPLambda(this, [this](float) { return Tick(); }));
}

void FMindImpl::Send(const TSharedRef<FSentence>& Sentence)
{
	Sentence->bRunning = true;
	Sentence->Sent = FPlatformTime::Seconds();
	++Sentence->Tries;
	if (Route == FMind::ERoute::ApiKey) { Post(Sentence); return; }

	Sentence->Process = MoveTemp(Spare);
	const FString Line = Wire::CliSentence(Sentence->Said);
	if (Sentence->Process && Sentence->Process->Write(Line)) return;
	Sentence->Process = FClaudeProcess::Start(Settings.Command, Arguments);
	if (!Sentence->Process || !Sentence->Process->Write(Line)) Finish(Sentence, {{}, Wire::NoAnswer});
}

void FMindImpl::Post(const TSharedRef<FSentence>& Sentence)
{
	const FHttpRequestRef Request = FHttpModule::Get().CreateRequest();
	Sentence->Request = Request;
	Request->SetURL(Settings.Url / TEXT("v1/messages"));
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("content-type"), TEXT("application/json"));
	Request->SetHeader(TEXT("anthropic-version"), TEXT("2026-10-21"));
	Request->SetHeader(TEXT("x-api-key"), Settings.Key);
	Request->SetContentAsString(Wire::ApiRequest(Prompt, Sentence->Said));
	Request->SetTimeout(Settings.Timeout);
	Request->OnProcessRequestComplete().BindSPLambda(this, [this, Weak = TWeakPtr<FSentence>(Sentence)](FHttpRequestPtr Done, FHttpResponsePtr Response, bool bOk)
	{
		const TSharedPtr<FSentence> Asked = Weak.Pin();
		if (!Asked || Asked->Request != Done) return;
		LastTraffic = FPlatformTime::Seconds();
		Wire::FAnswer Answer;
		if (bOk && Response) Answer = Wire::ApiAnswer(Prompt, Response->GetResponseCode(), Response->GetContentAsString());
		else
		{
			const EHttpFailureReason Reason = Done->GetFailureReason();
			UE_LOG(LogVibeRideMind, Warning, TEXT("No reply: %s"), LexToString(Reason));
			const bool bTimedOut = Reason == EHttpFailureReason::TimedOut;
			Answer = {{}, bTimedOut ? Wire::NoAnswer : Wire::NoConnection, !bTimedOut};
		}
		Finish(Asked.ToSharedRef(), MoveTemp(Answer));
	});
	Request->ProcessRequest();
}

void FMindImpl::Finish(const TSharedRef<FSentence>& Sentence, Wire::FAnswer&& Answer)
{
	Sentence->Process.Reset();
	Sentence->Request.Reset();
	Sentence->bRunning = false;
	if (Answer.bRetry && Sentence->Tries < 2)
	{
		Sentence->NotBefore = FPlatformTime::Seconds() + 0.4;
		return;
	}
	Sentence->bAnswered = true;
	Sentence->Answer = MoveTemp(Answer);
	Sentence->Seconds = FPlatformTime::Seconds() - Sentence->Asked;
}

void FMindImpl::Listen(const TSharedRef<FSentence>& Sentence)
{
	TArray<FString> Lines;
	const bool bAlive = Sentence->Process->Read(Lines);
	for (const FString& Line : Lines)
	{
		Wire::FAnswer Answer;
		if (Wire::CliAnswer(Prompt, Line, Answer)) { Finish(Sentence, MoveTemp(Answer)); return; }
	}
	if (!bAlive)
	{
		UE_LOG(LogVibeRideMind, Warning, TEXT("The claude command ended without an answer"));
		Finish(Sentence, {{}, Wire::NoAnswer, true});
	}
	else if (FPlatformTime::Seconds() - Sentence->Sent > Settings.Timeout)
	{
		UE_LOG(LogVibeRideMind, Warning, TEXT("The claude command took too long"));
		Finish(Sentence, {{}, Wire::NoAnswer});
	}
}

void FMindImpl::KeepSpare()
{
	const double Now = FPlatformTime::Seconds();
	if (Spare)
	{
		TArray<FString> Ignored;
		if (!Spare->Read(Ignored))
		{
			// Something is wrong with the command: try again, but ever more rarely.
			Spare.Reset();
			NextSpare = Now + FMath::Min(5.0 * (1 << FMath::Min(SparesLost++, 6)), 300.0);
		}
		else if (Spare->Age() > SpareLife) Spare.Reset();
		else if (Spare->Age() > 5) SparesLost = 0;
	}
	if (Spare || Now < NextSpare) return;
	Spare = FClaudeProcess::Start(Settings.Command, Arguments);
	if (!Spare) NextSpare = Now + 60;
}

bool FMindImpl::Tick()
{
	const TSharedRef<FMindImpl> Self = AsShared(); // Done may destroy the mind
	int32 Running = 0;
	for (int32 i = 0; i < Sentences.Num(); ++i)
	{
		const TSharedRef<FSentence> Sentence = Sentences[i];
		if (!Sentence->bRunning && !Sentence->bAnswered && Running < MaxRunning && FPlatformTime::Seconds() >= Sentence->NotBefore) Send(Sentence);
		if (Sentence->bRunning && Sentence->Process) Listen(Sentence);
		Running += Sentence->bRunning;
	}
	// The next spare starts only now, to leave the processor to the sentence.
	if (Route == FMind::ERoute::ClaudeCli && Running == 0) KeepSpare();

	while (!bClosed)
	{
		const int32 At = Sentences.IndexOfByPredicate([](const TSharedRef<FSentence>& Each) { return Each->bAnswered; });
		if (At == INDEX_NONE) break;
		const TSharedRef<FSentence> Sentence = Sentences[At];
		Sentences.RemoveAt(At);
		UE_LOG(LogVibeRideMind, Log, TEXT("%d calls in %.2f s %s"), Sentence->Answer.Calls.Num(), Sentence->Seconds, *Sentence->Answer.Problem);
		if (Sentence->Done) Sentence->Done(Sentence->Answer.Calls, Sentence->Answer.Problem, Sentence->Seconds);
	}
	return !bClosed;
}

void FMindImpl::Close()
{
	if (bClosed) return;
	bClosed = true;
	FTSTicker::RemoveTicker(Ticker);
	if (Opening) { Opening->OnProcessRequestComplete().Unbind(); Opening->CancelRequest(); }
	for (const TSharedRef<FSentence>& Sentence : Sentences)
	{
		if (!Sentence->Request) continue;
		Sentence->Request->OnProcessRequestComplete().Unbind();
		Sentence->Request->CancelRequest();
	}
	Sentences.Empty();
	Spare.Reset();
}

FMind::FMind() : Impl(MakeShared<FMindImpl>()) {}
FMind::~FMind() { Impl->Close(); }
void FMind::Start(const FString& Briefing, const TArray<FToolSpec>& Tools) { Impl->Start(FMindSettings::Find(), Briefing, Tools); }
FMind::ERoute FMind::Route() const { return Impl->Route; }
void FMind::Warm() { Impl->Warm(); }
void FMind::Ask(const FString& Said, TFunction<void(const TArray<FToolCall>&, const FString&, double)> Done) { Impl->Ask(Said, MoveTemp(Done)); }
bool FMind::IsBusy() const { return Impl->Sentences.Num() > 0; }
