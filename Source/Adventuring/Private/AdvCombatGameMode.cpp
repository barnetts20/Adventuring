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
	const FString ControlOption = UGameplayStatics::ParseOption(Options, TEXT("Control"));
	if (!ControlOption.IsEmpty())
	{
		bSoloHero = ControlOption.Equals(TEXT("solo"), ESearchCase::IgnoreCase);
		bAutoParty = ControlOption.Equals(TEXT("ai"), ESearchCase::IgnoreCase) || ControlOption.Equals(TEXT("auto"), ESearchCase::IgnoreCase);
	}
	const FString AttritionOption = UGameplayStatics::ParseOption(Options, TEXT("Attrition"));
	if (!AttritionOption.IsEmpty())
	{
		bAttrition = !(AttritionOption.Equals(TEXT("off"), ESearchCase::IgnoreCase) || AttritionOption == TEXT("0"));
	}
	const FString TunedOption = UGameplayStatics::ParseOption(Options, TEXT("Tuned"));
	if (!TunedOption.IsEmpty())
	{
		bTunedEncounters = !(TunedOption.Equals(TEXT("off"), ESearchCase::IgnoreCase) || TunedOption == TEXT("0"));
	}
	const FString DecksOption = UGameplayStatics::ParseOption(Options, TEXT("Decks"));
	if (!DecksOption.IsEmpty())
	{
		bRollDecks = DecksOption.Equals(TEXT("roll"), ESearchCase::IgnoreCase);
		bUseSavedDecks = !DecksOption.Equals(TEXT("preset"), ESearchCase::IgnoreCase);
	}
	const FString WorldOption = UGameplayStatics::ParseOption(Options, TEXT("World"));
	if (!WorldOption.IsEmpty())
	{
		WorldSeed = FMath::Max<int64>(1, FCString::Atoi64(*WorldOption));
	}
	const FString WalkOption = UGameplayStatics::ParseOption(Options, TEXT("Walk"));
	if (!WalkOption.IsEmpty())
	{
		bWalkableZones = !(WalkOption.Equals(TEXT("off"), ESearchCase::IgnoreCase) || WalkOption == TEXT("0"));
	}
	const FString TerrainOption = UGameplayStatics::ParseOption(Options, TEXT("Terrain"));
	if (!TerrainOption.IsEmpty())
	{
		Terrain = TerrainOption;
	}
	const FString PartyOption = UGameplayStatics::ParseOption(Options, TEXT("Party"));
	if (!PartyOption.IsEmpty())
	{
		// Subclass names as shorthand for the hero units in SimData/units.json.
		static const TCHAR* const Shorthand[][2] = {
			{ TEXT("guardian"), TEXT("guardian_warrior") }, { TEXT("berserker"), TEXT("berserker_warrior") },
			{ TEXT("mender"), TEXT("mender_cleric") }, { TEXT("zealot"), TEXT("zealot_cleric") },
			{ TEXT("assassin"), TEXT("assassin_rogue") }, { TEXT("marksman"), TEXT("marksman_rogue") },
			{ TEXT("evoker"), TEXT("evoker_magus") }, { TEXT("enchanter"), TEXT("enchanter_magus") },
			{ TEXT("sorcerer"), TEXT("wild_sorcerer") },
			{ TEXT("warlord"), TEXT("warlord_warrior") }, { TEXT("oracle"), TEXT("oracle_cleric") },
			{ TEXT("trickster"), TEXT("trickster_rogue") },
		};
		TArray<FString> Names;
		PartyOption.ParseIntoArray(Names, TEXT(","), true);
		Party.Reset();
		for (FString Name : Names)
		{
			Name.TrimStartAndEndInline();
			for (const auto& Entry : Shorthand)
			{
				if (Name.Equals(Entry[0], ESearchCase::IgnoreCase))
				{
					Name = Entry[1];
					break;
				}
			}
			Party.Add(FName(*Name));
		}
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
			Director->DefaultParty = Party;
			Director->bDefaultSoloHero = bSoloHero;
			Director->bDefaultAutoParty = bAutoParty;
			Director->bAttrition = bAttrition;
			Director->bTunedEncounters = bTunedEncounters;
			Director->bRollDecks = bRollDecks;
			Director->bUseSavedDecks = bUseSavedDecks;
			Director->bWalkableZones = bWalkableZones;
			Director->Terrain = Terrain;
			if (WorldSeed > 0)
			{
				Director->WorldSeed = WorldSeed;
				Director->bOpenWorldOnStart = true;
			}
			Director->FinishSpawning(FTransform(FRotator::ZeroRotator, BoardLocation));
		}
	}
	Super::StartPlay();
}
