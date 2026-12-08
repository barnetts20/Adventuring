// Adventuring - greybox combat presentation.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "SimDelivery.h"
#include "SimGeo.h"
#include "SimPathfinding.h"
#include "AdvCombatPlayerController.generated.h"

class AAdvCameraPawn;
class AAdvCombatDirector;
struct FAdvHudButton;
struct FSimCommand;
class SAdvDeckManager;
class SAdvWorldMap;
class SWidget;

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
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** K: the deck manager screen. Fight input pauses while it is open. */
	void OpenDeckScreen();

	/** Console: forget the carried party and start the next fight with fresh heroes. */
	UFUNCTION(Exec)
	void AdvReset();
	/** Console: a short rest for the carried party (1d4 exhausted cards back each, some HP; 2 a day). */
	UFUNCTION(Exec)
	void AdvShortRest();
	/** Console: a long rest (camp): full HP, an injury healed, every card back, a new day. */
	UFUNCTION(Exec)
	void AdvLongRest();
	/** Console: print the party's HP, injuries and exhausted cards. */
	UFUNCTION(Exec)
	void AdvParty();
	/** Console: control mode, all (you play every hero), solo (one hero, AI companions) or ai (the AI plays all). */
	UFUNCTION(Exec)
	void AdvControl(const FString& Mode);
	/** Console: 1 keeps the party's condition between fights, 0 starts every fight fresh. */
	UFUNCTION(Exec)
	void AdvAttrition(int32 bOn);
	/** Console: 1 fights as the balance sim does (party size, sites.json tuning), 0 the scenario as written. */
	UFUNCTION(Exec)
	void AdvTuned(int32 bOn);
	/** Console: fight on generated ground, wilds, cave or ruin (off: the scenario's map). Restarts the fight. */
	UFUNCTION(Exec)
	void AdvTerrain(const FString& Kind);
	/** Console: collision traces 0 off, 1 fade after a couple of seconds (default), 2 hold on screen until AdvTracesClear. */
	UFUNCTION(Exec)
	void AdvTraces(int32 Mode);
	/** Console: wipe the traces on screen. */
	UFUNCTION(Exec)
	void AdvTracesClear();
	void CloseDeckScreen();
	bool IsDeckScreenOpen() const { return DeckScreen.IsValid(); }

	/** O: the world map screen (world map step 3). Fight input pauses while it is open. */
	void OpenWorldMap();
	void CloseWorldMap();
	bool IsWorldMapOpen() const { return WorldMap.IsValid(); }
	/** Console: open the world map (starts the world from WorldSeed the first time). */
	UFUNCTION(Exec)
	void AdvWorld();
	/** Console: a new world from a seed; the carried party goes along. */
	UFUNCTION(Exec)
	void AdvWorldNew(int32 NewSeed);
	/** Console: a new world campaign with a generated story (shape, threats, side situations, a hook per hero); AdvSaga 1234 for a seed. */
	UFUNCTION(Exec)
	void AdvSaga(int32 NewSeed);
	/** Console: print the generated story's summary (shape, tone, threats, side situations, personal hooks). */
	UFUNCTION(Exec)
	void AdvSagaInfo();
	/** Console (debug): set the world party's level (1-20); zones' danger and fight levels follow it. */
	UFUNCTION(Exec)
	void AdvPartyLevel(int32 Level);
	/** Console: each known zone's danger and fight level now. */
	UFUNCTION(Exec)
	void AdvDanger();
	/** Console: a new world campaign with the hand-written Missing Folk story (seed optional). */
	UFUNCTION(Exec)
	void AdvMissingFolk(int32 NewSeed);
	/** Console: put every zone and route on the party's map (debug). */
	UFUNCTION(Exec)
	void AdvWorldReveal();
	/** Console: skip the pending world fight as a win (debug). */
	UFUNCTION(Exec)
	void AdvWorldSkip();
	/** Console: hours of travel the map plays per second (default 2). */
	UFUNCTION(Exec)
	void AdvWorldSpeed(float HoursPerSecond);
	/** Console: print the world journal to the log. */
	UFUNCTION(Exec)
	void AdvWorldLog();
	/** Console: save the world campaign and party ("Campaign" slot; AdvSave auto writes the autosave slot). */
	UFUNCTION(Exec)
	void AdvSave(const FString& Slot);
	/** Console: load a saved campaign ("Campaign" slot; AdvLoad auto loads the last autosave). */
	UFUNCTION(Exec)
	void AdvLoad(const FString& Slot);
	/** Console: print the profile: campaigns played, legacy items and unlocks. */
	UFUNCTION(Exec)
	void AdvProfile();
	/** Console: after the epilogue (the main vow fulfilled), "end" closes the campaign, "continue" plays on (below level 20). */
	UFUNCTION(Exec)
	void AdvEpilogue(const FString& Choice);
	/** Console: set a hero's personality trait, e.g. AdvHeroTrait Brakka courage 3 (-3 to 3; flavour only). */
	UFUNCTION(Exec)
	void AdvHeroTrait(const FString& Hero, const FString& Axis, int32 Value);
	/** Console: set a hero's background, e.g. AdvHeroBackground Brakka soldier (npcs.json "backgrounds"; no background lists them). */
	UFUNCTION(Exec)
	void AdvHeroBackground(const FString& Hero, const FString& Background);
	/** Console: end the world campaign here; it is recorded as abandoned and the party is kept in the profile. */
	UFUNCTION(Exec)
	void AdvEndCampaign();

	// ---- Read by the HUD ----
	/** The board point under the cursor (sim metres). */
	bool HasHoverPoint() const { return bHasHoverPoint; }
	FSimPos GetHoverPoint() const { return HoverPoint; }
	FName GetSelectedCard() const { return SelectedCard; }
	/** The class basic action being aimed (Mind Spike, Haste...) or collecting discards (Tempt Fate), if any. */
	FName GetSelectedBasicAction() const { return SelectedBasicAction; }
	/** Collecting discards for the selected basic action: hand clicks and 1-9 mark cards instead of picking them. */
	bool IsPickingDiscards() const;
	bool IsMarkedForDiscard(int32 HandIndex) const { return DiscardMarks.Contains(HandIndex); }
	int32 GetDiscardCount() const { return DiscardMarks.Num(); }
	/** Extra Mana (Overchannel) or Faith (Righteous Smite) to put into the next attack or card. */
	int32 GetEmpower() const { return Empower; }
	/** Picking a target for an aimed Fury action: the Guardian's Taunting Throw (G, then click an enemy) or the Warlord's Press the Attack (an ally). */
	bool IsAimingFuryThrow() const { return bAimingFuryThrow; }
	/** T: picking a direction to face (click anywhere; costs SimFormulas::FaceMoveCost of movement). */
	bool IsAimingFace() const { return bAimingFace; }
	/** T / the HUD button: start (or cancel) picking a direction to face. */
	void ToggleAimFace();
	const FString& GetHoverInfo() const { return HoverInfo; }
	bool IsHelpVisible() const { return bShowHelp; }
	/** Debug view of the enemies' committed intents (I). Players will normally see them only through Premonition. */
	bool AreIntentsVisible() const { return bShowIntents; }

	/** Called by the HUD's buttons and number keys. */
	void SelectCard(int32 HandIndex);
	/** The unit's Index-th basic action (Z X C V): use it, start aiming it, or (Tempt Fate, second press) confirm it. */
	void UseBasicAction(int32 Index);
	/** [ and ]: change the empower amount, clamped to what the unit could spend. */
	void AdjustEmpower(int32 Delta);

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
	/**
	 * The world screen over a walkable zone: the camera moves as in a fight, the mouse walks the party (a person: walk up
	 * and talk), V takes the roofs off, Space stops, O or Escape closes the screen.
	 */
	void HandleZoneInput(float DeltaTime);
	/** The world screen's keyboard and mouse: the zone (game and UI, the viewport has the keys) or the map (UI only). */
	void ApplyWorldInputMode(bool bZone);
	void Submit(const FSimCommand& Command);
	/** Drops any selected card, basic action, discard marks and Taunting Throw aim. */
	void ClearSelection();
	/** M / the HUD button: all heroes, or one hero with AI companions. */
	void ToggleControlMode();
	/** G / the HUD button: Fury Strike right away, or start (or cancel) aiming Taunting Throw. */
	void UseFuryAction(int32 UnitId);

	TWeakObjectPtr<AAdvCombatDirector> CachedDirector;

	/** The fight's mouse and keyboard setup (game and UI, cursor shown), also restored when the deck screen closes. */
	void ApplyGameInputMode();
	/** The deck screen's "Restart fight with active decks". */
	void RestartWithDecks();

	TSharedPtr<SAdvWorldMap> WorldMap;
	TSharedPtr<SWidget> WorldMapHost;
	bool bWorldOpenedOnStart = false;
	/** The world screen is showing a walkable zone (its input mode is set for it). */
	bool bZoneInput = false;

	TSharedPtr<SAdvDeckManager> DeckScreen;
	/** The viewport's handle on DeckScreen. */
	TSharedPtr<SWidget> DeckScreenHost;

	bool bHasHoverPoint = false;
	FSimPos HoverPoint = FSimPos::Unset();
	FName SelectedCard;
	/** The selected card's picks so far (deck rework): targets per missile or arrow, or Trick Shot's enemy. */
	TArray<int32> PickedIds;
	/** A Point-pick card's leap point (Disengaging Shot), once clicked. */
	FSimPos PickedPoint = FSimPos::Unset();
	FName SelectedBasicAction;
	/** Hand indices marked for the selected basic action's discards. */
	TArray<int32> DiscardMarks;
	int32 Empower = 0;
	bool bAimingFuryThrow = false;
	bool bAimingFace = false;
	FString HoverInfo;
	bool bShowHelp = true;
	bool bShowIntents = false;
	int32 LastFocusCounter = -1;
	bool bCameraPlaced = false;

	// Recomputed every frame from the sim for the commanded unit.
	/** Enemies the basic attack reaches from where the unit stands. */
	TArray<int32> AttackTargets;
	/** Units the aimed card can target. */
	TArray<int32> CardUnitTargets;
	/** The aimed point card (or basic action) can be played at HoverPoint. */
	bool bHoverAimValid = false;
	/** Why it can't, for the hover text. */
	FString HoverAimError;
	/** The aim preview's odds for the hover text (aimed cards). */
	FString HoverAimPreviewText;
	/** Walk preview to the hover spot (waypoints, the start left out), its end and cost. Empty: no walk there. */
	TArray<FSimPos> PathPreview;
	FSimPos PathGoal = FSimPos::Unset();
	double PathCost = 0.0;

	/**
	 * The commanded unit's movement map, rebuilt only when the board changes (a cheap fingerprint of units, movement
	 * left and terrain), since the 0.5 m lattice is too much work to redo every frame.
	 */
	FSimPathMap PathMap;
	uint32 PathMapKey = 0;
	bool bHasPathMap = false;
	TArray<FSimPos> MoveCells;

	/**
	 * Aim preview (collision combat): the sampled odds of the aimed card at the cursor, or of the basic attack on the
	 * hovered unit. Sampling a few hundred casts is too much for every frame, so it is kept until the aim, the card or
	 * the board changes.
	 */
	FSimCastPreview AimPreview;
	uint32 AimPreviewKey = 0;
	bool bHasAimPreview = false;
	/** AimPreview for this question, recomputed only when the fingerprint changes. Card null: the basic attack on Target. */
	const FSimCastPreview& GetAimPreview(const FSimState& State, const FSimContent& Content, const FSimUnit& Unit, const FSimCardDef* Card,
		const FSimUnit* Target, const FSimPos& Aim);
};
