#include "UI/VibeRideHUD.h"
#include "App/VibeRideGameMode.h"
#include "Engine/Canvas.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "Widgets/SViewport.h"
#include "UI/Style.h"

using namespace Ui;

/** Reads keys before the engine does: only here does a key still say where it is on the keyboard. */
class FKeyboard : public IInputProcessor
{
public:
	explicit FKeyboard(AVibeRideHUD* InScreen) : Screen(InScreen) {}
	virtual void Tick(const float, FSlateApplication&, TSharedRef<ICursor>) override {}
	virtual bool HandleKeyDownEvent(FSlateApplication&, const FKeyEvent& Event) override { return Screen.IsValid() && Screen->KeyDown(Event); }
	virtual bool HandleKeyUpEvent(FSlateApplication&, const FKeyEvent& Event) override { return Screen.IsValid() && Screen->KeyUp(Event); }
#if PLATFORM_IOS
	virtual bool HandleMouseButtonDownEvent(FSlateApplication&, const FPointerEvent& Event) override { return Touch(Event, true, true); }
	virtual bool HandleMouseMoveEvent(FSlateApplication&, const FPointerEvent& Event) override { return Touch(Event, true, false); }
	virtual bool HandleMouseButtonUpEvent(FSlateApplication&, const FPointerEvent& Event) override { return Touch(Event, false, false); }
	bool Touch(const FPointerEvent& Event, bool bOn, bool bNew) { if (Screen.IsValid()) Screen->Touch(Event.GetPointerIndex(), Event.GetScreenSpacePosition(), bOn, bNew); return false; }
#endif
	virtual const TCHAR* GetDebugName() const override { return TEXT("VibeRide"); }
private:
	TWeakObjectPtr<AVibeRideHUD> Screen;
};

namespace
{
	/** 0-9, or -1. The top row goes by place: on a French keyboard its digits need Shift, which here means a candidate. */
	int32 DigitOf(const FKeyEvent& Event)
	{
		static const FKey Pad[] = { EKeys::NumPadZero, EKeys::NumPadOne, EKeys::NumPadTwo, EKeys::NumPadThree, EKeys::NumPadFour, EKeys::NumPadFive, EKeys::NumPadSix, EKeys::NumPadSeven, EKeys::NumPadEight, EKeys::NumPadNine };
		for (int32 i = 0; i < 10; ++i) if (Event.GetKey() == Pad[i]) return i;
#if PLATFORM_MAC
		static const uint32 Row[] = { 0x1D, 0x12, 0x13, 0x14, 0x15, 0x17, 0x16, 0x1A, 0x1C, 0x19 }; // kVK_ANSI_0 to kVK_ANSI_9
		for (int32 i = 0; i < 10; ++i) if (Event.GetKeyCode() == Row[i]) return i;
#endif
#if PLATFORM_IOS
		static const FKey Top[] = { EKeys::Zero, EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight, EKeys::Nine };
		for (int32 i = 0; i < 10; ++i) if (Event.GetKey() == Top[i]) return i;
#endif
		return INDEX_NONE;
	}
}

void AVibeRideHUD::BeginPlay()
{
	Super::BeginPlay();
	if (APlayerController* PC = GetOwningPlayerController())
	{
		PC->bShowMouseCursor = true;
		PC->SetInputMode(FInputModeGameAndUI().SetHideCursorDuringCapture(false));
	}
	if (!FSlateApplication::IsInitialized()) return;
	FSlateApplication& App = FSlateApplication::Get();
	Keyboard = MakeShared<FKeyboard>(this);
	App.RegisterInputPreProcessor(Keyboard);
	// The key can come up while another app has the keyboard, and nobody would tell.
	Activation = App.OnApplicationActivationStateChanged().AddWeakLambda(this, [this](bool bActive) { if (!bActive) { Talk(false); bTouchTalk = false; Finger = INDEX_NONE; } });
}

