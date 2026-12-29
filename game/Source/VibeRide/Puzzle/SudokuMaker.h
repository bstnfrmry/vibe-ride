#pragma once
#include <cstdint>

/** Makes and grades puzzles. Plain C++ without any shared state, so any thread may use it. Cells are 0-80, 0 is empty. */
namespace SudokuMaker
{
/** The hardest thing a person needs to finish a puzzle without guessing. */
enum class ENeeds : uint8_t
{
	Boxes,   // looking at one box at a time, or filling the last gap of a line
	Singles, // hidden singles in rows and columns, naked singles
	Pairs,   // locked candidates, naked and hidden pairs
	Triples, // naked and hidden triples, X-wing, swordfish, XY-wing
	Guessing // more than this solver knows
};

struct FMade
{
	uint8_t Givens[81] = {}, Solution[81] = {};
	ENeeds Needs = ENeeds::Boxes;
	int Clues = 0, Attempts = 0;
	bool bAsAsked = false; // false: ran out of attempts, this is the closest one
};

/** Level: 0 easy, 1 medium, 2 hard. */
FMade Make(int Level, int32_t Seed);
ENeeds Grade(const uint8_t Givens[81]);
/** Brute force, stops at Limit. Knows nothing of the human-style solver, so each can check the other. */
int CountSolutions(const uint8_t Givens[81], int Limit);
}
