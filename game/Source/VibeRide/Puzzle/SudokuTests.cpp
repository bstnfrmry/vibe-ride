#include "CoreMinimal.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Puzzle/SpokenDigits.h"
#include "Puzzle/Sudoku.h"
#include "Puzzle/SudokuMaker.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#define PUZZLE_TEST(Class, Name) IMPLEMENT_SIMPLE_AUTOMATION_TEST(Class, "VibeRide.Puzzle." Name, EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::ProductFilter)

namespace
{
FToolCall Call(const TCHAR* Name, const TCHAR* Json = TEXT("{}"))
{
	FToolCall Out{Name};
	FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Out.Args);
	return Out;
}

/** A started easy puzzle, with the names of a few cells to play in. */
struct FTable
{
	FSudoku::FPuzzle Puzzle = FSudoku::Make(ELevel::Easy, 7);
	FSudoku Game;
	TArray<int32> Free;
	int32 Given = INDEX_NONE;
	FTable()
	{
		Game.Start(Puzzle, ELevel::Easy);
		for (int32 i = 0; i < 81; ++i) if (Puzzle.Givens[i]) Given = i; else Free.Add(i);
	}
	/** $0, $1, $2 are free cells, $P a printed one. */
	FString Fill(FString Text) const
	{
		for (int32 i = 0; i < 3; ++i) Text.ReplaceInline(*FString::Printf(TEXT("$%d"), i), *FSudoku::CellName(Free[i]));
		return Text.Replace(TEXT("$P"), *FSudoku::CellName(Given));
	}
	FToolCall Say(const TCHAR* Name, const TCHAR* Json = TEXT("{}")) const { return Call(Name, *Fill(Json)); }
	const FSudoku::FCell& Cell(int32 i) const { return Game.At(Free[i]); }
};
}

PUZZLE_TEST(FPuzzleMakeTest, "Make")
bool FPuzzleMakeTest::RunTest(const FString&)
{
	const TCHAR* const Names[] = {TEXT("easy"), TEXT("medium"), TEXT("hard")};
	const SudokuMaker::ENeeds Wanted[] = {SudokuMaker::ENeeds::Boxes, SudokuMaker::ENeeds::Pairs, SudokuMaker::ENeeds::Triples};
	for (int32 Level = 0; Level < 3; ++Level)
	{
		TArray<double> Times;
		TArray<int32> Clues;
		for (int32 Seed = 0; Seed < 200; ++Seed)
		{
			const double From = FPlatformTime::Seconds();
			const FSudoku::FPuzzle Puzzle = FSudoku::Make(ELevel(Level), Seed);
			Times.Add((FPlatformTime::Seconds() - From) * 1000);
			int32 Num = 0;
			bool bFits = true, bSymmetric = true;
			for (int32 i = 0; i < 81; ++i)
			{
				Num += Puzzle.Givens[i] != 0;
				bFits &= !Puzzle.Givens[i] || Puzzle.Givens[i] == Puzzle.Solution[i];
				bSymmetric &= (Puzzle.Givens[i] != 0) == (Puzzle.Givens[80 - i] != 0);
			}
			Clues.Add(Num);
			const FString Which = FString::Printf(TEXT("%s %d"), Names[Level], Seed);
			TestTrue(Which + TEXT(" givens fit"), bFits);
			TestTrue(Which + TEXT(" symmetric"), bSymmetric);
			TestEqual(Which + TEXT(" solutions"), SudokuMaker::CountSolutions(Puzzle.Givens, 2), 1);
			TestTrue(Which + TEXT(" difficulty"), SudokuMaker::Grade(Puzzle.Givens) == Wanted[Level]);
			TestEqual(Which + TEXT(" solution is valid"), SudokuMaker::CountSolutions(Puzzle.Solution, 2), 1);
		}
		Times.Sort();
		Clues.Sort();
		AddInfo(FString::Printf(TEXT("%s: median %.1f ms, 95%% %.1f ms, worst %.1f ms; clues %d-%d, median %d"), Names[Level], Times[100], Times[190], Times[199], Clues[0], Clues[199], Clues[100]));
		TestTrue(TEXT("Fast enough"), Times[100] < 500);
	}
	for (int32 Seed : {0, -1, MIN_int32, MAX_int32})
	{
		const FSudoku::FPuzzle A = FSudoku::Make(ELevel::Medium, Seed), B = FSudoku::Make(ELevel::Medium, Seed), C = FSudoku::Make(ELevel::Medium, Seed ^ 1);
		TestTrue(TEXT("Same seed, same puzzle"), FMemory::Memcmp(&A, &B, sizeof(A)) == 0);
		TestTrue(TEXT("Other seed, other puzzle"), FMemory::Memcmp(&A, &C, sizeof(A)) != 0);
	}
	return true;
}

