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
 * options, e.g. open the level with ?Scenario=duel_guardian_vs_brute?Seed=7.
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

	/** Where the grid is centered. Raise it if the level's floor is above zero. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	FVector BoardLocation = FVector(0.f, 0.f, 2.f);
};
