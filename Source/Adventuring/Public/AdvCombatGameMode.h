// Adventuring - greybox combat presentation.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "AdvCombatGameMode.generated.h"

/**
 * Greybox combat: spawns a combat director at the world origin and plays one
 * SimData scenario with the isometric camera, mouse controls and debug HUD.
 *
 * Works in any level (it adds a sun if there is none). Pick the fight with URL
 * options, e.g. open the level with ?Scenario=duel_guardian_vs_brute?Seed=7, and pick the
 * heroes with ?Party=berserker,zealot,marksman,sorcerer.
 */
UCLASS()
class ADVENTURING_API AAdvCombatGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AAdvCombatGameMode();

	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	virtual void StartPlay() override;

	UPROPERTY(EditAnywhere, Category = "Combat")
	FName Scenario = TEXT("bandit_ambush_l1");

	UPROPERTY(EditAnywhere, Category = "Combat")
	int64 Seed = 1;

	/**
	 * Heroes in place of the scenario's party, in its placement order (front line first). Empty: the scenario's own.
	 * From the URL: ?Party=guardian,mender,assassin,sorcerer (unit ids, or the subclass names as shorthand).
	 */
	UPROPERTY(EditAnywhere, Category = "Combat")
	TArray<FName> Party;

	/** Solo mode: command only the first hero, the AI plays the companions (M switches in play). URL: ?Control=solo. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bSoloHero = false;

	/** The AI plays the whole party from the start (M cycles in play). URL: ?Control=ai. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bAutoParty = false;

	/** The party keeps HP, injuries, deaths and exhausted cards between fights (R: next fight; AdvReset starts over). URL: ?Attrition=off. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bAttrition = true;

	/** Fights as the balance sim fights them: party-size budget and sites.json encounter tuning. URL: ?Tuned=off. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bTunedEncounters = true;

	/** Roll each hero's deck tiers at the start (the creation roll: d20 + Luck per slot). URL: ?Decks=roll. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bRollDecks = false;

	/** Heroes fight with their active deck from the deck manager (K). URL: ?Decks=preset turns it off. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bUseSavedDecks = true;

	/** Open the world map at the start, from this seed (0: don't). URL: ?World=7. O opens it in play either way. */
	UPROPERTY(EditAnywhere, Category = "World")
	int64 WorldSeed = 0;

	/** ?Terrain=wilds|cave|ruin: fights on generated ground instead of the scenario's map. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	FString Terrain;

	/** ?Walk=off: areas as lists of places instead of walkable zones. */
	UPROPERTY(EditAnywhere, Category = "World")
	bool bWalkableZones = true;

	/** Where the grid is centered. Raise it if the level's floor is above zero. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	FVector BoardLocation = FVector(0.f, 0.f, 2.f);
};
