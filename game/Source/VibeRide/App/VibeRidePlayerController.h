#pragma once
#include "GameFramework/PlayerController.h"
#include "VibeRidePlayerController.generated.h"

/** Looks after the window. Keys and mouse belong to the HUD. */
UCLASS()
class AVibeRidePlayerController : public APlayerController
{
	GENERATED_BODY()
public:
	virtual void BeginPlay() override;
	virtual void PlayerTick(float DeltaTime) override;

private:
	bool bGrow = false;
};