void AVibeRideHUD::EndPlay(const EEndPlayReason::Type Reason)
{
	Talk(false);
	if (FSlateApplication::IsInitialized())
	{
		if (Keyboard) FSlateApplication::Get().UnregisterInputPreProcessor(Keyboard);
		FSlateApplication::Get().OnApplicationActivationStateChanged().Remove(Activation);
	}
	Keyboard.Reset();
	Super::EndPlay(Reason);
}

AVibeRideGameMode* AVibeRideHUD::Mode() const { return GetWorld() ? GetWorld()->GetAuthGameMode<AVibeRideGameMode>() : nullptr; }

const FView* AVibeRideHUD::Now() const
{
#if !UE_BUILD_SHIPPING
	if (DemoView) return DemoView;
#endif
	const AVibeRideGameMode* M = Mode();
	return M ? &M->View() : nullptr;
}

void AVibeRideHUD::DrawHUD()
{
	Super::DrawHUD();
	if (!Canvas) return;
	P.Begin(Canvas);
	P.Rect(Area(0, 0, P.W + 1, P.H + 1), Ground);
	P.Halo(FVector2D(P.W * 0.4f, -80), FVector2D(P.W * 0.75f, 620), Fade(Deep, 0.4f)); // still: nothing here asks for attention
#if !UE_BUILD_SHIPPING
	if (DrawDemo()) { P.Flush(); return; }
#endif
	AVibeRideGameMode* M = Mode();
	if (!M) { P.Flush(); return; }
	Flush(); // what the keyboard asked for since the last frame
#if PLATFORM_IOS
	ReadTouch(M->View());
#else
	ReadMouse(M->View());
#endif
	Flush(); // a click ends typing, and what it lands on counts from the typed number
	DrawScreen(M->View());
	P.Flush();
	Flush();
}

void AVibeRideHUD::DrawScreen(const FView& V)
{
	if (V.Phase != LastPhase)
	{
		LastPhase = V.Phase;
		Focused.Reset();
		Typed.Reset();
		Nudge = 0;
		bEnter = false;
		if (V.Phase == EPhase::Setup || V.Phase == EPhase::Paused) Talk(false);
	}
	LastStops = MoveTemp(Stops);
	Stops.Reset();
	if (!Typed.IsEmpty() && FPlatformTime::Seconds() > TypedAt + 2) FinishTyping();
	Watch(V);
	if (V.Phase == EPhase::Setup) DrawSetup(V);
	else DrawRide(V);
	bEnter = false;
	Nudge = 0;
	bPressed = bRightPressed = false;
}

void AVibeRideHUD::Order(EDo Do, int32 Value, const FString& Text)
{
	Ask(FString::Printf(TEXT("order %d value %d %s"), int32(Do), Value, *Text), [What = FOrder{ Do, Value, Text }](AVibeRideGameMode& M) { M.Order(What); });
}

void AVibeRideHUD::Flush()
{
	AVibeRideGameMode* M = Mode();
	const auto All = MoveTemp(Asked);
	Asked.Reset();
	if (M) for (const auto& [What, Do] : All) Do(*M);
}

void AVibeRideHUD::Talk(bool bOn)
{
	if (bTalking == bOn) return;
	bTalking = bOn;
	Ask(bOn ? TEXT("talk") : TEXT("hush"), [bOn](AVibeRideGameMode& M) { if (bOn) M.TalkDown(); else M.TalkUp(); });
#if !UE_BUILD_SHIPPING
	if (DemoView) return;
#endif
	Flush(); // a frame may be long in coming, or never come
}

// ---------------------------------------------------------------- Input

