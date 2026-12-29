#include "Puzzle/SudokuMaker.h"
#include <algorithm>
#include <bit>
#include <utility>

namespace SudokuMaker
{
namespace
{
constexpr int All = 0x1FF; // digits are bits 0-8 in this file

int Count(int Bits) { return std::popcount(unsigned(Bits)); }
int Lowest(int Bits) { return std::countr_zero(unsigned(Bits)); }
int BoxOf(int Cell) { return Cell / 27 * 3 + Cell % 9 / 3; }

struct FTables
{
	int Units[27][9]; // rows, columns, boxes
	int Peers[81][20];
	bool Sees[81][81] = {};
	FTables()
	{
		for (int i = 0; i < 9; ++i) for (int k = 0; k < 9; ++k)
		{
			Units[i][k] = i * 9 + k;
			Units[9 + i][k] = k * 9 + i;
			Units[18 + i][k] = i / 3 * 27 + i % 3 * 3 + k / 3 * 9 + k % 3;
		}
		for (int a = 0; a < 81; ++a)
		{
			int Found = 0;
			for (int b = 0; b < 81; ++b)
			{
				if (a == b || (a / 9 != b / 9 && a % 9 != b % 9 && BoxOf(a) != BoxOf(b))) continue;
				Sees[a][b] = true;
				Peers[a][Found++] = b;
			}
		}
	}
};
const FTables& Tables()
{
	static const FTables Once;
	return Once;
}

/** Same numbers on every machine, for every seed including 0 and negatives. */
struct FRandom
{
	uint64_t State;
	uint64_t Next()
	{
		uint64_t Z = State += 0x9E3779B97F4A7C15ull;
		Z = (Z ^ (Z >> 30)) * 0xBF58476D1CE4E5B9ull;
		Z = (Z ^ (Z >> 27)) * 0x94D049BB133111EBull;
		return Z ^ (Z >> 31);
	}
	void Shuffle(int* Items, int Num) { for (int i = Num - 1; i > 0; --i) std::swap(Items[i], Items[Next() % uint64_t(i + 1)]); }
};

/** Backtracking on the cell with the fewest options. */
struct FSearch
{
	int Rows[9] = {}, Columns[9] = {}, Boxes[9] = {}; // digits used
	uint8_t Grid[81] = {};
	FRandom* Random = nullptr;

	void Flip(int Cell, int Bit) { Rows[Cell / 9] ^= Bit; Columns[Cell % 9] ^= Bit; Boxes[BoxOf(Cell)] ^= Bit; }
	int Options(int Cell) const { return All & ~(Rows[Cell / 9] | Columns[Cell % 9] | Boxes[BoxOf(Cell)]); }
	bool Set(const uint8_t* Givens)
	{
		for (int Cell = 0; Cell < 81; ++Cell) if (Givens[Cell])
		{
			const int Bit = 1 << (Givens[Cell] - 1);
			if (!(Options(Cell) & Bit)) return false;
			Grid[Cell] = Givens[Cell];
			Flip(Cell, Bit);
		}
		return true;
	}
	/** Grid is left filled when it stops at the limit. */
	int Run(int Limit)
	{
		int Best = -1, Fewest = 10;
		for (int Cell = 0; Cell < 81 && Fewest > 1; ++Cell) if (!Grid[Cell])
			if (const int Num = Count(Options(Cell)); Num < Fewest) { Fewest = Num; Best = Cell; }
		if (Best < 0) return 1;
		int Digits[9], Num = 0, Found = 0;
		for (int Bits = Options(Best); Bits; Bits &= Bits - 1) Digits[Num++] = Lowest(Bits);
		if (Random) Random->Shuffle(Digits, Num);
		for (int i = 0; i < Num; ++i)
		{
			Grid[Best] = uint8_t(Digits[i] + 1);
			Flip(Best, 1 << Digits[i]);
			Found += Run(Limit - Found);
			if (Found >= Limit) return Found;
			Flip(Best, 1 << Digits[i]);
			Grid[Best] = 0;
		}
		return Found;
	}
};

/** Solves the way a person does: always the easiest step that leads somewhere. */
struct FPerson
{
	const FTables& T = Tables();
	int Options[81]; // 0 once filled
	int Empty = 81;
	bool bBroken = false;

	explicit FPerson(const uint8_t* Givens)
	{
		for (int& Bits : Options) Bits = All;
		for (int Cell = 0; Cell < 81; ++Cell) if (Givens[Cell]) Place(Cell, 1 << (Givens[Cell] - 1));
	}
	void Place(int Cell, int Bit)
	{
		if (!(Options[Cell] & Bit)) { bBroken = true; return; }
		Options[Cell] = 0;
		--Empty;
		for (int Peer : T.Peers[Cell]) Options[Peer] &= ~Bit;
	}
	bool Strike(int Cell, int Bits)
	{
		if (!(Options[Cell] & Bits)) return false;
		Options[Cell] &= ~Bits;
		return true;
	}
	/** Which of the unit's nine places can hold the digit, as bits. */
	int Places(int Unit, int Digit) const
	{
		int Out = 0;
		for (int k = 0; k < 9; ++k) Out |= ((Options[T.Units[Unit][k]] >> Digit) & 1) << k;
		return Out;
	}