PUZZLE_TEST(FPuzzlePlayTest, "Play")
bool FPuzzlePlayTest::RunTest(const FString&)
{
	FSudoku Blank;
	TestFalse(TEXT("Nothing is won before the start"), Blank.IsWon());
	TestFalse(TEXT("Nothing to undo"), Blank.Undo());

	FTable T;
	FSudoku& G = T.Game;
	const int32 Cell = T.Free[0];
	TestFalse(TEXT("The first start is not undone"), G.Undo());

	G.ToggleMark(Cell, 3);
	G.ToggleMark(Cell, 5);
	TestEqual(TEXT("Marks"), int32(G.At(Cell).Marks), 1 << 3 | 1 << 5);
	G.Write(Cell, 9);
	TestTrue(TEXT("A digit covers marks"), G.At(Cell).Digit == 9 && G.At(Cell).Marks == 0);
	TestTrue(TEXT("Touched"), G.Touched() == TArray<int32>{Cell});
	G.Undo();
	TestEqual(TEXT("Undo brings marks back"), int32(G.At(Cell).Marks), 1 << 3 | 1 << 5);
	G.ToggleMark(Cell, 5);
	TestEqual(TEXT("Mark off"), int32(G.At(Cell).Marks), 1 << 3);
	G.Write(Cell, 4);
	G.ToggleMark(Cell, 6);
	TestTrue(TEXT("Doubt keeps the digit as a candidate"), G.At(Cell).Digit == 0 && G.At(Cell).Marks == (1 << 4 | 1 << 6));
	G.Erase(Cell);
	TestTrue(TEXT("Erased"), G.At(Cell).Digit == 0 && G.At(Cell).Marks == 0);

	const int32 Version = G.Version();
	const FString Saved = G.Save();
	G.Erase(Cell);
	G.Write(T.Given, 1); G.Write(T.Given, 2); G.ToggleMark(T.Given, 1); G.Erase(T.Given);
	G.Write(-1, 1); G.Write(81, 1); G.Write(Cell, 0); G.Write(Cell, 10); G.ToggleMark(Cell, 0); G.Erase(81);
	TestEqual(TEXT("None of this does anything"), G.Save(), Saved);
	TestEqual(TEXT("Nor counts as a change"), G.Version(), Version);
	G.Undo();
	TestEqual(TEXT("Nor leaves a step"), int32(G.At(Cell).Marks), 1 << 4 | 1 << 6);

	// Marks elsewhere stay, whatever is written.
	G.ToggleMark(T.Free[1], 8);
	G.Write(T.Free[0], 8);
	TestEqual(TEXT("No cleaning"), int32(G.At(T.Free[1]).Marks), 1 << 8);

	const FString Middle = G.Save();
	G.Start(FSudoku::Make(ELevel::Hard, 1), ELevel::Hard);
	TestTrue(TEXT("Started"), G.Level() == ELevel::Hard && G.Touched().IsEmpty());
	G.Undo();
	TestEqual(TEXT("A new puzzle can be undone"), G.Save(), Middle);

	for (int32 i : T.Free) G.Write(i, T.Puzzle.Solution[i] % 9 + 1);
	TestFalse(TEXT("Full but wrong"), G.IsWon());
	for (int32 i : T.Free) { TestFalse(TEXT("Not yet"), G.IsWon()); G.Write(i, T.Puzzle.Solution[i]); }
	TestTrue(TEXT("Won"), G.IsWon());
	G.Undo();
	TestFalse(TEXT("Not any more"), G.IsWon());

	for (int32 i = 0; i < 3000; ++i) G.Write(Cell, i % 9 + 1);
	int32 Steps = 0;
	while (G.Undo()) ++Steps;
	TestEqual(TEXT("History is capped"), Steps, 1000);
	return true;
}

