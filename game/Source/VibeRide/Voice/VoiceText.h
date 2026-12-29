#pragma once
#include "CoreMinimal.h"

/** Speech models make up polite words when nobody speaks. */
namespace VoiceText
{
/** Speech comes and goes; a fan and an empty room do not. */
bool HasSpeech(const TArray<float>& Samples);
/** Without sound descriptions, and empty if all of it is something models say about silence. */
FString Clean(const FString& Raw);
}