	bool HiddenSingles(int From, int To)
	{
		bool bAny = false;
		for (int Unit = From; Unit < To; ++Unit) for (int Digit = 0; Digit < 9; ++Digit)
			if (const int Where = Places(Unit, Digit); Count(Where) == 1) { Place(T.Units[Unit][Lowest(Where)], 1 << Digit); bAny = true; }
		return bAny;
	}
	bool LastGaps()
	{
		bool bAny = false;
		for (const auto& Unit : T.Units)
		{
			int Gap = -1, Gaps = 0;
			for (int Cell : Unit) if (Options[Cell]) { Gap = Cell; ++Gaps; }
			if (Gaps == 1 && Count(Options[Gap]) == 1) { Place(Gap, Options[Gap]); bAny = true; }
		}
		return bAny;
	}
	bool NakedSingles()
	{
		bool bAny = false;
		for (int Cell = 0; Cell < 81; ++Cell) if (Count(Options[Cell]) == 1) { Place(Cell, Options[Cell]); bAny = true; }
		return bAny;
	}
	/** All places of a digit in one unit share a second unit: it can go nowhere else in that one. */
	bool Locked()
	{
		bool bAny = false;
		for (int Unit = 0; Unit < 27; ++Unit) for (int Digit = 0; Digit < 9; ++Digit)
		{
			const int Where = Places(Unit, Digit);
			if (Count(Where) < 2 || Count(Where) > 3) continue;
			int Rows = 0, Columns = 0, Boxes = 0;
			for (int Bits = Where; Bits; Bits &= Bits - 1)
			{
				const int Cell = T.Units[Unit][Lowest(Bits)];
				Rows |= 1 << Cell / 9; Columns |= 1 << Cell % 9; Boxes |= 1 << BoxOf(Cell);
			}
			const int Others[3] = {Count(Rows) == 1 ? Lowest(Rows) : -1, Count(Columns) == 1 ? 9 + Lowest(Columns) : -1, Count(Boxes) == 1 ? 18 + Lowest(Boxes) : -1};
			for (int Other : Others)
			{
				if (Other < 0 || Other == Unit) continue;
				for (int Cell : T.Units[Other])
				{
					bool bInside = false;
					for (int Mine : T.Units[Unit]) bInside |= Mine == Cell;
					if (!bInside) bAny |= Strike(Cell, 1 << Digit);
				}
			}
		}
		return bAny;
	}
	/** Size cells of a unit that hold only Size digits (naked), or Size digits that fit only Size cells (hidden). */
	bool Subsets(int Size)
	{
		bool bAny = false;
		for (int Unit = 0; Unit < 27; ++Unit)
		{
			const auto& Cells = T.Units[Unit];
			int Where[9];
			for (int Digit = 0; Digit < 9; ++Digit) Where[Digit] = Places(Unit, Digit);
			for (int Pick = 0; Pick <= All; ++Pick)
			{
				if (Count(Pick) != Size) continue;
				int Digits = 0, Spots = 0;
				bool bNaked = true, bHidden = true;
				for (int Bits = Pick; Bits; Bits &= Bits - 1)
				{
					const int k = Lowest(Bits);
					Digits |= Options[Cells[k]];
					Spots |= Where[k];
					bNaked &= Options[Cells[k]] != 0;
					bHidden &= Where[k] != 0;
				}
				bool bHere = false;
				if (bNaked && Count(Digits) == Size)
					for (int k = 0; k < 9; ++k) if (!(Pick >> k & 1)) bHere |= Strike(Cells[k], Digits);
				if (bHidden && Count(Spots) == Size)
					for (int k = 0; k < 9; ++k) if (Spots >> k & 1) bHere |= Strike(Cells[k], All & ~Pick);
				if (!bHere) continue;
				bAny = true;
				for (int Digit = 0; Digit < 9; ++Digit) Where[Digit] = Places(Unit, Digit);
			}
		}
		return bAny;
	}
	/** X-wing (2) and swordfish (3): a digit whose places in Size lines share the same Size crossing lines. */
	bool Fish(int Size)
	{
		bool bAny = false;
		for (int First : {0, 9}) for (int Digit = 0; Digit < 9; ++Digit)
		{
			int Lines[9];
			for (int i = 0; i < 9; ++i) Lines[i] = Places(First + i, Digit);
			for (int Pick = 0; Pick <= All; ++Pick)
			{
				if (Count(Pick) != Size) continue;
				int Cross = 0;
				bool bUsable = true;
				for (int Bits = Pick; Bits; Bits &= Bits - 1) { Cross |= Lines[Lowest(Bits)]; bUsable &= Lines[Lowest(Bits)] != 0; }
				if (!bUsable || Count(Cross) != Size) continue;
				for (int i = 0; i < 9; ++i) if (!(Pick >> i & 1))
					for (int Bits = Cross; Bits; Bits &= Bits - 1) bAny |= Strike(T.Units[First + i][Lowest(Bits)], 1 << Digit);
			}
		}
		return bAny;
	}
	/** A cell xy seeing xz and yz: whatever it holds, one of the two is z. */
	bool XYWing()
	{
		bool bAny = false;
		for (int Hub = 0; Hub < 81; ++Hub) for (int a : T.Peers[Hub]) for (int b : T.Peers[Hub])
		{
			const int H = Options[Hub], A = Options[a], B = Options[b];
			if (a >= b || Count(H) != 2 || Count(A) != 2 || Count(B) != 2 || A == B) continue;
			const int Z = A & B;
			if (Count(Z) != 1 || (H & Z) || (A ^ B) != H) continue;
			for (int Cell : T.Peers[a]) if (T.Sees[b][Cell]) bAny |= Strike(Cell, Z);
		}
		return bAny;
	}