void AVibeRideHUD::ReadMouse(const FView& V)
{
	APlayerController* PC = GetOwningPlayerController();
	if (!PC) return;
	int32 Vw = 0, Vh = 0;
	float X = -1, Y = -1;
	PC->GetViewportSize(Vw, Vh);
	if (!PC->GetMousePosition(X, Y)) X = Y = -1;
	const FVector2D At(X, Y);
	const bool bLeft = PC->IsInputKeyDown(EKeys::LeftMouseButton) || PC->WasInputKeyJustPressed(EKeys::LeftMouseButton);
	const bool bRight = PC->IsInputKeyDown(EKeys::RightMouseButton) || PC->WasInputKeyJustPressed(EKeys::RightMouseButton);
	// While riding the pointer shows itself when moved and hides again.
	const bool bMoved = X >= 0 && LastMouse.X >= 0 && FVector2D::Distance(At, LastMouse) > 2;
	PointerLeft = bMoved || bLeft || bRight ? 3 : FMath::Max(0.f, PointerLeft - float(FApp::GetDeltaTime()));
	LastMouse = At;
	bPointer = V.Phase != EPhase::Riding || PointerLeft > 0;
	PC->bShowMouseCursor = bPointer;
	Mouse = At * (Vw > 0 ? P.W / Vw : 1);
	bPressed = bLeft && !bDown;
	bRightPressed = bRight && !bRightDown;
	bDown = bLeft;
	bRightDown = bRight;
	if (!bDown) Held.Reset();
	if (bPressed) { FinishTyping(); Focused.Reset(); }
}

void AVibeRideHUD::Touch(int32 Which, FVector2D At, bool bOn, bool bNew)
{
	if (bNew && Finger == INDEX_NONE) { Finger = Which; bFingerNew = true; FingerSince = FPlatformTime::Seconds(); }
	if (Which != Finger) return;
	const TSharedPtr<SViewport> Port = FSlateApplication::Get().GetGameViewport();
	if (Port) { const FGeometry& G = Port->GetTickSpaceGeometry(); FingerAt = FVector2D(G.AbsoluteToLocal(At)) / FVector2D(G.GetLocalSize()).ComponentMax(FVector2D(1, 1)); }
	if (bOn) return;
	Finger = INDEX_NONE;
	if (bTouchTalk) { bTouchTalk = false; Talk(false); }
}

void AVibeRideHUD::ReadTouch(const FView& V)
{
	const bool bOn = Finger != INDEX_NONE;
	bPressed = bFingerNew;
	bFingerNew = false;
	bDown = bOn;
	bPointer = bOn || bPressed; // nothing stays lit under a finger that is gone
	Mouse = bPointer ? FingerAt * FVector2D(P.W, P.H) : FVector2D(-1, -1);
	if (!bDown) Held.Reset();
	if (bPressed) { FinishTyping(); Focused.Reset(); }
	// A tap chooses a cell and a hold talks. The microphone remembers the last half second, so nothing said meanwhile is lost.
	if (bOn && !bTouchTalk && !bTalking && V.Phase == EPhase::Riding && FPlatformTime::Seconds() - FingerSince > 0.2 && TalkBox.IsInside(Mouse)) { bTouchTalk = true; Talk(true); }
}

bool AVibeRideHUD::Tapped(const FBox2D& Box)
{
#if !UE_BUILD_SHIPPING
	if (DemoView) Hits.Emplace(FString(), Box);
#endif
	if (!bPressed || !Under(Box)) return false;
	bPressed = false;
	return true;
}

bool AVibeRideHUD::KeyDown(const FKeyEvent& E)
{
	const FView* V = Now();
	if (!V) return false;
	const FKey Key = E.GetKey();
	if (E.IsCommandDown() || E.IsControlDown() || E.IsAltDown())
	{
		if ((Key != EKeys::Z && FChar::ToLower(TCHAR(E.GetCharacter())) != 'z') || E.IsAltDown() || (V->Phase != EPhase::Riding && V->Phase != EPhase::Done)) return false; // leaves Cmd+Q and the like alone
		if (E.IsShiftDown()) Ask(TEXT("redo"), [](AVibeRideGameMode& M) { M.Redo(); });
		else Ask(TEXT("undo"), [](AVibeRideGameMode& M) { M.Undo(); });
		return true;
	}
	return V->Phase == EPhase::Riding || V->Phase == EPhase::Done ? KeyOnGrid(*V, E, DigitOf(E)) : KeyOnForm(*V, E, DigitOf(E));
}

