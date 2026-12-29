#include "App/VibeRidePlayerController.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "GameFramework/GameUserSettings.h"
#include "GenericPlatform/GenericApplication.h"
#include "HAL/PlatformApplicationMisc.h"

void AVibeRidePlayerController::BeginPlay()
{
	Super::BeginPlay();
	SetInputMode(FInputModeGameAndUI().SetHideCursorDuringCapture(false));
	// There is no world to look at, so none is drawn.
	if (GEngine->GameViewport) GEngine->GameViewport->bDisableWorldRendering = true;
	// Nothing moves, so 30 pictures a second are plenty and keep the Mac quiet. Unreal's own settings would undo a value from the config.
	GEngine->GetGameUserSettings()->SetFrameRateLimit(30);
	GEngine->SetMaxFPS(30);
	// Starting in full screen hangs for good when another app is in front, so every start is in a window and grows as soon as the app is in front.
	bGrow = PLATFORM_MAC && FPlatformProperties::RequiresCookedData() && !FParse::Param(FCommandLine::Get(), TEXT("windowed"));
	if (!bGrow) return;
	auto* Settings = GEngine->GetGameUserSettings();
	Settings->SetFullscreenMode(EWindowMode::Windowed);
	Settings->SetScreenResolution(FIntPoint(1440, 900));
	Settings->SaveSettings();
}

void AVibeRidePlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);
	if (!bGrow || GetWorld()->GetRealTimeSeconds() < .5f || !FPlatformApplicationMisc::IsThisApplicationForeground()) return;
	bGrow = false;
	FDisplayMetrics Display;
	FDisplayMetrics::RebuildDisplayMetrics(Display);
	GEngine->Exec(GetWorld(), *FString::Printf(TEXT("r.SetRes %dx%dwf"), Display.PrimaryDisplayWidth, Display.PrimaryDisplayHeight));
}
