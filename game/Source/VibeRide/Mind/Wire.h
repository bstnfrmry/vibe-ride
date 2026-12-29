#pragma once
#include "Core/Types.h"

/** What goes to Claude and what comes back, as plain text on both routes. No state, no network. */
namespace Wire
{
	/** Enough of the tools to write a request, and the only names an answer may use. */
	struct FPrompt
	{
		FString Briefing;
		TArray<FToolSpec> Tools;
	};

	/** Calls when Problem is empty. bRetry: worth asking once more. */
	struct FAnswer
	{
		TArray<FToolCall> Calls;
		FString Problem;
		bool bRetry = false;
	};

	extern const TCHAR* const NoAnswer;
	extern const TCHAR* const NoConnection;
	extern const TCHAR* const NotSignedIn;
	extern const TCHAR* const UsageLimit;

	/** Bare words read like someone chatting with Claude. As a quoted transcript, far more misheard ones are understood. */
	FString Framed(const FString& Said);

	/** Body of a Messages API request. */
	FString ApiRequest(const FPrompt& Prompt, const FString& Said);
	FAnswer ApiAnswer(const FPrompt& Prompt, int32 Status, const FString& Body);

	/** Arguments of a claude process that waits for one sentence on its input. */
	TArray<FString> CliArguments(const FPrompt& Prompt);
	/** The line to write to it. */
	FString CliSentence(const FString& Said);
	/** Reads one line of its output. True when it was the last word on the sentence. */
	bool CliAnswer(const FPrompt& Prompt, const FString& Line, FAnswer& Out);
}
