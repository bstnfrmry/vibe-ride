#include "Puzzle/Sudoku.h"

// ---- What the language model is told. All of the wording lives in the next three functions.

FString FSudoku::Briefing() const
{
	return TEXT(R"(You turn speech into tool calls for a Sudoku grid. Each message is one sentence said by the player, transcribed by a machine. Call the tools for what the player asks, in the order said. Never answer with text, never comment, never advise. You cannot see the grid; do not guess what is in it.

Cells: rows A to I, then columns 1 to 9, such as "B6". Digits: 1 to 9.

The player is French and speaks English, sometimes with French words, and the transcript has mistakes. Read it by sound:
- Letters: A = hey, ay. B = be, bee, P, V. C = sea, see, si. D = day, the, dee, T. E = he, ee. F = eff, if. G = jay, gee, J. H = age, ash, each, edge, "H U". I = eye, aye, high.
- Digits: 1 = one, won, un. 2 = to, too, deux. 3 = tree, free, trois. 4 = for, four, quatre. 5 = five, cinq. 6 = six, sex, seeks. 7 = seven, sept. 8 = ate, eight, huit. 9 = nine, nein, neuf.
- So "be six is tree" is B6 = 3, "age 9" is H9, "he 8" is E8, "sea 5" is C5, "day 4" and "the four" are D4.
- A clear letter from A to I stays as written, even if another one sounds close. Rows after I do not exist: such a letter is always one of the above, so "J8" is G8 and "P2" is B2.
- First find the cells. A cell is always two sounds, a row then a column, and the recognizer often writes the row as an ordinary word. Whenever one of the row words above stands right before a number, read both together as a cell, even if the sentence then looks like plain English or half a sentence: "the two is a five" is D2 = 5, "if 6, 1" is F6 = 1, "hey three is 2" is A3 = 2, "each one is not eight" removes 8 from H1, "clear the seven" erases D7.
- "on do", "and do" = undo. "six" before two more numbers may be the row C: "six five one" is C5 = 1. "ride", "right" = write. "arrays", "a race", "eras", "J face", "jiffy face", "he raised", "I raise", "il reste" = erase. "and" before a cell may be "in": "ride 6 and C9" is C9 = 6.
- French: "efface" = erase, "annule" = undo, "non" = no, "plutôt" = rather, "ou" = or, "et" = and, "dans" = in, "enlève" = remove, "peut-être" = maybe. "c'est" = is, and the recognizer may write it as a C stuck to the digit: "B6, C3 ou 5" is B6 = 3 or 5, "I5C9" is I5 = 9.

Which tool:
- One digit for a cell ("B6 is 3", "B6 3", "put 3 in B6"): write.
- Several possible digits, or one that is only possible ("B6 is 3 or 5", "B6 can be 3, 5, 8", "B6 maybe 3"): candidates.
- "also", "add" with a candidate: add_candidates. "not 3", "can't be 3", "remove 3": remove_candidates.
- Empty a cell: erase. Take back an earlier sentence ("undo", "go back", "cancel that"): undo, once for each step asked.
- Another puzzle: new_puzzle.

Rules:
- One sentence may hold several cells and commands: make one call for each cell. "B6 and C6 are 3 or 5" is two calls.
- If the player corrects themselves, keep only the last version: "G8 is 5, no, 6" is only G8 = 6. "B6, no, B7 is 3" is only B7 = 3. Do not use undo for this.
- If a cell or digit is missing or cannot be made out, skip that part and never make one up.
- If it is not a command (talk, a question, thinking aloud, noise), call nothing.)");
}