PUZZLE_TEST(FPuzzleApplyTest, "Apply")
bool FPuzzleApplyTest::RunTest(const FString&)
{
	FTable T;
	FSudoku& G = T.Game;
	const FString Empty = G.Save();
	const auto Did = [&](const TCHAR* What, const TArray<FToolCall>& Calls, const TCHAR* Words) { TestEqual(What, G.Apply(Calls), T.Fill(Words)); };

	Did(TEXT("One sentence"), {T.Say(TEXT("candidates"), TEXT(R"({"cell":"$0","digits":[5,"3",3]})")), T.Say(TEXT("write"), TEXT(R"({"cell":"$1","digit":"9"})")), T.Say(TEXT("write"), TEXT(R"({"cell":"$P","digit":9})"))},
		TEXT("$0: 3 5, $1 = 9, $P is printed"));
	TestEqual(TEXT("Two touched"), G.Touched().Num(), 2);
	TestTrue(TEXT("Undo"), G.Undo());
	TestEqual(TEXT("One step"), G.Save(), Empty);
	TestFalse(TEXT("Only one"), G.Undo());

	const FToolCall Three = T.Say(TEXT("write"), TEXT(R"({"cell":"$0","digit":3})")), Seven = T.Say(TEXT("write"), TEXT(R"({"cell":"$1","digit":7})"));
	const FToolCall Undo = Call(TEXT("undo")), Wipe = T.Say(TEXT("erase"), TEXT(R"({"cell":"$0"})"));
	Did(TEXT("Write"), {Three}, TEXT("$0 = 3"));
	const FString WithThree = G.Save();
	const int32 Version = G.Version();
	Did(TEXT("Same again still answers"), {Three}, TEXT("$0 = 3"));
	TestEqual(TEXT("But nothing changed"), G.Version(), Version);
	Did(TEXT("Undo then write"), {Undo, Seven}, TEXT("undone, $1 = 7"));
	TestTrue(TEXT("In that order"), T.Cell(0).Digit == 0 && T.Cell(1).Digit == 7);
	G.Undo();
	TestEqual(TEXT("The write was one step, the no-op none"), G.Save(), Empty);
	TestFalse(TEXT("Nothing left"), G.Undo());
	Did(TEXT("Nothing to undo"), {Undo}, TEXT(""));

	Did(TEXT("Undo after a change takes back that change"), {Three, Seven, Undo}, TEXT("$0 = 3, $1 = 7, undone"));
	TestEqual(TEXT("Only the last"), G.Save(), WithThree);
	Did(TEXT("Back and forth"), {Seven, Undo}, TEXT("$1 = 7, undone"));
	Did(TEXT("Undo twice"), {Undo, Undo}, TEXT("undone"));
	TestEqual(TEXT("All back"), G.Save(), Empty);
	Did(TEXT("Net nothing"), {Three, Wipe}, TEXT("$0 = 3, erased $0"));
	TestFalse(TEXT("Leaves no step"), G.Undo());

	const FToolCall Add = T.Say(TEXT("add_candidates"), TEXT(R"({"cell":"$0","digits":[5]})")), Take = T.Say(TEXT("remove_candidates"), TEXT(R"({"cell":"$0","digits":[3]})"));
	Did(TEXT("Add"), {Add}, TEXT("$0: 5"));
	Did(TEXT("Remove what is not there"), {Take}, TEXT("$0: 5"));
	Did(TEXT("Digit, then a doubt"), {Three, Add}, TEXT("$0 = 3, $0: 3 5"));
	Did(TEXT("Remove"), {Take}, TEXT("$0: 5"));
	Did(TEXT("Remove a written digit"), {Three, Take}, TEXT("$0 = 3, erased $0"));
	Did(TEXT("Another digit stays"), {T.Say(TEXT("write"), TEXT(R"({"cell":"$0","digit":8})")), Take}, TEXT("$0 = 8, $0 = 8"));
	Did(TEXT("Candidates replace a digit"), {T.Say(TEXT("candidates"), TEXT(R"({"cell":"$0","digits":[1,2]})"))}, TEXT("$0: 1 2"));
	TestEqual(TEXT("Never both"), int32(T.Cell(0).Digit), 0);

	const FString Middle = G.Save();
	Did(TEXT("New puzzle"), {Call(TEXT("new_puzzle"), TEXT(R"({"level":"hard"})")), Seven}, TEXT("new hard puzzle"));
	TestTrue(TEXT("Wanted"), G.WantsNew == ELevel::Hard);
	TestEqual(TEXT("The grid waits"), G.Save(), Middle);
	G.WantsNew.Reset();
	Did(TEXT("Same level"), {Call(TEXT("new_puzzle"), TEXT(R"({"level":"same"})"))}, TEXT("new easy puzzle"));
	G.WantsNew.Reset();
	Did(TEXT("Never mind"), {Call(TEXT("new_puzzle"), TEXT(R"({"level":"hard"})")), Undo}, TEXT("new hard puzzle, undone"));
	TestFalse(TEXT("Not wanted"), G.WantsNew.IsSet());
	TestEqual(TEXT("Undo did not reach the grid"), G.Save(), Middle);

	TArray<FToolCall> Bad = {Call(TEXT("")), Call(TEXT("solve")), Call(TEXT("UNDO")), Call(TEXT("new_puzzle"), TEXT(R"({"level":"HARD"})")), T.Say(TEXT("Write"), TEXT(R"({"cell":"$0","digit":3})"))};
	for (const TCHAR* Digit : {TEXT("0"), TEXT("10"), TEXT("-3"), TEXT("3.5"), TEXT("1e99"), TEXT("true"), TEXT("null"), TEXT("[3]"), TEXT("{}"), TEXT("\"\""), TEXT("\"0\""), TEXT("\"3.0\""), TEXT("\"35\""), TEXT("\" 3\""), TEXT("\"three\"")})
	{
		Bad.Add(Call(TEXT("write"), *FString::Printf(TEXT(R"({"cell":"%s","digit":%s})"), *T.Fill(TEXT("$0")), Digit)));
		for (const TCHAR* Tool : {TEXT("candidates"), TEXT("add_candidates"), TEXT("remove_candidates")})
			Bad.Add(Call(Tool, *FString::Printf(TEXT(R"({"cell":"%s","digits":[1,%s]})"), *T.Fill(TEXT("$0")), Digit)));
	}
	for (const TCHAR* Cell : {TEXT("\"\""), TEXT("\"B\""), TEXT("\"J1\""), TEXT("\"A0\""), TEXT("\"B63\""), TEXT("\"6B\""), TEXT("\"[1\""), TEXT("\"@1\""), TEXT("12"), TEXT("null"), TEXT("[\"B6\"]"), TEXT("true")})
	{
		Bad.Add(Call(TEXT("write"), *FString::Printf(TEXT(R"({"cell":%s,"digit":3})"), Cell)));
		Bad.Add(Call(TEXT("erase"), *FString::Printf(TEXT(R"({"cell":%s})"), Cell)));
	}
	for (const TCHAR* Json : {TEXT("{}"), TEXT(R"({"cell":"$0"})"), TEXT(R"({"digit":3})"), TEXT(R"({"cell":"$0","digit":3,"sure":true})"), TEXT(R"({"cell":"$0","digits":[3]})")}) Bad.Add(T.Say(TEXT("write"), Json));
	for (const TCHAR* Json : {TEXT("{}"), TEXT(R"({"cell":"$0","digits":[]})"), TEXT(R"({"cell":"$0","digits":3})"), TEXT(R"({"cell":"$0","digits":"35"})")}) Bad.Add(T.Say(TEXT("candidates"), Json));
	for (const TCHAR* Json : {TEXT("{}"), TEXT(R"({"level":"extreme"})"), TEXT(R"({"level":1})"), TEXT(R"({"level":null})")}) Bad.Add(Call(TEXT("new_puzzle"), Json));
	for (const TCHAR* Tool : {TEXT("write"), TEXT("candidates"), TEXT("erase"), TEXT("new_puzzle")}) Bad.Add(FToolCall{Tool});
	for (const FToolCall& One : Bad) TestEqual(TEXT("Bad call ") + One.Name, G.Apply({One}), FString());
	TestEqual(TEXT("Bad calls change nothing"), G.Save(), Middle);
	TestFalse(TEXT("Nor ask for a puzzle"), G.WantsNew.IsSet());
	Did(TEXT("Undo needs no arguments at all"), {FToolCall{TEXT("undo")}}, TEXT("undone"));

	// Right and wrong digits must read alike.
	const int32 Right = T.Puzzle.Solution[T.Free[2]], Wrong = Right % 9 + 1;
	for (int32 Digit : {Right, Wrong})
		TestEqual(TEXT("No hint"), G.Apply({Call(TEXT("write"), *FString::Printf(TEXT(R"({"cell":"%s","digit":%d})"), *T.Fill(TEXT("$2")), Digit))}), FString::Printf(TEXT("%s = %d"), *T.Fill(TEXT("$2")), Digit));

	FSudoku Blank;
	TestEqual(TEXT("No puzzle, no writing"), Blank.Apply({Three}), FString());
	return true;
}