bool AVibeRideHUD::KeyUp(const FKeyEvent& E)
{
	if (E.GetKey() != EKeys::SpaceBar || !bTalking) return false;
	Talk(false);
	return true;
}

bool AVibeRideHUD::KeyOnGrid(const FView& V, const FKeyEvent& E, int32 Digit)
{
	const FKey Key = E.GetKey();
	const int32 At = V.Selected;
	const bool bAt = At >= 0 && At < 81;
	const int32 Dx = (Key == EKeys::Right) - (Key == EKeys::Left), Dy = (Key == EKeys::Down) - (Key == EKeys::Up);
	if (Dx || Dy)
	{
		Order(EDo::Select, FSudoku::Beside(At, Dx, Dy));
		return true;
	}
	if (Digit != INDEX_NONE || Key == EKeys::BackSpace || Key == EKeys::Delete)
	{
		if (!bAt || E.IsRepeat()) return true;
		if (Digit <= 0) Ask(FString::Printf(TEXT("erase %d"), At), [At](AVibeRideGameMode& M) { M.Erase(At); });
		else if (E.IsShiftDown()) Ask(FString::Printf(TEXT("mark %d at %d"), Digit, At), [=](AVibeRideGameMode& M) { M.ToggleMark(At, Digit); });
		else Ask(FString::Printf(TEXT("write %d at %d"), Digit, At), [=](AVibeRideGameMode& M) { M.Write(At, Digit); });
		return true;
	}
	if (Key == EKeys::SpaceBar) { if (!E.IsRepeat()) Talk(true); return true; }
	if (E.IsShiftDown() && FChar::ToLower(TCHAR(E.GetCharacter())) == 'z') { Ask(TEXT("redo"), [](AVibeRideGameMode& M) { M.Redo(); }); return true; }
	if (Key == EKeys::Z) { Ask(TEXT("undo"), [](AVibeRideGameMode& M) { M.Undo(); }); return true; }
	if (E.IsRepeat()) return false;
	if (Key == EKeys::Enter && V.bWon && !V.bMakingPuzzle) { Order(EDo::NewPuzzle); return true; }
	if ((Key == EKeys::P || Key == EKeys::Escape) && V.Phase == EPhase::Riding) { Order(EDo::TogglePause); return true; }
	return false;
}

bool AVibeRideHUD::KeyOnForm(const FView& V, const FKeyEvent& E, int32 Digit)
{
	const FKey Key = E.GetKey();
	const TPair<FString, bool>* Here = LastStops.FindByPredicate([&](const auto& S) { return S.Key == Focused; });
	const bool bNumber = Here && Here->Value;
	const int32 Move = Key == EKeys::Down || (Key == EKeys::Tab && !E.IsShiftDown()) ? 1 : Key == EKeys::Up || Key == EKeys::Tab ? -1 : 0;
	const int32 Side = (Key == EKeys::Right) - (Key == EKeys::Left);
	if ((Move || (Side && !bNumber)) && LastStops.Num())
	{
		FinishTyping();
		const int32 N = LastStops.Num(), By = Move ? Move : Side;
		Focused = LastStops[Here ? (int32(Here - LastStops.GetData()) + By + N) % N : By > 0 ? 0 : N - 1].Key;
		return true;
	}
	if (Side) { FinishTyping(); Nudge = Side; return true; }
	if (Digit != INDEX_NONE)
	{
		if (!bNumber) return false;
		if (Typed.Len() < 3) Typed.AppendInt(Digit);
		TypedAt = FPlatformTime::Seconds();
		return true;
	}
	if (Key == EKeys::BackSpace) { Typed.LeftChopInline(1); TypedAt = FPlatformTime::Seconds(); return true; }
	if (E.IsRepeat()) return false;
	if (Key == EKeys::Enter && !Typed.IsEmpty()) { FinishTyping(); return true; }
	// Space is for talking: from habit it must not start a ride.
	if (Key == EKeys::Enter || (Key == EKeys::SpaceBar && Here && !bNumber)) { bEnter = true; return true; }
	if (Key == EKeys::Escape && !Typed.IsEmpty()) { Typed.Reset(); return true; }
	if (Key == EKeys::Escape && V.Phase == EPhase::Setup) { Focused.Reset(); return true; }
	if ((Key == EKeys::P || Key == EKeys::Escape) && V.Phase == EPhase::Paused) { FinishTyping(); Order(EDo::TogglePause); return true; }
	return false;
}

