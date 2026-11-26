// Adventuring - greybox combat presentation.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "AdvCombatPlayerController.generated.h"

class AAdvCameraPawn;
class AAdvCombatDirector;
struct FAdvHudButton;
struct FSimCommand;

/**
 * Turns mouse and keyboard into sim commands for the party member whose turn it
 * is, and drives the camera. Input is polled each frame (no input assets needed
 * for the greybox).
 *
 * Mouse: left click a blue tile to walk there, a red enemy to attack it, or a
 * card then its target; right click cancels a card. Keys: see the help panel.
 */
UCLASS()
class ADVENTURING_API AAdvCombatPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AAdvCombatPlayerController();

	virtual void BeginPlay() override;
	virtual void PlayerTick(float DeltaTime) override;

	// ---- Read by the HUD ----
	bool HasHoverTile() const { return bHasHoverTile; }
	FIntPoint GetHoverTile() const { return HoverTile; }
	FName GetSelectedCard() const { return SelectedCard; }
	const FString& GetHoverInfo() const { return HoverInfo; }
	bool IsHelpVisible() const { return bShowHelp; }
	/** Debug view of the enemies' committed intents (I). Players will normally see them only through Premonition. */
	bool AreIntentsVisible() const { return bShowIntents; }

	/** Called by the HUD's buttons and number keys. */
	void SelectCard(int32 HandIndex);

private:
	AAdvCombatDirector* GetDirector();
	AAdvCameraPawn* GetCameraPawn() const;

	void UpdateCamera(float DeltaTime);
	void UpdateHover();
	void UpdateHighlightsAndInfo();
	void HandleKeys();
	void HandleMouse();
	void HandleHudButton(const FAdvHudButton& Button);
	void HandleWorldClick();
	void Submit(const FSimCommand& Command);

	TWeakObjectPtr<AAdvCombatDirector> CachedDirector;

	bool bHasHoverTile = false;
	FIntPoint HoverTile = FIntPoint(-1, -1);
	FName SelectedCard;
	FString HoverInfo;
	bool bShowHelp = true;
	bool bShowIntents = false;
	int32 LastFocusCounter = -1;
	bool bCameraPlaced = false;

	// Recomputed every frame from the sim for the commanded unit.
	TArray<FIntPoint> MoveTiles;
	TArray<FIntPoint> AttackTiles;
	TArray<FIntPoint> CardTiles;
	TArray<int32> CardUnitTargets;
	TArray<FIntPoint> PathPreview;
};