PUZZLE_TEST(FPuzzleQuickTest, "Quick")
bool FPuzzleQuickTest::RunTest(const FString&)
{
	const FSudoku G;
	const auto Read = [&](const FString& Said) -> FString
	{
		TArray<FToolCall> Calls = {Call(TEXT("leftover"))};
		if (!G.Quick(Said, Calls)) return Calls.IsEmpty() ? TEXT("no") : TEXT("no, but calls were left");
		if (Calls.Num() != 1) return TEXT("not one call");
		FString Out = Calls[0].Name, Text;
		if (Calls[0].Args->TryGetStringField(TEXT("cell"), Text)) Out += TEXT(" ") + Text;
		int32 Digit = 0;
		if (Calls[0].Args->TryGetNumberField(TEXT("digit"), Digit)) Out += FString::Printf(TEXT(" %d"), Digit);
		const TArray<TSharedPtr<FJsonValue>>* Digits = nullptr;
		if (Calls[0].Args->TryGetArrayField(TEXT("digits"), Digits)) for (const auto& One : *Digits) Out += FString::Printf(TEXT(" %d"), int32(One->AsNumber()));
		return Out;
	};
	const TPair<const TCHAR*, const TCHAR*> Good[] = {
		{TEXT("B6 is 3"), TEXT("write B6 3")}, {TEXT(" b6 IS three. "), TEXT("write B6 3")}, {TEXT("B6 3"), TEXT("write B6 3")}, {TEXT("B6, 3."), TEXT("write B6 3")},
		{TEXT("B 6 is 3!"), TEXT("write B6 3")}, {TEXT("B-6 is 3"), TEXT("write B6 3")}, {TEXT("b six is three"), TEXT("write B6 3")}, {TEXT("b 6 3"), TEXT("write B6 3")},
		{TEXT("D4 equals 9"), TEXT("write D4 9")}, {TEXT("D4 = 9"), TEXT("write D4 9")}, {TEXT("D4=9"), TEXT("write D4 9")}, {TEXT("A 3 is 5"), TEXT("write A3 5")}, {TEXT("I9 is one"), TEXT("write I9 1")},
		{TEXT("put 7 in A1"), TEXT("write A1 7")}, {TEXT("Put seven in A-1."), TEXT("write A1 7")},
		{TEXT("B6 is either 3 or 5"), TEXT("candidates B6 3 5")}, {TEXT("B6 is 3 or 5."), TEXT("candidates B6 3 5")}, {TEXT("B6 is 3, 5 or 8"), TEXT("candidates B6 3 5 8")}, {TEXT("B6 can be 3, 5 or 8"), TEXT("candidates B6 3 5 8")}, {TEXT("B6 can be 3, 5, or 8."), TEXT("candidates B6 3 5 8")}, {TEXT("B6 can be 3 or 5 or 8"), TEXT("candidates B6 3 5 8")},
		{TEXT("erase G2"), TEXT("erase G2")}, {TEXT("Clear G 2."), TEXT("erase G2")}, {TEXT("undo"), TEXT("undo")}, {TEXT("Undo that."), TEXT("undo")},
		{TEXT("Remove 3 from B6"), TEXT("remove_candidates B6 3")}};
	// FString compares without case, so this one is easy to break.
	TestEqual(TEXT("A capital A is a row"), Read(TEXT("Erase A 3")), FString(TEXT("erase A3")));
	for (const auto& [Said, Meant] : Good) TestEqual(Said, Read(Said), FString(Meant));

	for (const TCHAR* Said : {
		TEXT(""), TEXT(" "), TEXT("."), TEXT(","), TEXT("B6"), TEXT("3"), TEXT("B6 is"), TEXT("is 3"), TEXT("hello"), TEXT("thank you."),
		TEXT("G8 is 5, no, 6"), TEXT("G8 is 5 no 6"), TEXT("G8 is 5. No, 6."), TEXT("no B6 is 3"), TEXT("B6 is 3 sorry"), TEXT("B6 is 3, wait"), TEXT("B6 no B7 is 3"), TEXT("B6 is not 3"), TEXT("B6 isn't 3"), TEXT("B6 can't be 3 or 5"), TEXT("B6 can not be 3 or 5"),
		TEXT("B6 is 3 or"), TEXT("B6 is a 3 or 5"), TEXT("B6 is 3 or 5 no 6"), TEXT("B6 3 5"), TEXT("B6 is 3 5"), TEXT("B6, 3, 5"), TEXT("B6 is 3, 5"), TEXT("B6 is 35"), TEXT("B6 35"), TEXT("B63"), TEXT("B 63"), TEXT("B6 is 3.5"), TEXT("B6 is 3-5"), TEXT("B6-3"), TEXT("B 6-3"), TEXT("B - 6 is 3"), TEXT("B6is3"),
		TEXT("B6 is 0"), TEXT("B6 is ten"), TEXT("B6 is 10"), TEXT("B0 is 3"), TEXT("J6 is 3"), TEXT("B10 is 3"), TEXT("6B is 3"), TEXT("63"), TEXT("6 3"),
		TEXT("B6 is 3?"), TEXT("B6 is 3..."), TEXT("B6 is 3.."), TEXT("is B6 3?"), TEXT("is B6 3"), TEXT("B6 is 3 and C4 is 5"), TEXT("B6 is 3, C4 is 5"), TEXT("B6 is 3. C4 is 5."), TEXT("B6 is C4"), TEXT("B6 C4 3"),
		TEXT("maybe B6 is 3"), TEXT("B6 is maybe 3"), TEXT("B6 is 3 too"), TEXT("B6 is also 3"), TEXT("I think B6 is 3"), TEXT("so B6 is 3"), TEXT("B6 is is 3"), TEXT("B6 is equals 3"), TEXT("B6 is = 3"), TEXT("B6 is, 3"),
		TEXT("B6 can be 3"), TEXT("B6 can be 3, 5"), TEXT("B6 can be 3 5 or 8"), TEXT("B6 can be 3 or"), TEXT("B6 can be 3 or 5, 8"), TEXT("B6 can be 3 or 3"), TEXT("B6 can be 3 or 5 or"), TEXT("B6 can be 3,, 5 or 8"), TEXT("B6 can be either 3 or 5"), TEXT("B6 is either 3"), TEXT("B6 is either 3 and 5"), TEXT("B6 can 3 or 5"), TEXT("B6 either 3 or 5"), TEXT("B6 can be 3 or 5 no 6"),
		TEXT("be six is 3"), TEXT("sea 5 is 3"), TEXT("he 8 is 3"), TEXT("the four is 3"), TEXT("age 9 is 1"), TEXT("B6 is tree"), TEXT("B6 is for"), TEXT("B6 to 3"), TEXT("B for is 3"),
		TEXT("erase"), TEXT("erase 3"), TEXT("erase a 3"), TEXT("clear a six"), TEXT("erase G2 and G3"), TEXT("erase G2 G3"), TEXT("erase 3 from G2"), TEXT("erase everything"), TEXT("clear"), TEXT("don't erase G2"), TEXT("erase G2 no"),
		TEXT("undo undo"), TEXT("undo that undo"), TEXT("undo B6"), TEXT("undo twice"), TEXT("don't undo"), TEXT("undo that please"), TEXT("undo, B6 is 3"), TEXT("undo it all"), TEXT("undue"),
		TEXT("put 7 in"), TEXT("put 7"), TEXT("put A1 in 7"), TEXT("put a 7 in A1"), TEXT("put 7 in A1 and B2"), TEXT("put 7 and 8 in A1"), TEXT("put 7 on A1"), TEXT("remove 3"), TEXT("remove B6"), TEXT("remove 3 from"), TEXT("remove 3 or 5 from B6"), TEXT("remove A3 from B6"), TEXT("remove 3 from B6 no 5"),
		TEXT("a 3 is 5"), TEXT("I am 3"), TEXT("I 3"), TEXT("B6 est 3"), TEXT("B6 is 3 non 5"), TEXT("efface B6"), TEXT("B6\u00A0is\u00A03\u00E9"), TEXT("B6 is \u0663"), TEXT("new puzzle"), TEXT("B6; 3"), TEXT("B6 is 3,"), TEXT("=3"), TEXT("B6 =")})
		TestEqual(FString::Printf(TEXT("Not quick: \"%s\""), Said), Read(Said), FString(TEXT("no")));

	// What it reads must also be what gets done.
	FTable T;
	for (const auto& [Said, Done] : {TPair<const TCHAR*, const TCHAR*>{TEXT("$0 is 3"), TEXT("$0 = 3")}, {TEXT("$0 can be 5, 3 or 8"), TEXT("$0: 3 5 8")}, {TEXT("remove 5 from $0"), TEXT("$0: 3 8")}, {TEXT("erase $0"), TEXT("erased $0")}, {TEXT("undo"), TEXT("undone")}, {TEXT("$P is 4"), TEXT("$P is printed")}})
	{
		TArray<FToolCall> Calls;
		TestTrue(Said, T.Game.Quick(T.Fill(Said), Calls));
		TestEqual(Said, T.Game.Apply(Calls), T.Fill(Done));
	}
	return true;
}

