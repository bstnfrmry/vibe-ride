#pragma once
#include "Core/Types.h"

/** A game played while riding. Sudoku is the first; others can follow behind the same door.
 *  The language model never sees a game: it gets Briefing(), Tools() and the words that were said. */
class IBrainGame
{
public:
	virtual ~IBrainGame() = default;
	virtual FName Id() const = 0;

	/** What the language model must know to turn speech into tool calls. Never holds anything about the state of play. */
	virtual FString Briefing() const = 0;
	virtual TArray<FToolSpec> Tools() const = 0;
	/** Example sentences that prime the speech model for this game's words. */
	virtual FString SpeechHint() const = 0;
	/** Understands sentences that can only mean one thing, without the language model. Must refuse anything else. */
	virtual bool Quick(const FString& Said, TArray<FToolCall>& Out) const = 0;

	/** Carries out everything from one sentence as a single undo step. Returns what was done in a few words ("B6: 3 5"),
	 *  never whether it was right. Empty when nothing could be done. */
	virtual FString Apply(const TArray<FToolCall>& Calls) = 0;
	virtual bool Undo() = 0;
	/** Brings back what was undone last, until something new is done. */
	virtual bool Redo() = 0;
	virtual bool IsWon() const = 0;

	/** The whole state as text, to carry on another day. */
	virtual FString Save() const = 0;
	virtual bool Load(const FString& Text) = 0;
};
