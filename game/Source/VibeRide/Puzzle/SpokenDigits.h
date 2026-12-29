#pragma once
#include "Core/Types.h"

/** What is said about the selected cell: "five", "three or eight", "maybe seven", "not four", "five, no, six". */
namespace SpokenDigits
{
/** Tells the speech model which of its word pieces may come next, so that it cannot hear anything else. For FVoice::SetGuide; safe on any thread. */
int32 Next(const char* const* Written, int32 NumWritten, const char** Allowed, int32 Room, bool& bMayEnd);
/** One digit is written, several are candidates. False for any other words. */
bool Read(const FString& Words, int32 Cell, FToolCall& Out);
/** Leaves out the small words around a digit: "Uh, the eight." is "eight". */
FString WithoutFillers(const FString& Words);
/** True if the words speak of a cell by its name and of a digit too, such as "B6 is 3". */
bool NamesCell(const FString& Words);
}