PUZZLE_TEST(FPuzzleWordsTest, "Words")
bool FPuzzleWordsTest::RunTest(const FString&)
{
	const FSudoku G;
	TArray<FString> Names;
	for (const FToolSpec& Tool : G.Tools())
	{
		Names.Add(Tool.Name);
		TSharedPtr<FJsonObject> Schema;
		if (!TestTrue(Tool.Name + TEXT(" schema is JSON"), FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Tool.Schema), Schema) && Schema)) continue;
		TestEqual(TEXT("Type"), Schema->GetStringField(TEXT("type")), FString(TEXT("object")));
		bool bMore = true;
		TestTrue(TEXT("Closed"), Schema->TryGetBoolField(TEXT("additionalProperties"), bMore) && !bMore);
		const TSharedPtr<FJsonObject> Properties = Schema->GetObjectField(TEXT("properties"));
		const TArray<TSharedPtr<FJsonValue>> Required = Schema->GetArrayField(TEXT("required"));
		TestEqual(TEXT("All required"), Required.Num(), int32(Properties->Values.Num()));
		for (const auto& Name : Required) TestTrue(TEXT("Required exists"), Properties->HasField(Name->AsString()));
		TestTrue(TEXT("The briefing names it"), G.Briefing().Contains(Tool.Name));
	}
	TestEqual(TEXT("Tools"), FString::Join(Names, TEXT(" ")), FString(TEXT("write candidates add_candidates remove_candidates erase undo new_puzzle")));

	// scripts/mind-eval.py scores Claude on a copy, which must be the real thing.
	FString Text;
	TSharedPtr<FJsonObject> Copy;
	FFileHelper::LoadFileToString(Text, *(FPaths::ProjectDir() / TEXT("Tests/Mind/sudoku.json")));
	if (TestTrue(TEXT("Copy for the eval"), FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Copy) && Copy))
		TestTrue(TEXT("The eval uses this briefing"), Copy->GetStringField(TEXT("briefing")).Equals(G.Briefing(), ESearchCase::CaseSensitive));

	const FString Hint = G.SpeechHint();
	for (int32 i = 0; i < 9; ++i)
	{
		bool bRow = false;
		for (int32 k = 0; k < 9; ++k) bRow |= Hint.Contains(FSudoku::CellName(i * 9 + k), ESearchCase::CaseSensitive);
		TestTrue(TEXT("Hint has every letter"), bRow);
		TestTrue(TEXT("Hint has every digit"), Hint.Contains(FString::Printf(TEXT(" %d"), i + 1)));
	}
	TestTrue(TEXT("Hint fits Whisper's prompt"), Hint.Len() < 400);
	return true;
}

