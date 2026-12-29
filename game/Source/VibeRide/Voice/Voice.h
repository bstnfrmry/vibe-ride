#pragma once
#include "CoreMinimal.h"

/** Push-to-talk speech recognition that never leaves the Mac. Use from the game thread; callbacks come on the game thread. */
class FVoice
{
public:
	enum class EState : uint8 { Loading, Ready, Listening, Thinking, NoMicrophone, NotAllowed, NoModel };

	FVoice();
	~FVoice();
	/** Loads the model on a worker and opens the microphone, which makes macOS ask for permission the first time. */
	void Start();
	void SetHint(const FString& Hint);
	/** Decides which word pieces may follow the ones written so far, and whether the sentence may end there. Called on the worker. */
	using FGuide = int32 (*)(const char* const* Written, int32 NumWritten, const char** Allowed, int32 Room, bool& bMayEnd);
	/** With a guide every sentence is first heard in its words alone, and freely as well unless those fit very well. Call before Start. */
	void SetGuide(FGuide Guide);
	/** Keeps the last few hundred sentences as sound files here, named after what was heard, to find out later what goes wrong. Call before Start. */
	void KeepIn(const FString& Folder);
	/** The microphone is always running into a half-second memory, so Press also catches the word that was already on its way. Tag comes back with the words. */
	void Press(int32 Tag = INDEX_NONE);
	/** Ends the sentence. OnHeard follows, with an empty text if nothing was said. Presses under 0.25 s are dropped silently. */
	void Release();
	/** Drops the newest sentence that is being said or worked out, so that OnHeard gets an empty text for it. False if there is none. */
	bool Cancel();
	EState State() const;
	/** 0-1, for a small level light while listening. */
	float Level() const;
	/** A few words when State is one of the last three, or when only the microphone is missing. Else empty. */
	FString Problem() const;
	/** Sends a 16 kHz mono WAV file down the same path as the microphone. For tests. */
	void Feed(const FString& WavFile, int32 Tag = INDEX_NONE);

	static constexpr float SureCost = 8;
	struct FHeard
	{
		FString Text;       // heard freely; empty when nothing was said, and when Guided fits so well that nobody asked
		FString Guided;     // heard in the guide's words
		float Cost = 0;     // how far Guided is from what the model would have written: below 8 it is what was said, above 10 it seldom is
		double Seconds = 0; // from Release until now
		int32 Tag = INDEX_NONE;
	};
	TFunction<void(const FHeard& Heard)> OnHeard;

private:
	TSharedPtr<struct FVoiceImpl, ESPMode::ThreadSafe> Impl;
};
