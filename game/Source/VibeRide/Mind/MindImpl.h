#pragma once
#include "Mind/ClaudeProcess.h"
#include "Mind/Mind.h"
#include "Mind/Wire.h"
#include "Containers/Ticker.h"
#include "Interfaces/IHttpRequest.h"

/** Where Claude is. Tests point these at stand-ins. */
struct FMindSettings
{
	FString Url = TEXT("https://api.anthropic.com");
	FString Key;     // empty: use the command
	FString Command; // empty: not installed
	double Timeout = 8;

	/** The real ones, with -VibeRideClaudeUrl= and -VibeRideClaude= from the command line on top. */
	static FMindSettings Find();
};

struct FMindImpl : public TSharedFromThis<FMindImpl>
{
	using FDone = TFunction<void(const TArray<FToolCall>&, const FString&, double)>;

	~FMindImpl() { Close(); }
	void Start(const FMindSettings& Where, const FString& Briefing, const TArray<FToolSpec>& Tools);
	void Warm();
	void Ask(const FString& Said, FDone Done);
	/** No callback comes after this. */
	void Close();

	FMind::ERoute Route = FMind::ERoute::None;
	struct FSentence
	{
		FString Said;
		FDone Done;
		double Asked = 0, Sent = 0, NotBefore = 0;
		int32 Tries = 0;
		bool bRunning = false, bAnswered = false;
		Wire::FAnswer Answer;
		double Seconds = 0;
		FHttpRequestPtr Request;
		TUniquePtr<FClaudeProcess> Process;
	};
	TArray<TSharedRef<FSentence>> Sentences;

private:
	bool Tick();
	void Send(const TSharedRef<FSentence>& Sentence);
	void Post(const TSharedRef<FSentence>& Sentence);
	void Finish(const TSharedRef<FSentence>& Sentence, Wire::FAnswer&& Answer);
	void Listen(const TSharedRef<FSentence>& Sentence);
	void KeepSpare();

	FMindSettings Settings;
	Wire::FPrompt Prompt;
	TArray<FString> Arguments;
	TUniquePtr<FClaudeProcess> Spare;
	FHttpRequestPtr Opening;
	double LastTraffic = 0, NextSpare = 0;
	int32 SparesLost = 0;
	bool bClosed = false;
	FTSTicker::FDelegateHandle Ticker;
};
