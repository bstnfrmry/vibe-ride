#include "Puzzle/Sudoku.h"
#include "Puzzle/SudokuMaker.h"

namespace
{
constexpr int32 MaxSteps = 1000; // about 400 kB
constexpr uint16 AllMarks = 0x3FE;
const TCHAR* const LevelNames[] = {TEXT("easy"), TEXT("medium"), TEXT("hard")};

bool IsCell(int32 Cell) { return Cell >= 0 && Cell < 81; }
bool IsDigit(int32 Digit) { return Digit >= 1 && Digit <= 9; }

/** 81 characters, digits or dots. */
bool ReadGrid(const FString& Text, uint8* Out)
{
	if (Text.Len() != 81) return false;
	for (int32 i = 0; i < 81; ++i)
	{
		const TCHAR C = Text[i];
		if (C != '.' && (C < '1' || C > '9')) return false;
		Out[i] = C == '.' ? 0 : uint8(C - '0');
	}
	return true;
}
}

FSudoku::FPuzzle FSudoku::Make(ELevel Level, int32 Seed)
{
	const SudokuMaker::FMade Made = SudokuMaker::Make(int32(Level), Seed);
	FPuzzle Out;
	FMemory::Memcpy(Out.Givens, Made.Givens, 81);
	FMemory::Memcpy(Out.Solution, Made.Solution, 81);
	return Out;
}

void FSudoku::Start(const FPuzzle& Puzzle, ELevel Level)
{
	// Going back to a grid that never held a puzzle would help nobody.
	if (Solution[0]) Remember();
	const FStep Before = Now();
	for (int32 i = 0; i < 81; ++i)
	{
		Cells[i] = FCell{Puzzle.Givens[i], Puzzle.Givens[i] != 0, 0};
		Solution[i] = Puzzle.Solution[i];
	}
	CurrentLevel = Level;
	Settle(Before);
}

FSudoku::FStep FSudoku::Now() const
{
	FStep Step;
	for (int32 i = 0; i < 81; ++i) { Step.Cells[i] = Cells[i]; Step.Solution[i] = Solution[i]; }
	Step.Level = CurrentLevel;
	return Step;
}

void FSudoku::Become(const FStep& Step)
{
	for (int32 i = 0; i < 81; ++i) { Cells[i] = Step.Cells[i]; Solution[i] = Step.Solution[i]; }
	CurrentLevel = Step.Level;
}

void FSudoku::Remember()
{
	Past.Add(Now());
	Future.Reset();
}

bool FSudoku::StepBack()
{
	if (Past.IsEmpty()) return false;
	Future.Add(Now());
	Become(Past.Pop(EAllowShrinking::No));
	return true;
}

void FSudoku::Settle(const FStep& Before)
{
	if (Past.Num() > MaxSteps) Past.RemoveAt(0, Past.Num() - MaxSteps, EAllowShrinking::No);
	LastTouched.Reset();
	const bool bOtherPuzzle = FMemory::Memcmp(Before.Solution, Solution, 81) != 0;
	if (!bOtherPuzzle) for (int32 i = 0; i < 81; ++i) if (Before.Cells[i] != Cells[i]) LastTouched.Add(i);
	if (bOtherPuzzle || LastTouched.Num() > 0 || Before.Level != CurrentLevel) ++Changes;
}

/** The only way a player's cell changes. A digit and marks never share a cell: written big, the digit covers them. */
void FSudoku::Change(int32 Cell, int32 Digit, uint16 Marks)
{
	const FCell New{uint8(Digit), false, uint16(Digit ? 0 : Marks & AllMarks)};
	if (!Solution[0] || Cells[Cell].bGiven || Cells[Cell] == New) return;
	Remember();
	Cells[Cell] = New;
}

void FSudoku::Write(int32 Cell, int32 Digit)
{
	if (!IsCell(Cell) || !IsDigit(Digit)) return;
	const FStep Before = Now();
	Change(Cell, Digit, 0);
	Settle(Before);
}

void FSudoku::ToggleMark(int32 Cell, int32 Digit)
{
	if (!IsCell(Cell) || !IsDigit(Digit)) return;
	const FStep Before = Now();
	// Doubting a written digit makes it a candidate again, next to the new one.
	const FCell& Old = Cells[Cell];
	Change(Cell, 0, Old.Digit ? uint16(1 << Old.Digit | 1 << Digit) : uint16(Old.Marks ^ 1 << Digit));
	Settle(Before);
}