PUZZLE_TEST(FPuzzleSaveTest, "Save")
bool FPuzzleSaveTest::RunTest(const FString&)
{
	FTable T;
	T.Game.Write(T.Free[0], 4);
	T.Game.ToggleMark(T.Free[1], 1);
	T.Game.ToggleMark(T.Free[1], 9);
	const FString Saved = T.Game.Save();
	TestFalse(TEXT("One line"), Saved.Contains(TEXT("\n")));

	FSudoku Other;
	TestTrue(TEXT("Nothing to save yet"), Other.Save().IsEmpty());
	TestTrue(TEXT("Loads"), Other.Load(Saved + TEXT("\n")));
	TestEqual(TEXT("Same again"), Other.Save(), Saved);
	TestTrue(TEXT("Level"), Other.Level() == ELevel::Easy);
	TestFalse(TEXT("No history"), Other.Undo());
	Other.Write(T.Given, 1);
	TestEqual(TEXT("Printed stays printed"), Other.Save(), Saved);
	for (int32 i : T.Free) Other.Write(i, T.Puzzle.Solution[i]);
	TestTrue(TEXT("Can be won"), Other.IsWon());

	Other.Load(Saved);
	Other.Write(T.Free[2], 5);
	const FString Kept = Other.Save();
	const int32 Version = Other.Version();
	TArray<FString> Parts;
	Saved.ParseIntoArray(Parts, TEXT(" "));
	const auto With = [&](int32 Part, int32 At, const TCHAR* Text)
	{
		TArray<FString> Copy = Parts;
		Copy[Part] = Copy[Part].Left(At) + Text + Copy[Part].Mid(At + FCString::Strlen(Text));
		return FString::Join(Copy, TEXT(" "));
	};
	const FString Twice = FString::Chr(Parts[2][1]);
	TArray<FString> Bad = {TEXT(""), TEXT("garbage"), TEXT("sudoku1 easy"), Saved + TEXT("0"), Saved + TEXT(" x"), Saved.LeftChop(1), Saved.Replace(TEXT("sudoku1"), TEXT("sudoku2")), Saved.Replace(TEXT("easy"), TEXT("tough")),
		With(2, 0, *Twice), With(2, 0, TEXT(".")), With(2, 0, TEXT("0")), With(4, 0, TEXT("x")),
		With(3, T.Given, *FString::Chr(T.Puzzle.Solution[T.Given] % 9 + '1')), // printed but wrong
		With(4, T.Given, TEXT("1")), With(5, T.Given * 3, TEXT("002")), With(5, T.Free[0] * 3, TEXT("002")), // two things in one cell
		With(5, T.Free[2] * 3, TEXT("001")), With(5, T.Free[2] * 3, TEXT("400")), With(5, T.Free[2] * 3, TEXT("0g0"))};
	for (int32 i = 0; i < Bad.Num(); ++i) TestFalse(FString::Printf(TEXT("Garbage %d"), i), Other.Load(Bad[i]));
	TestEqual(TEXT("State untouched"), Other.Save(), Kept);
	TestEqual(TEXT("Version untouched"), Other.Version(), Version);
	TestTrue(TEXT("History untouched"), Other.Undo());
	return true;
}