TArray<FToolSpec> FSudoku::Tools() const
{
	// Structured output knows only part of JSON schema, so limits it may not enforce are said in words and checked again in Apply.
	const FString Cell = TEXT(R"("cell":{"type":"string","pattern":"^[A-I][1-9]$","description":"Row letter A to I, then column 1 to 9, such as B6"})");
	const FString Digit = TEXT(R"({"type":"integer","enum":[1,2,3,4,5,6,7,8,9]})");
	const auto Schema = [](const FString& Properties, const TCHAR* Required)
	{
		return FString::Printf(TEXT(R"({"type":"object","properties":{%s},"required":[%s],"additionalProperties":false})"), *Properties, Required);
	};
	const FString One = Schema(Cell + TEXT(R"(,"digit":)") + Digit, TEXT(R"("cell","digit")"));
	const FString Many = Schema(Cell + TEXT(R"(,"digits":{"type":"array","description":"One or more digits from 1 to 9","items":)") + Digit + TEXT("}"), TEXT(R"("cell","digits")"));
	return {
		{TEXT("write"), TEXT("Write one digit in a cell, replacing what is there."), One},
		{TEXT("candidates"), TEXT("Note exactly these possible digits in a cell, replacing what is there."), Many},
		{TEXT("add_candidates"), TEXT("Add possible digits to those already noted in a cell."), Many},
		{TEXT("remove_candidates"), TEXT("Remove some possible digits from a cell and keep the others."), Many},
		{TEXT("erase"), TEXT("Empty a cell."), Schema(Cell, TEXT(R"("cell")"))},
		{TEXT("undo"), TEXT("Take back the last thing done."), Schema(FString(), TEXT(""))},
		{TEXT("new_puzzle"), TEXT("Start another puzzle."), Schema(TEXT(R"("level":{"type":"string","enum":["easy","medium","hard","same"],"description":"same if the player names no level"})"), TEXT(R"("level")"))},
	};
}

FString FSudoku::SpeechHint() const
{
	return TEXT("B6 is 3. D4 equals 9. Put 7 in A1. C5 can be 1, 2 or 8. Erase G2. H9 is either 4 or 6. Remove 3 from E8. F7 is 5, no, 6. I1 is 2. Undo. New puzzle, medium.");
}

// ---- Carrying out calls

namespace
{
/** FString's own == ignores case. */
bool Is(const FString& Text, const TCHAR* Name) { return Text.Equals(Name, ESearchCase::CaseSensitive); }

/** Only real digits: JSON 3 or "3". The engine's own getters would also turn true or "3 or 5" into a number. */
int32 DigitOf(const TSharedPtr<FJsonValue>& Value)
{
	if (!Value) return 0;
	if (Value->Type == EJson::Number)
	{
		const double Number = Value->AsNumber();
		return Number >= 1 && Number <= 9 && Number == FMath::FloorToDouble(Number) ? int32(Number) : 0;
	}
	if (Value->Type != EJson::String) return 0;
	const FString Text = Value->AsString();
	return Text.Len() == 1 && Text[0] >= '1' && Text[0] <= '9' ? Text[0] - '0' : 0;
}

/** Bits 1-9, or 0 if anything in the list is wrong. */
uint16 DigitsOf(const TSharedPtr<FJsonValue>& Value)
{
	if (!Value || Value->Type != EJson::Array) return 0;
	uint16 Bits = 0;
	for (const TSharedPtr<FJsonValue>& Item : Value->AsArray())
	{
		const int32 Digit = DigitOf(Item);
		if (!Digit) return 0;
		Bits |= 1 << Digit;
	}
	return Bits;
}

int32 CellOf(const TSharedPtr<FJsonValue>& Value)
{
	if (!Value || Value->Type != EJson::String) return INDEX_NONE;
	const FString Text = Value->AsString();
	if (Text.Len() != 2 || Text[1] < '1' || Text[1] > '9') return INDEX_NONE;
	const int32 Row = Text[0] >= 'a' ? Text[0] - 'a' : Text[0] - 'A';
	return Row >= 0 && Row < 9 ? Row * 9 + (Text[1] - '1') : INDEX_NONE;
}

FString Describe(int32 Index, const FSudoku::FCell& Cell, bool bErased)
{
	const FString Name = FSudoku::CellName(Index);
	if (Cell.Digit) return FString::Printf(TEXT("%s = %d"), *Name, Cell.Digit);
	if (!Cell.Marks) return bErased ? TEXT("erased ") + Name : Name + TEXT(" is empty");
	FString Out = Name + TEXT(":");
	for (int32 Digit = 1; Digit <= 9; ++Digit) if (Cell.Marks >> Digit & 1) Out += FString::Printf(TEXT(" %d"), Digit);
	return Out;
}
}

