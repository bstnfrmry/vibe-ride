#pragma once
#include "Core/Types.h"

/** Turns a sentence into tool calls with a fast Claude model. Every sentence is a fresh request holding only the briefing, the tools and
 *  the words. Nothing about the game, and no results, ever go in. Use from the game thread; callbacks come on the game thread. */
class FMind
{
public:
	enum class ERoute : uint8 { None, ApiKey, ClaudeCli };

	FMind();
	~FMind();
	/** Finds a way to reach Claude: a key in ~/.config/viberide/key, else the claude command of the user's own subscription. */
	void Start(const FString& Briefing, const TArray<FToolSpec>& Tools);
	ERoute Route() const;
	/** Call when the rider starts talking, so that whatever can be prepared is ready when the words arrive. */
	void Warm();
	/** Answers once: with calls (none if it was not a command), or with a short problem such as "Claude did not answer". Answers come as soon as they are there, in any order. */
	void Ask(const FString& Said, TFunction<void(const TArray<FToolCall>& Calls, const FString& Problem, double Seconds)> Done);
	bool IsBusy() const;

private:
	TSharedPtr<struct FMindImpl> Impl;
};
