#pragma once
#include "Puzzle/BrainGame.h"

enum class ELevel : uint8 { Easy, Medium, Hard };

/** Cells are 0-80, row by row. Row 0 is A, column 0 is 1. */
class FSudoku : public IBrainGame
{
public:
	struct FCell
	{
		uint8 Digit = 0;      // 0 is empty
		bool bGiven = false;  // printed, cannot be changed
		uint16 Marks = 0;     // bit 1-9: candidates the player wrote down
		bool operator==(const FCell&) const = default;
	};
	struct FPuzzle { uint8 Givens[81] = {}, Solution[81] = {}; };

	/** Makes a puzzle with exactly one solution. Safe on any thread. */
	static FPuzzle Make(ELevel Level, int32 Seed);

	/** Starts a puzzle. This can be undone like any other step. */
	void Start(const FPuzzle& Puzzle, ELevel Level);
	const FCell& At(int32 Cell) const { return Cells[Cell]; }
	ELevel Level() const { return CurrentLevel; }
	/** Goes up with every change, so a view knows when to look again. */
	int32 Version() const { return Changes; }
	/** Cells changed by the last Apply, Write, Mark or Erase. */
	const TArray<int32>& Touched() const { return LastTouched; }
	static FString CellName(int32 Cell) { return FString::Printf(TEXT("%c%d"), TCHAR('A' + Cell / 9), Cell % 9 + 1); }

	// For mouse and keyboard. Each is one undo step.
	void Write(int32 Cell, int32 Digit);
	void ToggleMark(int32 Cell, int32 Digit);
	void Erase(int32 Cell);
	/** The cell next to this one, around the edge if need be. The middle when there is none yet. */
	static int32 Beside(int32 Cell, int32 Right, int32 Down);
	/** How often a digit stands in the grid, printed or written, right or wrong. */
	int32 Count(int32 Digit) const;

	/** Set when a tool call asked for a new puzzle; whoever owns the game makes one and calls Start. */
	TOptional<ELevel> WantsNew;

	// IBrainGame
	virtual FName Id() const override { return TEXT("Sudoku"); }
	virtual FString Briefing() const override;
	virtual TArray<FToolSpec> Tools() const override;
	virtual FString SpeechHint() const override;
	virtual bool Quick(const FString& Said, TArray<FToolCall>& Out) const override;
	virtual FString Apply(const TArray<FToolCall>& Calls) override;
	virtual bool Undo() override;
	virtual bool Redo() override;
	virtual bool IsWon() const override;
	virtual FString Save() const override;
	virtual bool Load(const FString& Text) override;

private:
	struct FStep { FCell Cells[81]; uint8 Solution[81]; ELevel Level; };
	FStep Now() const;
	void Become(const FStep& Step);
	void Remember();
	bool StepBack();
	void Change(int32 Cell, int32 Digit, uint16 Marks);
	/** Call at the end of everything the player does: forgets the oldest steps and tells what is different from before. */
	void Settle(const FStep& Before);
	FCell Cells[81];
	uint8 Solution[81] = {};
	ELevel CurrentLevel = ELevel::Medium;
	TArray<FStep> Past, Future; // Future: what was undone, the next to come back last
	TArray<int32> LastTouched;
	int32 Changes = 0;
};
