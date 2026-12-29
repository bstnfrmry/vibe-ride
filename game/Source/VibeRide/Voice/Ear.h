#pragma once
#include "CoreMinimal.h"

/** The microphone as 16 kHz mono, always running into a half-second memory. Call from the game thread; the callback comes on an audio thread. */
class FEar
{
public:
	enum class EState : uint8 { Opening, Open, NoMicrophone, NotAllowed };
	static constexpr int32 Rate = 16000;
	static constexpr double LongestSentence = 20, ShortestPress = 0.25;

	/** Every sentence, once, with the time its button was let go. */
	explicit FEar(TFunction<void(TArray<float>&& Samples, double ReleasedAt)> OnSentence);
	~FEar();
	void Open();
	void Press();
	/** False when the press was too short to mean anything: no sentence follows. */
	bool Release();
	EState State() const;
	float Level() const;
	/** What the microphone does, for tests: sound that ends this many seconds from now. */
	void Pretend(const TArray<float>& Samples, double EndsIn);

private:
	TSharedRef<struct FEarImpl, ESPMode::ThreadSafe> Impl;
};