PUZZLE_TEST(FSudokuRedoTest, "Redo")
bool FSudokuRedoTest::RunTest(const FString&)
{
	FTable T;
	FSudoku& G = T.Game;
	TestFalse(TEXT("Nothing yet"), G.Redo());
	const FString Empty = G.Save();
	G.Write(T.Free[0], 3);
	const FString One = G.Save();
	G.ToggleMark(T.Free[1], 7);
	const FString Two = G.Save();
	G.Undo(); G.Undo();
	TestEqual(TEXT("Back"), G.Save(), Empty);
	TestTrue(TEXT("Forth"), G.Redo());
	TestEqual(TEXT("One step"), G.Save(), One);
	TestTrue(TEXT("Again"), G.Redo());
	TestEqual(TEXT("Both"), G.Save(), Two);
	TestFalse(TEXT("No more"), G.Redo());
	G.Undo();
	TestEqual(TEXT("And back"), G.Save(), One);
	G.Write(T.Free[2], 5);
	TestFalse(TEXT("Something new ends it"), G.Redo());

	TestEqual(TEXT("Around the left"), FSudoku::Beside(9, -1, 0), 17);
	TestEqual(TEXT("Around the bottom"), FSudoku::Beside(80, 0, 1), 8);
	TestEqual(TEXT("From nowhere"), FSudoku::Beside(INDEX_NONE, 1, 0), 40);

	const int32 Before = G.Count(1);
	int32 Added = 0;
	for (const int32 Cell : T.Free) if (Before + Added < 9) { G.Write(Cell, 1); ++Added; }
	TestEqual(TEXT("Nine, right or wrong"), G.Count(1), 9);
	return true;
}