bool AVibeRideHUD::Focus(const FString& Name, bool bNumber)
{
	Stops.Emplace(Name, bNumber);
	return Focused == Name;
}

bool AVibeRideHUD::EnterIsFree() const
{
	return bEnter && (Focused.IsEmpty() || LastStops.ContainsByPredicate([&](const auto& S) { return S.Key == Focused && S.Value; }));
}

float AVibeRideHUD::Ease(const FString& Name, float Target, float Speed)
{
	float* Value = Eased.Find(GetTypeHash(Name));
	if (!Value) return Eased.Add(GetTypeHash(Name), Target);
	return *Value = FMath::FInterpTo(*Value, Target, FMath::Min(0.1f, float(FApp::GetDeltaTime())), Speed);
}

// ---------------------------------------------------------------- Pieces

namespace
{
	constexpr int32 WordSize = 20;
	constexpr float WordPad = 16;
}

float AVibeRideHUD::WordStep(const FString& Label) const { return P.Measure(Label, WordSize) + WordPad * 2 + 12; }

bool AVibeRideHUD::Word(const FString& Label, float X, float Y, float Align, const FString& Name, bool bKeyboard)
{
	const FString Id = Name.IsEmpty() ? Label : Name;
	const float Width = P.Measure(Label, WordSize) + WordPad * 2, Left = X - Width * Align;
	// A small thing to hit from a saddle: its area is bigger than it looks.
	const FBox2D Box = Area(Left - 2, Y - 28, Width + 4, 56), Shape = Area(Left, Y - 19, Width, 38);
	const bool bFocus = bKeyboard && Focus(Id);
	const float Lit = Ease(Id + TEXT("~"), Under(Box) || bFocus ? 1 : 0, 14);
	P.Round(Shape, 19, FMath::Lerp(Strip, Lift, Lit));
	if (bFocus) P.Ring(Shape, 19, 2, Bright);
	P.Text(Label, Left + WordPad, Y, WordSize, FMath::Lerp(Mid, Bright, Lit));
	return Tapped(Box) || (bFocus && bEnter);
}

void AVibeRideHUD::Card(const FBox2D& Box, const FString& Title, float Radius)
{
	P.Round(Box, Radius, Plate, PlateLow);
	P.Ring(Box, Radius, 1.5f, Edge, EdgeLow);
	P.Text(Title, Box.Min.X + Pad, Box.Min.Y + 38, 22, Bright, EFace::SemiBold);
}

bool AVibeRideHUD::Button(const FString& Label, const FBox2D& Box, bool bMain, bool bKeyboard)
{
	const bool bFocus = bKeyboard && Focus(Label);
	const float Lit = Ease(Label + TEXT("~"), Under(Box) || bFocus ? 1 : 0, 14);
	const float Round = (Box.Max.Y - Box.Min.Y) / 2;
	if (bMain) P.Round(Box, Round, FMath::Lerp(DeepTop, Accent, Lit * 0.4f), FMath::Lerp(Deep, Accent, Lit * 0.4f));
	else P.Round(Box, Round, FMath::Lerp(Strip, Lift, Lit));
	if (bFocus) P.Ring(Box.ExpandBy(5), Round + 5, 2, Bright);
	const FVector2D At = Box.GetCenter();
	P.Text(Label, At.X, At.Y, bMain ? 26 : 22, FMath::Lerp(bMain ? Bright : Mid, Bright, Lit), bMain ? EFace::SemiBold : EFace::Regular, 0.5f);
	return Tapped(Box) || (bFocus && bEnter);
}