void FSudoku::Erase(int32 Cell)
{
	if (!IsCell(Cell)) return;
	const FStep Before = Now();
	Change(Cell, 0, 0);
	Settle(Before);
}

bool FSudoku::Undo()
{
	const FStep Before = Now();
	if (!StepBack()) return false;
	Settle(Before);
	return true;
}

bool FSudoku::Redo()
{
	if (Future.IsEmpty()) return false;
	const FStep Before = Now();
	Past.Add(Before);
	Become(Future.Pop(EAllowShrinking::No));
	Settle(Before);
	return true;
}

int32 FSudoku::Beside(int32 Cell, int32 Right, int32 Down)
{
	return IsCell(Cell) ? (Cell / 9 + Down + 9) % 9 * 9 + (Cell % 9 + Right + 9) % 9 : 40;
}

int32 FSudoku::Count(int32 Digit) const
{
	int32 Out = 0;
	for (const FCell& Cell : Cells) Out += Cell.Digit == Digit;
	return Out;
}

bool FSudoku::IsWon() const
{
	for (int32 i = 0; i < 81; ++i) if (!Cells[i].Digit || Cells[i].Digit != Solution[i]) return false;
	return true;
}

/** "sudoku1 level solution givens written marks", marks as three hex digits per cell. */
FString FSudoku::Save() const
{
	if (!Solution[0]) return FString();
	FString Solved, Givens, Written, Marks;
	for (int32 i = 0; i < 81; ++i)
	{
		const FCell& Cell = Cells[i];
		const TCHAR Digit = Cell.Digit ? TCHAR('0' + Cell.Digit) : TCHAR('.');
		Solved += TCHAR('0' + Solution[i]);
		Givens += Cell.bGiven ? Digit : TCHAR('.');
		Written += Cell.bGiven ? TCHAR('.') : Digit;
		Marks += FString::Printf(TEXT("%03x"), Cell.Marks);
	}
	return FString::Printf(TEXT("sudoku1 %s %s %s %s %s"), LevelNames[int32(CurrentLevel)], *Solved, *Givens, *Written, *Marks);
}

bool FSudoku::Load(const FString& Text)
{
	TArray<FString> Parts;
	Text.TrimStartAndEnd().ParseIntoArray(Parts, TEXT(" "), false);
	if (Parts.Num() != 6 || Parts[0] != TEXT("sudoku1") || Parts[5].Len() != 243) return false;
	int32 NewLevel = 0;
	while (NewLevel < 3 && Parts[1] != LevelNames[NewLevel]) ++NewLevel;
	uint8 Solved[81], Givens[81], Written[81];
	if (NewLevel == 3 || !ReadGrid(Parts[2], Solved) || !ReadGrid(Parts[3], Givens) || !ReadGrid(Parts[4], Written)) return false;

	int32 Rows[9] = {}, Columns[9] = {}, Boxes[9] = {};
	FCell New[81];
	for (int32 i = 0; i < 81; ++i)
	{
		if (!Solved[i] || (Givens[i] && Givens[i] != Solved[i]) || (Givens[i] && Written[i])) return false;
		const int32 Bit = 1 << Solved[i];
		int32& Row = Rows[i / 9]; int32& Column = Columns[i % 9]; int32& Box = Boxes[i / 27 * 3 + i % 9 / 3];
		if ((Row | Column | Box) & Bit) return false;
		Row |= Bit; Column |= Bit; Box |= Bit;

		int32 Marks = 0;
		for (int32 k = 0; k < 3; ++k)
		{
			const TCHAR C = Parts[5][i * 3 + k];
			if (!(C >= '0' && C <= '9') && !(C >= 'a' && C <= 'f')) return false;
			Marks = Marks * 16 + (C <= '9' ? C - '0' : C - 'a' + 10);
		}
		if ((Marks & ~AllMarks) || (Marks && (Givens[i] || Written[i]))) return false;
		New[i] = FCell{uint8(Givens[i] ? Givens[i] : Written[i]), Givens[i] != 0, uint16(Marks)};
	}

	for (int32 i = 0; i < 81; ++i) { Cells[i] = New[i]; Solution[i] = Solved[i]; }
	CurrentLevel = ELevel(NewLevel);
	Past.Reset();
	Future.Reset();
	LastTouched.Reset();
	++Changes;
	return true;
}
