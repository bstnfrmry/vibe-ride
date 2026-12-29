#include "Puzzle/SpokenDigits.h"
#include "Internationalization/Regex.h"
#include "Puzzle/Sudoku.h"

namespace
{
#define PIECE(Word) "\xe2\x96\x81" Word // the model's vocabulary marks the start of a word like this
// Small letters only: just some of the digits have a piece with a capital, and those would win too often.
const char* const Names[] = {PIECE("one"), PIECE("two"), PIECE("three"), PIECE("four"), PIECE("five"), PIECE("six"), PIECE("seven"), PIECE("eight"), PIECE("nine")};
const char* const Numerals[] = {PIECE("1"), PIECE("2"), PIECE("3"), PIECE("4"), PIECE("5"), PIECE("6"), PIECE("7"), PIECE("8"), PIECE("9")};
const char* const Maybe = PIECE("maybe");
const char* const Not = PIECE("not");
const char* const Can = PIECE("can");
const char* const Be = PIECE("be");
const char* const Or = PIECE("or");
const char* const No = PIECE("no");
const char* const Comma = ",";
const char* const Dot = ".";
#undef PIECE

bool Same(const char* A, const char* B) { return FCStringAnsi::Strcmp(A, B) == 0; }

int32 DigitOfPiece(const char* Piece)
{
	for (int32 i = 0; i < 9; ++i) if (Same(Piece, Names[i]) || Same(Piece, Numerals[i])) return i + 1;
	return 0;
}
}

int32 SpokenDigits::Next(const char* const* Written, int32 NumWritten, const char** Allowed, int32 Room, bool& bMayEnd)
{
	int32 Num = 0;
	const auto Allow = [&](const char* Piece) { if (Num < Room) Allowed[Num++] = Piece; };
	// A digit comes once, or twice around a "no". This also ends every sentence, however long the noise.
	uint32 Used = 0;
	int32 Corrections = 0;
	for (int32 i = 0; i < NumWritten; ++i)
	{
		if (Same(Written[i], No)) { Used = 0; ++Corrections; }
		else if (const int32 Digit = DigitOfPiece(Written[i])) Used |= 1 << Digit;
	}
	const auto AllowDigits = [&]
	{
		for (int32 i = 0; i < 9; ++i) if (!(Used >> (i + 1) & 1)) { Allow(Names[i]); Allow(Numerals[i]); }
	};

	const char* const Last = NumWritten ? Written[NumWritten - 1] : "";
	bMayEnd = false;
	if (!NumWritten) { AllowDigits(); Allow(Maybe); Allow(Not); Allow(Can); }
	else if (Same(Last, Dot)) bMayEnd = true;
	else if (Same(Last, Can)) Allow(Be);
	else
	{
		AllowDigits();
		const bool bDigit = DigitOfPiece(Last) != 0, bComma = Same(Last, Comma);
		if (bDigit || bComma)
		{
			bMayEnd = true;
			if (Used != 0x3FE) Allow(Or);
			Allow(Dot);
			if (Corrections < 2) Allow(No);
			if (bDigit) Allow(Comma);
		}
	}
	return Num;
}

bool SpokenDigits::Read(const FString& Words, int32 Cell, FToolCall& Out)
{
	static const TCHAR* const Spelled[] = {TEXT("one"), TEXT("two"), TEXT("three"), TEXT("four"), TEXT("five"), TEXT("six"), TEXT("seven"), TEXT("eight"), TEXT("nine")};
	if (Cell < 0 || Cell > 80) return false;
	TArray<FString> Parts;
	const TCHAR* const Between[] = {TEXT(" "), TEXT(","), TEXT(".")};
	Words.ToLower().ParseIntoArray(Parts, Between, UE_ARRAY_COUNT(Between));

	TArray<int32> Digits;
	bool bNot = false, bMaybe = false, bCorrected = false;
	for (int32 i = 0; i < Parts.Num(); ++i)
	{
		const FString& Part = Parts[i];
		int32 Digit = Part.Len() == 1 && Part[0] >= '1' && Part[0] <= '9' ? Part[0] - '0' : 0;
		for (int32 k = 0; k < 9 && !Digit; ++k) if (Part == Spelled[k]) Digit = k + 1;
		if (Digit) { if (bCorrected) Digits.Reset(); bCorrected = false; Digits.AddUnique(Digit); }
		else if (Part == TEXT("no") && Digits.Num()) bCorrected = true; // "five, no, six"
		else if (Part == TEXT("not") && i == 0) bNot = true;
		else if (Part == TEXT("maybe") && i == 0) bMaybe = true;
		else if (Part == TEXT("can") && i == 0 && Parts.IsValidIndex(1) && Parts[1] == TEXT("be")) { bMaybe = true; ++i; }
		else if (Part != TEXT("or") || !Digits.Num()) return false;
	}
	if (Digits.IsEmpty()) return false;

	Out.Args = MakeShared<FJsonObject>();
	Out.Args->SetStringField(TEXT("cell"), FSudoku::CellName(Cell));
	if (Digits.Num() == 1 && !bNot && !bMaybe)
	{
		Out.Name = TEXT("write");
		Out.Args->SetNumberField(TEXT("digit"), Digits[0]);
		return true;
	}
	Out.Name = bNot ? TEXT("remove_candidates") : TEXT("candidates");
	TArray<TSharedPtr<FJsonValue>> Values;
	for (const int32 Digit : Digits) Values.Add(MakeShared<FJsonValueNumber>(Digit));
	Out.Args->SetArrayField(TEXT("digits"), Values);
	return true;
}

FString SpokenDigits::WithoutFillers(const FString& Words)
{
	static const TSet<FString> Fillers = {TEXT("the"), TEXT("a"), TEXT("an"), TEXT("it"), TEXT("is"), TEXT("its"), TEXT("it's"), TEXT("he's"), TEXT("this"), TEXT("that's"), TEXT("so"), TEXT("okay"), TEXT("ok"), TEXT("uh"), TEXT("um"), TEXT("and"), TEXT("either")};
	TArray<FString> Parts;
	const TCHAR* const Between[] = {TEXT(" "), TEXT(","), TEXT("."), TEXT("?"), TEXT("!")};
	Words.ToLower().ParseIntoArray(Parts, Between, UE_ARRAY_COUNT(Between));
	Parts.RemoveAll([](const FString& Part) { return Fillers.Contains(Part); });
	return FString::Join(Parts, TEXT(" "));
}

bool SpokenDigits::NamesCell(const FString& Words)
{
	const FRegexPattern Pattern(TEXT("\\b[A-I][ -]?(?:[1-9]|one|two|three|four|five|six|seven|eight|nine)\\b.*\\b(?:[1-9]|one|two|three|four|five|six|seven|eight|nine)\\b"));
	return FRegexMatcher(Pattern, Words).FindNext();
}