void AVibeRideHUD::Gauge(float X, float Y, float Width, float Least, float Most, float Low, float High, float Value, const FLinearColor& Color)
{
	auto At = [&](float Number) { return X + Width * FMath::Clamp((Number - Least) / (Most - Least), 0.f, 1.f); };
	P.Round(Area(X, Y - 3, Width, 6), 3, Line);
	if (High > Low) P.Round(FBox2D(FVector2D(At(Low), Y - 3), FVector2D(FMath::Max(At(High), At(Low) + 6), Y + 3)), 3, Accent);
	// Slim, so that it never hides the wanted part.
	if (Value >= 0) P.Round(Around(FMath::Clamp(At(Value), X + 2.5f, X + Width - 2.5f), Y, 5, 22), 2.5f, Color);
}

bool AVibeRideHUD::Sign(const FString& Name, float X, float Y, float Reach, bool bPlus, bool bCan)
{
	const FBox2D Box = Around(X, Y, Reach, 60);
	const float Lit = Ease(Name, Under(Box) && bCan ? 1 : 0, 14), There = bCan ? 1 : 0.35f;
	const FLinearColor Color = Fade(FMath::Lerp(Mid, Bright, Lit), There);
	P.Round(Around(X, Y, 40, 40), 20, Fade(FMath::Lerp(Strip, Lift, Lit), There));
	P.Rule(FVector2D(X - 6, Y), FVector2D(X + 6, Y), 2, Color);
	if (bPlus) P.Rule(FVector2D(X, Y - 6), FVector2D(X, Y + 6), 2, Color);
	const double Time = FPlatformTime::Seconds();
	if (Tapped(Box)) { Held = Name; RepeatAt = Time + 0.45; return bCan; }
	if (Held != Name || !bDown || !Under(Box) || Time < RepeatAt) return false;
	RepeatAt = Time + 0.09;
	return bCan;
}

void AVibeRideHUD::DrawTargets(const FView& V, float X, float Y, float Width, float Step, bool bRoomy)
{
	const FTargets& T = V.Targets;
	const int32 Gone = V.Phase == EPhase::Paused ? int32(V.Stats.Seconds / 60) + 1 : 1; // a ride cannot become shorter than it already is
	const FNumber All[] = {
		{ TEXT("Minutes"), TEXT("Minutes"), T.Minutes, Gone, 300, 5, 45, false, true, EDo::SetMinutes },
		{ TEXT("Watts"), TEXT("Watts"), T.Watts, 30, 600, 5, 150, false, true, EDo::SetWatts },
		{ TEXT("Rpm from"), T.HasRpm() ? TEXT("Rpm from") : TEXT("Rpm range"), T.HasRpm() ? T.RpmLow : 0, 50, 150, 5, 80, true, true, EDo::SetRpmLow },
		{ TEXT("Rpm to"), TEXT("Rpm to"), T.RpmHigh, 50, 150, 5, 95, true, T.HasRpm(), EDo::SetRpmHigh },
		{ TEXT("Max bpm"), TEXT("Max bpm"), T.MaxBpm, 80, 220, 5, 150, true, true, EDo::SetMaxBpm } };
	for (int32 i = 0; i < UE_ARRAY_COUNT(All); ++i) if (All[i].bShown) DrawNumber(V, All[i], X, Y + i * Step, Width, bRoomy);
}