FString FSudoku::Apply(const TArray<FToolCall>& Calls)
{
	const FStep Before = Now();
	const TOptional<ELevel> WantedBefore = WantsNew;
	bool bAskedNew = false;
	int32 Base = Past.Num(); // steps above this one belong to this sentence
	TArray<FString> Done;

	for (const FToolCall& Call : Calls)
	{
		const int32 NumArgs = Call.Args ? Call.Args->Values.Num() : 0;
		const auto Arg = [&](const TCHAR* Name) { return Call.Args ? Call.Args->TryGetField(Name) : TSharedPtr<FJsonValue>(); };

		if (Is(Call.Name, TEXT("undo")))
		{
			if (NumArgs != 0) continue;
			if (bAskedNew) { WantsNew = WantedBefore; bAskedNew = false; }
			else if (!StepBack()) continue;
			Base = FMath::Min(Base, Past.Num());
			Done.Add(TEXT("undone"));
			continue;
		}
		// What follows a request for a new puzzle is not meant for the old grid, and the new one is not there yet.
		if (bAskedNew) continue;
		if (Is(Call.Name, TEXT("new_puzzle")))
		{
			const TSharedPtr<FJsonValue> Value = Arg(TEXT("level"));
			if (NumArgs != 1 || !Value || Value->Type != EJson::String) continue;
			const FString Text = Value->AsString();
			const TCHAR* const Names[] = {TEXT("easy"), TEXT("medium"), TEXT("hard")};
			int32 Wanted = Is(Text, TEXT("same")) ? int32(CurrentLevel) : 0;
			if (!Is(Text, TEXT("same"))) while (Wanted < 3 && !Is(Text, Names[Wanted])) ++Wanted;
			if (Wanted == 3) continue;
			WantsNew = ELevel(Wanted);
			bAskedNew = true;
			Done.Add(FString::Printf(TEXT("new %s puzzle"), Names[Wanted]));
			continue;
		}

		const int32 Index = CellOf(Arg(TEXT("cell")));
		if (Index == INDEX_NONE || !Solution[0]) continue;
		const FCell Old = Cells[Index];
		int32 Digit = 0;
		uint16 Marks = 0;
		if (Is(Call.Name, TEXT("erase")))
		{
			if (NumArgs != 1) continue;
		}
		else if (Is(Call.Name, TEXT("write")))
		{
			Digit = DigitOf(Arg(TEXT("digit")));
			if (NumArgs != 2 || !Digit) continue;
		}
		else
		{
			const uint16 Said = DigitsOf(Arg(TEXT("digits")));
			if (NumArgs != 2 || !Said) continue;
			// A written digit counts as the only candidate, so "also 5" and "not 3" mean something on it too.
			const uint16 There = Old.Digit ? uint16(1 << Old.Digit) : Old.Marks;
			if (Is(Call.Name, TEXT("candidates"))) Marks = Said;
			else if (Is(Call.Name, TEXT("add_candidates"))) Marks = There | Said;
			else if (Is(Call.Name, TEXT("remove_candidates")))
			{
				Marks = There & ~Said;
				if (Marks == There) Digit = Old.Digit;
			}
			else continue;
		}
		if (Old.bGiven) { Done.Add(CellName(Index) + TEXT(" is printed")); continue; }
		Change(Index, Digit, Marks);
		Done.Add(Describe(Index, Cells[Index], Old.Digit || Old.Marks || Is(Call.Name, TEXT("erase"))));
	}

	if (Past.Num() > Base)
	{
		// The first of these holds the grid as it was before the sentence, which makes the sentence one step.
		Past.SetNum(Base + 1, EAllowShrinking::No);
		bool bSame = true;
		for (int32 i = 0; i < 81; ++i) bSame &= Past[Base].Cells[i] == Cells[i];
		if (bSame) Past.Pop(EAllowShrinking::No);
	}
	Settle(Before);
	return FString::Join(Done, TEXT(", "));
}