PUZZLE_TEST(FSpokenDigitsTest, "SpokenDigits")
bool FSpokenDigitsTest::RunTest(const FString&)
{
	const auto Is = [this](const TCHAR* Words, const TCHAR* Want)
	{
		FToolCall Call;
		FString Got;
		if (SpokenDigits::Read(Words, 40, Call))
		{
			Got = Call.Name;
			double Digit = 0;
			if (Call.Args->TryGetNumberField(TEXT("digit"), Digit)) Got += FString::Printf(TEXT(" %d"), int32(Digit));
			const TArray<TSharedPtr<FJsonValue>>* Digits = nullptr;
			if (Call.Args->TryGetArrayField(TEXT("digits"), Digits)) for (const auto& D : *Digits) Got += FString::Printf(TEXT(" %d"), int32(D->AsNumber()));
			TestEqual(TEXT("The cell"), Call.Args->GetStringField(TEXT("cell")), FString(TEXT("E5")));
		}
		TestEqual(Words, Got, FString(Want));
	};
	Is(TEXT("five"), TEXT("write 5"));
	Is(TEXT("Five."), TEXT("write 5"));
	Is(TEXT("3 or eight."), TEXT("candidates 3 8"));
	Is(TEXT("two, four, nine,"), TEXT("candidates 2 4 9"));
	Is(TEXT("maybe seven"), TEXT("candidates 7"));
	Is(TEXT("can be 7"), TEXT("candidates 7"));
	Is(TEXT("not four or 5"), TEXT("remove_candidates 4 5"));
	Is(TEXT("five, no, six"), TEXT("write 6"));
	for (const TCHAR* Words : {TEXT(""), TEXT("or"), TEXT("no"), TEXT("maybe"), TEXT("ten"), TEXT("B6 is 3"), TEXT("the one"), TEXT("five please")}) Is(Words, TEXT(""));
	TestEqual(TEXT("Small words"), SpokenDigits::WithoutFillers(TEXT("Uh, it's either the eight or a 3.")), FString(TEXT("eight or 3")));
	TestEqual(TEXT("Not a cell"), SpokenDigits::WithoutFillers(TEXT("B6 is 3")), FString(TEXT("b6 3")));
	FToolCall Call;
	TestFalse(TEXT("No cell"), SpokenDigits::Read(TEXT("five"), INDEX_NONE, Call));

	for (const TCHAR* Words : {TEXT("B6 is 3"), TEXT("H nine can be one, two, or eight."), TEXT("E1 and E3 are either one or six.")}) TestTrue(Words, SpokenDigits::NamesCell(Words));
	for (const TCHAR* Words : {TEXT("Four or five."), TEXT("He's eight."), TEXT("C five"), TEXT("Note 4")}) TestFalse(Words, SpokenDigits::NamesCell(Words));

	// Whatever the model picks, it comes to an end and can be read.
	FRandomStream Random(5);
	for (int32 Turn = 0; Turn < 5000; ++Turn)
	{
		TArray<const char*> Written;
		for (;;)
		{
			const char* Allowed[64];
			bool bMayEnd = false;
			const int32 Num = SpokenDigits::Next(Written.GetData(), Written.Num(), Allowed, 64, bMayEnd);
			if (!TestTrue(TEXT("A way on, or the end"), Num > 0 || bMayEnd) || !TestTrue(TEXT("Not for ever"), Written.Num() < 80)) return true;
			if (bMayEnd && (!Num || Random.FRand() < 0.2f)) break;
			Written.Add(Allowed[Random.RandHelper(Num)]);
		}
		FString Words;
		for (const char* Piece : Written) Words += UTF8_TO_TCHAR(Piece);
		Words = Words.Replace(TEXT("\u2581"), TEXT(" "));
		if (!TestTrue(TEXT("Read: ") + Words, SpokenDigits::Read(Words, 0, Call))) return true;
	}
	return true;
}
#endif
