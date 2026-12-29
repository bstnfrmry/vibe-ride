#pragma once
#include "Core/View.h"
#include "GameFramework/GameModeBase.h"
#include "VibeRideGameMode.generated.h"

/** Runs the ride and the Sudoku, and joins the parts. Screens read View() and send Order(). */
UCLASS()
class AVibeRideGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	AVibeRideGameMode();
	virtual ~AVibeRideGameMode();
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void Tick(float DeltaTime) override;

	const FView& View() const { return Shown; }
	void Order(const FOrder& What);

	// Keyboard and mouse on the grid.
	void Write(int32 Cell, int32 Digit);
	void ToggleMark(int32 Cell, int32 Digit);
	void Erase(int32 Cell);
	void Undo();
	void Redo();
	void TalkDown();
	void TalkUp();

private:
	bool OnGrid() const { return Shown.Phase == EPhase::Riding || Shown.Phase == EPhase::Done; }
	/** The d-pad. */
	void Move(uint32 Buttons);
	FView Shown;
	TSharedPtr<struct FVibeRideImpl> Impl;
};