// ---- Sentences that need no language model

namespace
{
struct FToken
{
	enum EKind { Word, Number, Cell, Comma, Equals } Kind;
	FString Text; // lower case word, or the cell's name
	int32 Digit = 0;
};

int32 SpokenDigit(const FString& Word)
{
	static const TCHAR* const Names[] = {TEXT("one"), TEXT("two"), TEXT("three"), TEXT("four"), TEXT("five"), TEXT("six"), TEXT("seven"), TEXT("eight"), TEXT("nine")};
	if (Word.Len() == 1 && Word[0] >= '1' && Word[0] <= '9') return Word[0] - '0';
	for (int32 i = 0; i < 9; ++i) if (Word == Names[i]) return i + 1;
	return 0;
}

/** False for any character that has no place in a plain command. */
bool Split(const FString& Said, TArray<FToken>& Out)
{
	FString Text = Said.TrimStartAndEnd();
	// One closing mark only: dots trailing off or a question are not commands.
	if (Text.EndsWith(TEXT(".")) || Text.EndsWith(TEXT("!"))) Text.LeftChopInline(1);

	const auto IsLetter = [](TCHAR C) { return (C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z'); };
	const auto IsNumeral = [](TCHAR C) { return C >= '0' && C <= '9'; };
	for (int32 i = 0; i < Text.Len();)
	{
		const TCHAR C = Text[i];
		if (C == ' ') { ++i; continue; }
		if (C == ',') { Out.Add({FToken::Comma}); ++i; continue; }
		if (C == '=') { Out.Add({FToken::Equals}); ++i; continue; }
		const auto Run = [&](int32& At)
		{
			const int32 From = At;
			while (At < Text.Len() && (IsLetter(Text[At]) || IsNumeral(Text[At]))) ++At;
			return Text.Mid(From, At - From);
		};
		const FString Raw = Run(i);
		if (Raw.IsEmpty()) return false;
		const FString Low = Raw.ToLower();
		const bool bRow = Low[0] >= 'a' && Low[0] <= 'i';
		if (bRow && Low.Len() == 2 && Low[1] >= '1' && Low[1] <= '9') { Out.Add({FToken::Cell, Low.ToUpper()}); continue; }
		if (bRow && Low.Len() == 1)
		{
			// "B 6", "B-6", "B six". A lone small "a" may be the article: "erase a 3".
			if (Raw[0] == 'a')
			{
				// "D4 is a 9": after a cell and "is" it can only be the article, as no sentence has a second cell there.
				if (Out.Num() != 2 || Out[0].Kind != FToken::Cell || Out[1].Text != TEXT("is")) return false;
				Out.Add({FToken::Word, Low});
				continue;
			}
			if (i < Text.Len() && Text[i] == '-') ++i;
			else while (i < Text.Len() && Text[i] == ' ') ++i;
			const int32 Column = SpokenDigit(Run(i).ToLower());
			if (!Column) return false;
			Out.Add({FToken::Cell, FString::Printf(TEXT("%s%d"), *Low.ToUpper(), Column)});
			continue;
		}
		if (const int32 Digit = SpokenDigit(Low)) Out.Add({FToken::Number, FString(), Digit});
		else if (IsNumeral(Low[0])) return false;
		else Out.Add({FToken::Word, Low});
	}
	return true;
}

/** Walks the tokens. Every sentence must be used up to its last one, so an extra word anywhere makes it fail. */
struct FReader
{
	const TArray<FToken>& Tokens;
	int32 At = 0;

	bool Is(FToken::EKind Kind) const { return Tokens.IsValidIndex(At) && Tokens[At].Kind == Kind; }
	bool Take(FToken::EKind Kind) { return Is(Kind) && ++At; }
	bool Take(const TCHAR* Word) { return Is(FToken::Word) && Tokens[At].Text == Word && ++At; }
	bool Take(FToken::EKind Kind, FToken& Out)
	{
		if (!Is(Kind)) return false;
		Out = Tokens[At++];
		return true;
	}
	bool AtEnd() const { return At == Tokens.Num(); }
	/** "3 or 5", "3, 5 or 8", "3, 5, or 8". Without a last "or" the sentence was probably cut off. */
	bool Choice(TArray<int32>& Out)
	{
		FToken Digit;
		if (!Take(FToken::Number, Digit)) return false;
		Out.Add(Digit.Digit);
		bool bOr = false;
		while (!AtEnd())
		{
			const bool bComma = Take(FToken::Comma);
			bOr = Take(TEXT("or"));
			if ((!bComma && !bOr) || !Take(FToken::Number, Digit) || Out.Contains(Digit.Digit)) return false;
			Out.Add(Digit.Digit);
		}
		return bOr;
	}
};
}

bool FSudoku::Quick(const FString& Said, TArray<FToolCall>& Out) const
{
	Out.Reset();
	TArray<FToken> Tokens;
	if (!Split(Said, Tokens) || Tokens.IsEmpty()) return false;

	FToken Cell, Digit;
	TArray<int32> Digits;
	FToolCall Call;
	Call.Args = MakeShared<FJsonObject>();
	FReader In{Tokens};
	if (In.Take(TEXT("undo")))
	{
		In.Take(TEXT("that"));
		Call.Name = TEXT("undo");
	}
	else if (In.Take(TEXT("erase")) || In.Take(TEXT("clear")))
	{
		if (!In.Take(FToken::Cell, Cell)) return false;
		Call.Name = TEXT("erase");
	}
	else if (In.Take(TEXT("put")))
	{
		if (!In.Take(FToken::Number, Digit) || !In.Take(TEXT("in")) || !In.Take(FToken::Cell, Cell)) return false;
		Call.Name = TEXT("write");
	}
	else if (In.Take(TEXT("remove")))
	{
		if (!In.Take(FToken::Number, Digit) || !In.Take(TEXT("from")) || !In.Take(FToken::Cell, Cell)) return false;
		Digits.Add(Digit.Digit);
		Call.Name = TEXT("remove_candidates");
	}
	else if (In.Take(FToken::Cell, Cell))
	{
		const bool bIs = In.Take(TEXT("is"));
		FReader Ahead = In;
		if (bIs && Ahead.Choice(Digits) && Ahead.AtEnd())
		{
			In.At = Ahead.At;
			Call.Name = TEXT("candidates");
		}
		else if (Digits.Reset(); bIs ? In.Take(TEXT("either")) : In.Take(TEXT("can")))
		{
			if ((!bIs && !In.Take(TEXT("be"))) || !In.Choice(Digits)) return false;
			Call.Name = TEXT("candidates");
		}
		else
		{
			if (bIs) { if (!In.Take(TEXT("a"))) In.Take(TEXT("an")); }
			else if (!In.Take(TEXT("equals")) && !In.Take(FToken::Equals)) In.Take(FToken::Comma);
			if (!In.Take(FToken::Number, Digit)) return false;
			Call.Name = TEXT("write");
		}
	}
	else return false;
	if (!In.AtEnd()) return false;

	if (!Cell.Text.IsEmpty()) Call.Args->SetStringField(TEXT("cell"), Cell.Text);
	if (Is(Call.Name, TEXT("write"))) Call.Args->SetNumberField(TEXT("digit"), Digit.Digit);
	if (Digits.Num() > 0)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (int32 Value : Digits) Values.Add(MakeShared<FJsonValueNumber>(Value));
		Call.Args->SetArrayField(TEXT("digits"), Values);
	}
	Out.Add(MoveTemp(Call));
	return true;
}