void AVibeRideHUD::DrawNumber(const FView& V, const FNumber& N, float X, float Y, float Width, bool bRoomy)
{
	const int32 Size = bRoomy ? 34 : 28, Small = bRoomy ? 24 : 21;
	const float Reach = 56, Slot = bRoomy ? 104 : 76, Right = X + Width + 8; // the circles end where the text does
	const float Plus = Right - Reach / 2, Middle = Right - Reach - Slot / 2, Minus = Right - Reach * 1.5f - Slot;
	const bool bOff = N.bOptional && N.Value <= 0, bFocus = Focus(N.Name, true), bTyping = bFocus && !Typed.IsEmpty();
	P.Text(N.Label, X, Y, Small, bFocus ? Bright : Mid);

	const FBox2D Box = Around(Middle, Y, Slot, 60);
	const FString Value = bTyping ? Typed : bOff ? TEXT("off") : FString::FromInt(N.Value);
	const int32 ValueSize = bOff && !bTyping ? Small : Size;
	P.Text(Value, Middle, Y, ValueSize, bOff && !bTyping ? Dim : Under(Box) ? FLinearColor::White : Bright, bOff && !bTyping ? EFace::Regular : EFace::SemiBold, 0.5f);
	if (bFocus) P.Ring(Around(Middle, Y, Slot - 4, 46), 23, 2, Bright);
	if (Tapped(Box)) { Focused = N.Name; Typed.Reset(); }

	const int32 By = Sign(N.Name + TEXT("-"), Minus, Y, Reach, false, !bOff && (N.bOptional || N.Value > N.Least)) ? -1 : Sign(N.Name + TEXT("+"), Plus, Y, Reach, true, bOff || N.Value < N.Most) ? 1 : bFocus ? Nudge : 0;
	if (By)
	{
		// Whole steps, whatever was typed before.
		int32 Next = By > 0 ? (N.Value / N.Step + 1) * N.Step : (FMath::DivideAndRoundUp(N.Value, N.Step) - 1) * N.Step;
		if (bOff) Next = By > 0 ? N.Usual : 0;
		else if (Next < N.Least) Next = N.bOptional ? 0 : N.Least;
		if (!bOff || By > 0) SetNumber(V, N.Do, Next);
	}
}

void AVibeRideHUD::SetNumber(const FView& V, EDo Do, int32 Value)
{
	const FTargets& T = V.Targets;
	switch (Do)
	{
	case EDo::SetMinutes: Order(Do, FMath::Clamp(Value, V.Phase == EPhase::Paused ? int32(V.Stats.Seconds / 60) + 1 : 1, 300)); break;
	case EDo::SetWatts: Order(Do, FMath::Clamp(Value, 30, 600)); break;
	case EDo::SetMaxBpm: Order(Do, Value <= 0 ? 0 : FMath::Clamp(Value, 80, 220)); break;
	default:
		// The two ends come and go together, and never cross.
		if (Value <= 0) { Order(EDo::SetRpmLow, 0); Order(EDo::SetRpmHigh, 0); break; }
		Value = FMath::Clamp(Value, 50, 150);
		if (Do == EDo::SetRpmLow)
		{
			if (!T.HasRpm() || T.RpmHigh < Value) Order(EDo::SetRpmHigh, T.HasRpm() ? Value : FMath::Max(Value, 95));
			Order(EDo::SetRpmLow, Value);
		}
		else
		{
			if (T.RpmLow > Value) Order(EDo::SetRpmLow, Value);
			Order(EDo::SetRpmHigh, Value);
		}
	}
}

void AVibeRideHUD::Settle() { FinishTyping(); Flush(); }

void AVibeRideHUD::FinishTyping()
{
	const FView* V = Now();
	if (V && !Typed.IsEmpty())
	{
		const TPair<const TCHAR*, EDo> All[] = { { TEXT("Minutes"), EDo::SetMinutes }, { TEXT("Watts"), EDo::SetWatts }, { TEXT("Rpm from"), EDo::SetRpmLow }, { TEXT("Rpm to"), EDo::SetRpmHigh }, { TEXT("Max bpm"), EDo::SetMaxBpm } };
		for (const auto& [Name, Do] : All) if (Focused == Name) SetNumber(*V, Do, FCString::Atoi(*Typed));
	}
	Typed.Reset();
}
