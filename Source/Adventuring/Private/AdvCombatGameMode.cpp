// Adventuring - greybox combat presentation.

#include "AdvCombatGameMode.h"

#include "AdvCameraPawn.h"
#include "AdvCombatDirector.h"
#include "AdvCombatHUD.h"
#include "AdvCombatPlayerController.h"
#include "Engine/World.h"
#include "Kismet/GameplayStatics.h"

AAdvCombatGameMode::AAdvCombatGameMode()
{
	DefaultPawnClass = AAdvCameraPawn::StaticClass();
	PlayerControllerClass = AAdvCombatPlayerController::StaticClass();
	HUDClass = AAdvCombatHUD::StaticClass();
}

void AAdvCombatGameMode::InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage)
{
	Super::InitGame(MapName, Options, ErrorMessage);

	const FString ScenarioOption = UGameplayStatics::ParseOption(Options, TEXT("Scenario"));
	if (!ScenarioOption.IsEmpty())
	{
		Scenario = FName(*ScenarioOption);
	}
	const FString SeedOption = UGameplayStatics::ParseOption(Options, TEXT("Seed"));
	if (!SeedOption.IsEmpty())
	{
		Seed = FCString::Atoi64(*SeedOption);
	}
}

void AAdvCombatGameMode::StartPlay()
{
	if (!AAdvCombatDirector::Find(GetWorld()))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Params.bDeferConstruction = true;
		AAdvCombatDirector* Director = GetWorld()->SpawnActor<AAdvCombatDirector>(BoardLocation, FRotator::ZeroRotator, Params);
		if (Director)
		{
			Director->DefaultScenario = Scenario;
			Director->DefaultSeed = Seed;
			Director->FinishSpawning(FTransform(FRotator::ZeroRotator, BoardLocation));
		}
	}
	Super::StartPlay();
}
