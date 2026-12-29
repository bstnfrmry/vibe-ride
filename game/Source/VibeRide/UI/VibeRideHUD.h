#pragma once
#include "Core/View.h"
#include "GameFramework/HUD.h"
#include "UI/Painter.h"
#include "VibeRideHUD.generated.h"

/** Draws every screen and takes all mouse and keyboard input. HudGrid.cpp has the Sudoku, HudRide.cpp what stands beside and below it, HudSetup.cpp the first screen. */
UCLASS()
class AVibeRideHUD : public AHUD
{
	GENERATED_BODY()
public:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void DrawHUD() override;

	/** From the keyboard, before the engine sees it. True when it was for us. */
	bool KeyDown(const struct FKeyEvent& Event);
	bool KeyUp(const struct FKeyEvent& Event);
	/** The first finger on the screen. At is in absolute Slate units. */
	void Touch(int32 Finger, FVector2D At, bool bOn, bool bNew);

	/** Sends the number that is being typed. */
	void Settle();

private:
	void DrawScreen(const FView& V);

	// Grid
	void DrawGrid(const FView& V, float X, float Y, float Cell, bool bLive);
	/** The nine digits, each crossed out once it stands in the grid nine times, as on the edge of a paper Sudoku. */
	void DrawTally(const FView& V, float Right, float Y);
	/** Notices which cells changed, to show for a moment where a spoken move went. */
	void Watch(const FView& V);

	// Ride
	void DrawRide(const FView& V);
	void DrawTime(const FView& V, float X, float Y, float Width);
	void DrawNumbers(const FView& V, float X, float Y, float Width);
	void DrawPaused(const FView& V, float X, float Y, float Width);
	void DrawDone(const FView& V, float X, float Y, float Width);
	void DrawSaid(const FView& V, float X, float Y, float Width);

	// Setup
	void DrawSetup(const FView& V);
	float DrawDevices(const FView& V, float X, float Y, float Width);
	void DrawPuzzleChoice(const FView& V, float X, float Y, float Width);

	// Pieces
	/** A framed plate with its name on a strip at the top. */
	void Panel(const FBox2D& Box, const FString& Title, const FString& Aside = FString());
	/** A framed word that fills Box. */
	bool Button(const FString& Label, const FBox2D& Box, bool bMain, bool bKeyboard = true);
	/** Where Value stands between Least and Most, with the wanted part of the scale lit. */
	void Gauge(float X, float Y, float Width, float Least, float Most, float Low, float High, float Value, const FLinearColor& Color);
	/** The five numbers a rider can choose. Roomy ones have a word to turn optional ones off. */
	void DrawTargets(const FView& V, float X, float Y, float Width, float Step, bool bRoomy);
	struct FNumber { FString Name, Label; int32 Value, Least, Most, Step, Usual; bool bOptional, bShown; EDo Do; };
	void DrawNumber(const FView& V, const FNumber& N, float X, float Y, float Width, bool bRoomy);
	void SetNumber(const FView& V, EDo Do, int32 Value);
	enum class EWord : uint8 { Quiet, Main, Chosen };
	/** A word that can be clicked. Name tells apart words that read the same. */
	bool Word(const FString& Label, float X, float Y, int32 Size, EWord Look = EWord::Quiet, float Align = 0, const FString& Name = FString(), bool bKeyboard = true);
	/** Minus or plus: hold to repeat. */
	bool Sign(const FString& Name, float X, float Y, float Reach, bool bPlus, bool bCan);

	// Input
	void ReadMouse(const FView& V);
	void ReadTouch(const FView& V);
	bool KeyOnGrid(const FView& V, const FKeyEvent& Event, int32 Digit);
	bool KeyOnForm(const FView& V, const FKeyEvent& Event, int32 Digit);
	bool Under(const FBox2D& Box) const { return bPointer && Box.IsInside(Mouse); }
	/** True once for a press inside. */
	bool Tapped(const FBox2D& Box);
	/** Puts a thing in the order the keyboard walks through. True when it is the one. */
	bool Focus(const FString& Name, bool bNumber = false);
	/** Enter with nothing in particular under the keyboard cursor: for the screen's main word. */
	bool EnterIsFree() const;
	void FinishTyping();
	void Talk(bool bOn);
	/** A value that follows Target smoothly, remembered by name. */
	float Ease(const FString& Name, float Target, float Speed = 8);

	class AVibeRideGameMode* Mode() const;
	const FView* Now() const;
	/** Everything asked for waits here until nothing is being drawn. */
	void Ask(const FString& What, TFunction<void(AVibeRideGameMode&)> Do) { Asked.Emplace(What, MoveTemp(Do)); }
	void Order(EDo Do, int32 Value = 0, const FString& Text = FString());
	void Flush();

#if !UE_BUILD_SHIPPING
	/** -HudDemo=<dir>: every screen with awkward made-up data, saved as images. */
	bool DrawDemo();
	void PokeDemo(const TCHAR* State, const FView& V);
	void TypeDemo();
	const FView* DemoView = nullptr;
	double DemoTime = 0;
	int32 DemoShot = -1, DemoState = -1;
	TArray<TPair<FString, FBox2D>> Hits;
#endif

	FPainter P;
	TSharedPtr<class FKeyboard> Keyboard;
	FDelegateHandle Activation;
	TArray<TPair<FString, TFunction<void(AVibeRideGameMode&)>>> Asked;

	FVector2D Mouse = FVector2D(-1, -1), LastMouse = FVector2D(-1, -1);
	bool bDown = false, bPressed = false, bRightDown = false, bRightPressed = false, bPointer = true;
	float PointerLeft = 0;
	double RepeatAt = 0;
	// The finger, from 0 to 1 across the view. A tap can begin and end between two frames, so its start is kept until it is drawn.
	int32 Finger = INDEX_NONE;
	FVector2D FingerAt = FVector2D(-1, -1);
	bool bFingerNew = false, bTouchTalk = false;
	double FingerSince = 0;
	/** Where holding a finger talks. */
	FBox2D TalkBox = FBox2D(ForceInit);
	FString Held;
	TMap<uint32, float> Eased;

	EPhase LastPhase = EPhase::Setup;
	bool bTalking = false;

	// The form's keyboard cursor.
	TArray<TPair<FString, bool>> Stops, LastStops; // name, is a number
	FString Focused, Typed;
	double TypedAt = 0;
	int32 Nudge = 0; // -1 or 1 for the focused number
	bool bEnter = false;
	int32 DevicePage[3] = {};

	float Fresh[81] = {}; // seconds left to show where something changed
	int32 SeenVersion = INDEX_NONE;
};
