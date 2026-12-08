// Adventuring - greybox combat presentation.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "AdvCombatHUD.generated.h"

class AAdvCombatDirector;
class AAdvCombatPlayerController;
class UFont;

enum class EAdvHudAction : uint8
{
	None,
	Card,
	EndTurn,
	Brace,
	FuryAction,
	/** Index: which of the unit's basic actions. */
	BasicAction,
	EmpowerDown,
	EmpowerUp,
	AutoParty,
	ControlMode,
	Face,
	DecisionOption,
	DecisionPass,
	Restart,
};

/** A clickable area drawn last frame. */
struct FAdvHudButton
{
	FVector2D Min = FVector2D::ZeroVector;
	FVector2D Max = FVector2D::ZeroVector;
	EAdvHudAction Action = EAdvHudAction::None;
	int32 Index = INDEX_NONE;
};

/**
 * Debug-quality combat UI drawn straight to the canvas: turn order, the
 * commanded unit, its hand, action buttons, reaction prompts, the combat log,
 * hover info and floating combat text. No assets needed; replace with UMG later.
 */
UCLASS()
class ADVENTURING_API AAdvCombatHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;

	/** The button under a screen position (from last frame's layout), if any. */
	bool HitTest(const FVector2D& ScreenPosition, FAdvHudButton& OutButton) const;

private:
	void DrawTurnOrder(const AAdvCombatDirector& Director, float& Y);
	void DrawUnitPanel(const AAdvCombatDirector& Director, int32 UnitId, float X, float Y);
	void DrawHand(const AAdvCombatDirector& Director, const AAdvCombatPlayerController& Controller, int32 UnitId);
	void DrawActionButtons(const AAdvCombatDirector& Director, int32 UnitId);
	void DrawDecision(const AAdvCombatDirector& Director);
	void DrawLog(const AAdvCombatDirector& Director);
	void DrawFloatingTexts(const AAdvCombatDirector& Director);
	void DrawHoverInfo(const AAdvCombatPlayerController& Controller);
	void DrawHelp(const AAdvCombatPlayerController& Controller);
	void DrawCenteredBanner(const FString& Text, const FLinearColor& Color, float Y);

	void Box(float X, float Y, float W, float H, const FLinearColor& Fill, const FLinearColor& Border = FLinearColor::Transparent);
	void Text(const FString& Text, float X, float Y, const FLinearColor& Color = FLinearColor::White, UFont* Font = nullptr, float Scale = 1.f);
	FVector2D Measure(const FString& Text, UFont* Font = nullptr, float Scale = 1.f);
	void Wrap(const FString& Text, float MaxWidth, UFont* Font, float Scale, TArray<FString>& OutLines);
	void AddButton(float X, float Y, float W, float H, EAdvHudAction Action, int32 Index = INDEX_NONE);
	/** Draws a labeled button and registers it. */
	void Button(const FString& Label, float X, float Y, float W, float H, EAdvHudAction Action, int32 Index, bool bEnabled, bool bHighlighted = false);

	TArray<FAdvHudButton> Buttons;
	float UIScale = 1.f;
};