	/** Guessing means it got stuck with the means allowed. */
	ENeeds Solve(ENeeds Allowed)
	{
		ENeeds Hardest = ENeeds::Boxes;
		const auto Try = [&](ENeeds Needs, auto... Steps)
		{
			if (Needs > Allowed || !(Steps() || ...)) return false;
			Hardest = std::max(Hardest, Needs);
			return true;
		};
		while (Empty > 0 && !bBroken)
		{
			if (Try(ENeeds::Boxes, [&] { return HiddenSingles(18, 27); }, [&] { return LastGaps(); })) continue;
			if (Try(ENeeds::Singles, [&] { return HiddenSingles(0, 18); }, [&] { return NakedSingles(); })) continue;
			if (Try(ENeeds::Pairs, [&] { return Locked(); }, [&] { return Subsets(2); })) continue;
			if (Try(ENeeds::Triples, [&] { return Subsets(3); }, [&] { return Fish(2); }, [&] { return XYWing(); }, [&] { return Fish(3); })) continue;
			return ENeeds::Guessing;
		}
		return bBroken ? ENeeds::Guessing : Hardest;
	}
};
}

ENeeds Grade(const uint8_t Givens[81]) { return FPerson(Givens).Solve(ENeeds::Triples); }

int CountSolutions(const uint8_t Givens[81], int Limit)
{
	FSearch Search;
	return Search.Set(Givens) ? Search.Run(Limit) : 0;
}

FMade Make(int Level, int32_t Seed)
{
	// Clues: stop digging once the puzzle has the right difficulty and no more than this many.
	struct FWish { ENeeds Needs; int Clues; };
	const FWish Wish = Level <= 0 ? FWish{ENeeds::Boxes, 36} : Level == 1 ? FWish{ENeeds::Pairs, 30} : FWish{ENeeds::Triples, 28};
	FRandom Random{uint64_t(uint32_t(Seed)) << 8 | uint64_t(Level & 0xFF)};
	FMade Best;
	for (int Attempt = 1; Attempt <= 1000; ++Attempt)
	{
		FSearch Full;
		Full.Random = &Random;
		Full.Run(1);
		FMade Made;
		Made.Attempts = Attempt;
		Made.Clues = 81;
		for (int Cell = 0; Cell < 81; ++Cell) Made.Givens[Cell] = Made.Solution[Cell] = Full.Grid[Cell];

		int Order[41];
		for (int i = 0; i < 41; ++i) Order[i] = i;
		Random.Shuffle(Order, 41);
		for (int Cell : Order)
		{
			if (Made.Clues <= Wish.Clues && Made.Needs == Wish.Needs) break;
			// Half a turn maps a cell onto 80 minus it, so givens go in pairs and the page looks printed.
			uint8_t Fewer[81];
			std::copy(Made.Givens, Made.Givens + 81, Fewer);
			Fewer[Cell] = Fewer[80 - Cell] = 0;
			// Finishing by logic alone also proves that there is only one solution.
			const ENeeds Needs = FPerson(Fewer).Solve(Wish.Needs);
			if (Needs == ENeeds::Guessing) continue;
			std::copy(Fewer, Fewer + 81, Made.Givens);
			Made.Needs = Needs;
			Made.Clues -= Cell == 40 ? 1 : 2;
		}
		Made.bAsAsked = Made.Needs == Wish.Needs && Made.Clues <= Wish.Clues;
		if (Attempt == 1 || Made.bAsAsked || Made.Needs > Best.Needs || (Made.Needs == Best.Needs && Made.Clues < Best.Clues)) Best = Made;
		Best.Attempts = Attempt;
		if (Made.bAsAsked) break;
	}
	return Best;
}
}
