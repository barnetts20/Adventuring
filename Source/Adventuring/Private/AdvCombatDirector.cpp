// Adventuring - greybox combat presentation.

#include "AdvCombatDirector.h"
#include "AdvCampaignSaveGame.h"

#include "AdvDeckSaveGame.h"
#include "AdvUnitActor.h"
#include "AdvZoneView.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/DirectionalLight.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "SimArea.h"
#include "SimFormulas.h"
#include "SimChecks.h"
#include "SimContentLoader.h"
#include "SimDebugText.h"
#include "SimRng.h"
#include "SimTerrainGen.h"
#include "SimTypes.h"
#include "SimUnit.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogAdvCombat, Log, All);

namespace
{
	// Tile layers, in TileLayers order.
	constexpr int32 AdvTileOpen = 0;
	constexpr int32 AdvTileDifficult = 1;
	constexpr int32 AdvTileLowWall = 2;
	constexpr int32 AdvTileWall = 3;
	// Generated geometry (phase 4): 0.5 m rock cells, wall segments, low wall segments, solid shapes, trees.
	constexpr int32 AdvTileRock = 4;
	constexpr int32 AdvTileWallSegment = 5;
	constexpr int32 AdvTileLowSegment = 6;
	constexpr int32 AdvTileSolid = 7;
	constexpr int32 AdvTileTree = 8;
	constexpr int32 AdvTileLayerCount = 9;

	// Highlight layers, in HighlightLayers order.
	constexpr int32 AdvHighlightMove = 0;
	constexpr int32 AdvHighlightPath = 1;
	constexpr int32 AdvHighlightTarget = 2;
	constexpr int32 AdvHighlightHover = 3;
	constexpr int32 AdvHighlightReach = 4;
	constexpr int32 AdvHighlightArea = 5;
	constexpr int32 AdvHighlightLayerCount = 6;

	/** Height of the floor plates; their top is the grid's walking surface. */
	constexpr float AdvPlateHeight = 10.f;
	constexpr int32 AdvMaxLogLines = 300;
	constexpr int32 AdvMaxAiCommandsPerTurn = 24;
	constexpr int32 AdvMaxDecisionsPerCommand = 32;
}

AAdvCombatDirector::AAdvCombatDirector()
{
	PrimaryActorTick.bCanEverTick = true;

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderFinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> MaterialFinder(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	CubeMesh = CubeFinder.Object;
	CylinderMesh = CylinderFinder.Object;
	BaseMaterial = MaterialFinder.Object;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	const TCHAR* TileNames[AdvTileLayerCount] = { TEXT("TilesOpen"), TEXT("TilesDifficult"), TEXT("TilesLowWall"), TEXT("TilesWall"),
		TEXT("TerrainRock"), TEXT("TerrainWalls"), TEXT("TerrainLowWalls"), TEXT("TerrainSolids"), TEXT("TerrainTrees") };
	for (int32 Index = 0; Index < AdvTileLayerCount; ++Index)
	{
		UInstancedStaticMeshComponent* Layer = MakeLayer(TileNames[Index]);
		// Boulders, pillars, rubble and trees are drawn as cylinders round their outlines.
		if (Index == AdvTileSolid || Index == AdvTileTree)
		{
			Layer->SetStaticMesh(CylinderMesh);
		}
		TileLayers.Add(Layer);
	}
	const TCHAR* HighlightNames[AdvHighlightLayerCount] = { TEXT("HighlightMove"), TEXT("HighlightPath"), TEXT("HighlightTarget"),
		TEXT("HighlightHover"), TEXT("HighlightReach"), TEXT("HighlightArea") };
	for (int32 Index = 0; Index < AdvHighlightLayerCount; ++Index)
	{
		UInstancedStaticMeshComponent* Layer = MakeLayer(HighlightNames[Index]);
		Layer->SetCastShadow(false);
		// Targets and the hover spot are unit footprints: discs.
		if (Index == AdvHighlightTarget || Index == AdvHighlightHover)
		{
			Layer->SetStaticMesh(CylinderMesh);
		}
		HighlightLayers.Add(Layer);
	}
}

UInstancedStaticMeshComponent* AAdvCombatDirector::MakeLayer(const TCHAR* Name)
{
	UInstancedStaticMeshComponent* Layer = CreateDefaultSubobject<UInstancedStaticMeshComponent>(Name);
	Layer->SetupAttachment(Root);
	Layer->SetStaticMesh(CubeMesh);
	Layer->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	return Layer;
}

void AAdvCombatDirector::SetLayerColor(UInstancedStaticMeshComponent* Layer, const FLinearColor& Color)
{
	if (!Layer || !BaseMaterial)
	{
		return;
	}
	UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(BaseMaterial, this);
	Material->SetVectorParameterValue(TEXT("Color"), Color);
	Layer->SetMaterial(0, Material);
}

AAdvCombatDirector* AAdvCombatDirector::Find(const UWorld* World)
{
	if (!World)
	{
		return nullptr;
	}
	for (TActorIterator<AAdvCombatDirector> It(const_cast<UWorld*>(World)); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

void AAdvCombatDirector::BeginPlay()
{
	Super::BeginPlay();

	SetLayerColor(TileLayers[AdvTileOpen], FLinearColor(0.40f, 0.40f, 0.38f));
	SetLayerColor(TileLayers[AdvTileDifficult], FLinearColor(0.30f, 0.20f, 0.10f));
	SetLayerColor(TileLayers[AdvTileLowWall], FLinearColor(0.55f, 0.45f, 0.30f));
	SetLayerColor(TileLayers[AdvTileWall], FLinearColor(0.15f, 0.15f, 0.17f));
	SetLayerColor(TileLayers[AdvTileRock], FLinearColor(0.22f, 0.19f, 0.16f));
	SetLayerColor(TileLayers[AdvTileWallSegment], FLinearColor(0.42f, 0.40f, 0.36f));
	SetLayerColor(TileLayers[AdvTileLowSegment], FLinearColor(0.55f, 0.45f, 0.30f));
	SetLayerColor(TileLayers[AdvTileSolid], FLinearColor(0.33f, 0.31f, 0.29f));
	SetLayerColor(TileLayers[AdvTileTree], FLinearColor(0.12f, 0.30f, 0.10f));

	SetLayerColor(HighlightLayers[AdvHighlightMove], FLinearColor(0.10f, 0.30f, 0.80f));
	SetLayerColor(HighlightLayers[AdvHighlightPath], FLinearColor(0.20f, 0.90f, 1.00f));
	SetLayerColor(HighlightLayers[AdvHighlightTarget], FLinearColor(0.90f, 0.15f, 0.10f));
	SetLayerColor(HighlightLayers[AdvHighlightHover], FLinearColor(1.00f, 0.85f, 0.10f));
	SetLayerColor(HighlightLayers[AdvHighlightReach], FLinearColor(0.85f, 0.90f, 1.00f));
	SetLayerColor(HighlightLayers[AdvHighlightArea], FLinearColor(1.00f, 0.50f, 0.10f));

	EnsureLighting();
	bSoloHero = bDefaultSoloHero;
	bAutoParty = bDefaultAutoParty;
	StartFight(DefaultScenario, DefaultSeed);
}

void AAdvCombatDirector::EnsureLighting()
{
	// Works in an empty level too: add a sun if the map has none.
	for (TActorIterator<ADirectionalLight> It(GetWorld()); It; ++It)
	{
		return;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	GetWorld()->SpawnActor<ADirectionalLight>(FVector(0.f, 0.f, 1000.f), FRotator(-50.f, 35.f, 0.f), Params);
}

// ---------------------------------------------------------------------------------------------
// Fight lifecycle

bool AAdvCombatDirector::StartFight(FName InScenarioId, int64 InSeed)
{
	ClearBoard();
	bReady = false;
	Errors.Reset();
	Log.Reset();
	FloatingTexts.Reset();
	TraceMarks.Reset();
	AiCommandsThisTurn.Reset();
	bHasPendingDecision = false;
	ControlledUnitId = INDEX_NONE;
	ScenarioId = InScenarioId;
	Seed = InSeed;
	bWorldFight = false; // StartWorldFight sets it again after this
	FightEvents.Reset();
	RecoveryLines.Reset();
	bCampaignFight = false;
	bFightFinished = false;
	if (!bAttrition || (bHasParty && Party.IsWiped()))
	{
		bHasParty = false;
	}

	Content = FSimContent();
	const FString DataDir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
	if (!FSimContentLoader::LoadFromDirectory(DataDir, Content, Errors))
	{
		for (const FString& Error : Errors)
		{
			UE_LOG(LogAdvCombat, Error, TEXT("%s"), *Error);
		}
		ShowToast(TEXT("SimData failed to load; see the output log"), 10.f);
		return false;
	}

	if (!bSitesLoaded)
	{
		TArray<FString> SiteErrors;
		bSitesLoaded = FSimSiteTemplates::LoadFromDirectory(DataDir, Sites, SiteErrors);
		for (const FString& Error : SiteErrors)
		{
			UE_LOG(LogAdvCombat, Warning, TEXT("sites.json: %s"), *Error);
		}
	}

	State = FSimState();
	// A carried party fights as it stands: its living heroes, in its order.
	const TArray<FName> FightParty = bHasParty ? Party.LivingTemplateIds() : DefaultParty;
	if (!FSimScenarioBuilder::Build(Content, ScenarioId, static_cast<uint64>(Seed), FightParty, State, Errors))
	{
		for (const FString& Error : Errors)
		{
			UE_LOG(LogAdvCombat, Error, TEXT("%s"), *Error);
		}
		ShowToast(FString::Printf(TEXT("Scenario '%s' failed to build"), *ScenarioId.ToString()), 10.f);
		return false;
	}
	if (bUseSavedDecks)
	{
		// The deck manager's active decks (K). A slot that no longer fits keeps the preset's card.
		TArray<FString> DeckErrors;
		UAdvDeckSaveGame::LoadOrCreate()->ApplyActiveDecks(Content, State, DeckErrors);
		for (const FString& Error : DeckErrors)
		{
			UE_LOG(LogAdvCombat, Warning, TEXT("%s"), *Error);
		}
		if (DeckErrors.Num() > 0)
		{
			ShowToast(TEXT("A saved deck has cards that no longer fit; see the output log"), 6.f);
		}
	}
	if (bRollDecks)
	{
		// The creation roll, one seeded stream per hero (the deck is shuffled when combat starts). With attrition the roll
		// is the party's: same seed and hero slot every fight, so its exhausted cards stay cards of the deck it holds.
		const uint64 RollSeed = bAttrition ? (bHasParty ? Party.Seed : static_cast<uint64>(Seed)) : static_cast<uint64>(Seed);
		int32 Ordinal = 0;
		for (FSimUnit& Unit : State.Units)
		{
			if (Unit.bHero && Unit.Team == ESimTeam::Party && !Unit.bIllusion)
			{
				int32 Slot = Ordinal++;
				if (bHasParty)
				{
					Slot = Party.Heroes.IndexOfByPredicate([&Unit](const FSimHeroState& Hero) { return Hero.TemplateId == Unit.TemplateId; });
				}
				const uint64 Stream = bAttrition ? 7000 + static_cast<uint64>(FMath::Max(0, Slot)) : 7000 + static_cast<uint64>(Unit.Id);
				FSimRng DeckRng(RollSeed, Stream);
				FSimUnitFactory::RollStartingDeck(Content, Unit, DeckRng);
			}
		}
	}
	if (!PrepareCampaignFight())
	{
		ShowToast(TEXT("The party couldn't be set up for this fight; see the output log"), 8.f);
	}
	if (!Terrain.IsEmpty() && !Terrain.Equals(TEXT("off"), ESearchCase::IgnoreCase))
	{
		// Generated ground in place of the scenario's map (?Terrain=wilds|cave|ruin, AdvTerrain).
		FSimTerrainParams TerrainParams;
		FString TerrainError;
		if (!SimTerrainGen::ParseKind(Terrain, TerrainParams.Kind))
		{
			ShowToast(FString::Printf(TEXT("Unknown terrain '%s' (wilds, cave, ruin or off)"), *Terrain), 6.f);
		}
		else if (!SimTerrainGen::ApplyToFight(State, TerrainParams, static_cast<uint64>(Seed) * 31 + 7, TerrainError))
		{
			UE_LOG(LogAdvCombat, Warning, TEXT("Terrain: %s"), *TerrainError);
			ShowToast(FString::Printf(TEXT("Terrain failed, fighting on the scenario's map: %s"), *TerrainError), 6.f);
		}
	}

	BuildBoard();

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	for (const FSimUnit& Unit : State.Units)
	{
		AAdvUnitActor* Actor = GetWorld()->SpawnActor<AAdvUnitActor>(SimToWorld(Unit.Position), FRotator::ZeroRotator, Params);
		if (Actor)
		{
			Actor->Setup(Unit, GetUnitsPerMetre());
			UnitActors.Add(Unit.Id, Actor);
		}
	}

	// Solo mode keeps its hero across restarts while that unit is still a hero; otherwise the first one.
	const FSimUnit* KeptHero = State.FindUnit(HeroUnitId);
	if (!KeptHero || KeptHero->Team != ESimTeam::Party)
	{
		HeroUnitId = INDEX_NONE;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.Team == ESimTeam::Party)
			{
				HeroUnitId = Unit.Id;
				break;
			}
		}
	}

	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);
	bReady = true;
	HandleEvents(FSimCommand(), Events);
	Log.Add(FString::Printf(TEXT("Scenario %s, seed %lld"), *ScenarioId.ToString(), Seed));
	AiCooldown = AiStepSeconds;
	return true;
}

void AAdvCombatDirector::Restart(bool bNewSeed)
{
	StartFight(ScenarioId, bNewSeed ? Seed + 1 : Seed);
	if (bHasParty && Party.Day >= 1)
	{
		ShowToast(FString::Printf(TEXT("Next fight (seed %lld): day %d, short rests %d/%d. AdvShortRest, AdvLongRest, AdvReset in the console"),
			Seed, Party.Day, FMath::Max(0, FightRules.ShortRestsPerDay - Party.ShortRestsToday), FightRules.ShortRestsPerDay), 5.f);
	}
	else
	{
		ShowToast(FString::Printf(TEXT("Restarted: seed %lld"), Seed));
	}
}

// ---------------------------------------------------------------------------------------------
// Attrition between fights

int32 AAdvCombatDirector::FindHeroUnit(FName TemplateId) const
{
	for (const FSimUnit& Unit : State.Units)
	{
		if (Unit.bHero && Unit.Team == ESimTeam::Party && !Unit.bIllusion && Unit.TemplateId == TemplateId)
		{
			return Unit.Id;
		}
	}
	return INDEX_NONE;
}

FSimCampaignRules AAdvCombatDirector::MakeFightRules(int32 Level) const
{
	FSimCampaignRules Rules;
	Rules.CampSupplyCost = 0; // the greybox has no supplies yet: every camp is a fed one
	if (!bTunedEncounters)
	{
		// The scenario as written: no campaign difficulty, no party-size budget.
		Rules.EnemyHPPercent = 100;
		Rules.EnemiesRemoved = 0;
		Rules.PartySize = 0;
		return Rules;
	}
	// As the balance sim fights it: the party's starting size sets the enemy budget, sites.json tunes the encounter.
	Rules.PartySize = bHasParty ? Party.Heroes.Num() : 0;
	if (bSitesLoaded)
	{
		Rules = Sites.TunedRules(ScenarioId, Rules, Level);
	}
	return Rules;
}

bool AAdvCombatDirector::PrepareCampaignFight()
{
	int32 Level = 1;
	TArray<FName> Heroes;
	for (const FSimUnit& Unit : State.Units)
	{
		if (Unit.bHero && Unit.Team == ESimTeam::Party && !Unit.bIllusion)
		{
			Heroes.Add(Unit.TemplateId);
			Level = FMath::Max(Level, Unit.Level);
		}
	}
	if (!bHasParty)
	{
		TArray<FString> PartyErrors;
		FSimCampaignRules Rules;
		Rules.CampSupplyCost = 0;
		if (!SimCampaign::CreateParty(Content, Heroes, Level, static_cast<uint64>(Seed), 0, Rules, Party, PartyErrors))
		{
			for (const FString& Error : PartyErrors)
			{
				UE_LOG(LogAdvCombat, Warning, TEXT("Attrition off for this fight: %s"), *Error);
			}
			return false;
		}
		bHasParty = true;
		PartyLevel = Level;
	}
	FightRules = MakeFightRules(PartyLevel);
	FString Error;
	if (!SimCampaign::ApplyToFight(Party, FightRules, State, Error))
	{
		UE_LOG(LogAdvCombat, Warning, TEXT("Attrition off for this fight: %s"), *Error);
		bHasParty = false;
		return false;
	}
	bCampaignFight = true;
	return true;
}

void AAdvCombatDirector::FinishCampaignFight(ESimTeam Winner)
{
	if (!bCampaignFight || bFightFinished)
	{
		return;
	}
	bFightFinished = true;
	RecoveryLines.Reset();

	TArray<int32> HPBefore;
	FSimAfterFight After = SimCampaign::ReadFromFight(Party, FightRules, State, Winner);
	for (const FSimHeroState& Hero : Party.Heroes)
	{
		HPBefore.Add(Hero.HP);
	}
	const int32 Exhausted = SimCampaign::ExhaustPlayedCards(Party, FightRules, State, FightEvents);
	SimCampaign::AfterBattleHealing(Party, FightRules, Content, State, After);

	RecoveryLines.Add(Winner == ESimTeam::Party ? TEXT("Recovery") : TEXT("Aftermath"));
	if (After.RecoveryHP > 0)
	{
		RecoveryLines.Add(FString::Printf(TEXT("After-battle prayers: %d card%s, %d HP restored"), After.RecoveryCards,
			After.RecoveryCards == 1 ? TEXT("") : TEXT("s"), After.RecoveryHP));
	}
	else if (Winner == ESimTeam::Party)
	{
		RecoveryLines.Add(TEXT("No after-battle prayers (no Cleric standing, or no healing cards revealed)"));
	}
	for (const int32 Index : After.Died)
	{
		RecoveryLines.Add(FString::Printf(TEXT("%s died"), *Party.Heroes[Index].Name));
	}
	for (const int32 Index : After.Downed)
	{
		if (!After.Died.Contains(Index))
		{
			RecoveryLines.Add(FString::Printf(TEXT("%s gets back up on 1 HP with an injury (%d)"), *Party.Heroes[Index].Name, Party.Heroes[Index].Injuries));
		}
	}
	RecoveryLines.Add(FString::Printf(TEXT("%d card%s exhausted this fight"), Exhausted, Exhausted == 1 ? TEXT("") : TEXT("s")));

	// The healing phase on the board: green numbers over the heroes the prayers healed.
	TMap<int32, int32> StackCounts;
	for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
	{
		const FSimHeroState& Hero = Party.Heroes[Index];
		const int32 Gain = Hero.HP - HPBefore[Index];
		const int32 UnitId = FindHeroUnit(Hero.TemplateId);
		if (Gain > 0 && UnitId != INDEX_NONE)
		{
			AddFloatingText(UnitId, FString::Printf(TEXT("+%d"), Gain), FLinearColor(0.3f, 1.f, 0.4f), StackCounts);
		}
	}
	for (const FString& Line : PartyReport())
	{
		RecoveryLines.Add(Line);
	}
	if (Party.IsWiped())
	{
		RecoveryLines.Add(TEXT("The party is gone. R starts over with fresh heroes."));
	}
	for (const FString& Line : RecoveryLines)
	{
		Log.Add(Line);
	}
}

TArray<FString> AAdvCombatDirector::PartyReport() const
{
	TArray<FString> Lines;
	if (!bHasParty)
	{
		Lines.Add(TEXT("No party carried yet (it forms at the start of the next fight)"));
		return Lines;
	}
	Lines.Add(FString::Printf(TEXT("Day %d    short rests left %d/%d"), Party.Day,
		FMath::Max(0, FightRules.ShortRestsPerDay - Party.ShortRestsToday), FightRules.ShortRestsPerDay));
	for (const FSimHeroState& Hero : Party.Heroes)
	{
		if (!Hero.IsAlive())
		{
			Lines.Add(FString::Printf(TEXT("  %s: dead"), *Hero.Name));
			continue;
		}
		const FString Traits = bHasWorld && Hero.Personality.Num() > 0 ? SimNpc::DescribeTraits(WorldCampaign.NpcRules, Hero.Personality, FString()) : FString();
		const FString Background = bHasWorld ? SimNpc::BackgroundName(WorldCampaign.NpcRules, Hero.Background) : FString();
		Lines.Add(FString::Printf(TEXT("  %s%s: %d/%d HP%s, %d card%s exhausted%s"), *Hero.Name,
			Background.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" the %s"), *Background.ToLower()), Hero.HP, Hero.MaxHP(FightRules),
			Hero.Injuries > 0 ? *FString::Printf(TEXT(", %d injur%s"), Hero.Injuries, Hero.Injuries == 1 ? TEXT("y") : TEXT("ies")) : TEXT(""),
			Hero.Exhausted.Num(), Hero.Exhausted.Num() == 1 ? TEXT("") : TEXT("s"), Traits.IsEmpty() ? TEXT("") : *FString::Printf(TEXT("  (%s)"), *Traits)));
	}
	return Lines;
}

void AAdvCombatDirector::NewParty()
{
	bHasParty = false;
	Party = FSimPartyState();
	RecoveryLines.Reset();
}

bool AAdvCombatDirector::ShortRest(FString& OutMessage)
{
	if (!bHasParty)
	{
		OutMessage = TEXT("No party to rest yet");
		return false;
	}
	FString Error;
	TArray<int32> ExhaustedBefore;
	for (const FSimHeroState& Hero : Party.Heroes)
	{
		ExhaustedBefore.Add(Hero.Exhausted.Num());
	}
	if (!SimCampaign::ShortRest(Party, FightRules, Error))
	{
		OutMessage = Error;
		return false;
	}
	int32 Restored = 0;
	for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
	{
		Restored += ExhaustedBefore[Index] - Party.Heroes[Index].Exhausted.Num();
	}
	OutMessage = FString::Printf(TEXT("Short rest: %d exhausted card%s back, %d of %d rests left today"), Restored,
		Restored == 1 ? TEXT("") : TEXT("s"), FMath::Max(0, FightRules.ShortRestsPerDay - Party.ShortRestsToday), FightRules.ShortRestsPerDay);
	Log.Add(OutMessage);
	return true;
}

void AAdvCombatDirector::LongRest(FString& OutMessage)
{
	if (!bHasParty)
	{
		OutMessage = TEXT("No party to rest yet");
		return;
	}
	SimCampaign::Camp(Party, FightRules);
	OutMessage = FString::Printf(TEXT("Long rest: day %d begins. HP restored, an injury healed, every card back, Sorcerers draft a new deck"), Party.Day);
	Log.Add(OutMessage);
}

// ---------------------------------------------------------------------------------------------
// Control modes

void AAdvCombatDirector::SetControlMode(int32 Mode)
{
	bAutoParty = Mode == 2;
	SetSoloHero(Mode == 1);
}

FString AAdvCombatDirector::ControlModeText() const
{
	switch (GetControlMode())
	{
	case 1:
	{
		const FSimUnit* Hero = State.FindUnit(HeroUnitId);
		return FString::Printf(TEXT("You play %s; the AI plays the rest (Tab: change hero)"), Hero ? *Hero->Name : TEXT("one hero"));
	}
	case 2:
		return TEXT("The AI plays the whole party");
	default:
		return TEXT("You command every hero");
	}
}

void AAdvCombatDirector::ClearBoard()
{
	for (UInstancedStaticMeshComponent* Layer : TileLayers)
	{
		Layer->ClearInstances();
	}
	for (UInstancedStaticMeshComponent* Layer : HighlightLayers)
	{
		Layer->ClearInstances();
	}
	LastMarks = FAdvBoardMarks();
	for (const TPair<int32, TObjectPtr<AAdvUnitActor>>& Pair : UnitActors)
	{
		if (Pair.Value)
		{
			Pair.Value->Destroy();
		}
	}
	UnitActors.Reset();
}

void AAdvCombatDirector::BuildBoard()
{
	const float BaseZ = GetActorLocation().Z;
	const float UnitsPerMetre = GetUnitsPerMetre();
	const FSimGrid& Grid = State.Grid;
	const bool bRock = Grid.Rock.Num() > 0;

	// Floor: a plate every 0.5 m, as tall as the ground under its middle, so slopes and the edges of high ground read in
	// half-metre steps. Plates meet edge to edge in one colour (no checkerboard, no seams); hard going is darker, and
	// follows the patches' outlines to the half metre.
	const float PlateScale = float(SimGeo::NavStep) * UnitsPerMetre / 100.f;
	const int32 Across = FMath::CeilToInt(Grid.WidthMetres() / SimGeo::NavStep - SimGeo::Epsilon);
	const int32 Down = FMath::CeilToInt(Grid.HeightMetres() / SimGeo::NavStep - SimGeo::Epsilon);
	for (int32 Y = 0; Y < Down; ++Y)
	{
		for (int32 X = 0; X < Across; ++X)
		{
			const FSimPos Point((X + 0.5) * SimGeo::NavStep, (Y + 0.5) * SimGeo::NavStep);
			const FVector Center = SimToWorld(Point);
			const float Rise = float(Center.Z - (BaseZ + AdvPlateHeight));
			const float PlateHeight = AdvPlateHeight + FMath::Max(0.f, Rise);
			const int32 FloorLayer = Grid.MoveMultiplierAt(Point) > 1.0 ? AdvTileDifficult : AdvTileOpen;
			const FVector PlateCenter(Center.X, Center.Y, BaseZ + PlateHeight * 0.5f);
			TileLayers[FloorLayer]->AddInstance(FTransform(FRotator::ZeroRotator, PlateCenter, FVector(PlateScale, PlateScale, PlateHeight / 100.f)), true);
		}
	}

	// Cave rock: a block per 0.5 m cell.
	if (bRock)
	{
		const float Cell = float(SimGeo::NavStep) * UnitsPerMetre / 100.f;
		for (int32 Y = 0; Y < Grid.RockHeight; ++Y)
		{
			for (int32 X = 0; X < Grid.RockWidth; ++X)
			{
				if (Grid.Rock[Y * Grid.RockWidth + X] == 0)
				{
					continue;
				}
				const FVector Ground = SimToWorld(FSimPos((X + 0.5) * SimGeo::NavStep, (Y + 0.5) * SimGeo::NavStep));
				const float Height = 220.f;
				TileLayers[AdvTileRock]->AddInstance(FTransform(FRotator::ZeroRotator, Ground + FVector(0.f, 0.f, Height * 0.5f - 5.f),
					FVector(Cell, Cell, Height / 100.f)), true);
			}
		}
	}

	// Wall segments: a stretched block along each, as thick as the rules say (at least a hand's width to be seen).
	for (const FSimWall& Wall : Grid.Walls)
	{
		if (bRock && Wall.Thickness <= 0.0)
		{
			continue; // the cave's outline: the rock cells already show it
		}
		const FVector A = SimToWorld(Wall.A);
		const FVector B = SimToWorld(Wall.B);
		const FVector Delta = B - A;
		const float Length = float(Delta.Size2D());
		if (Length < 1.f)
		{
			continue;
		}
		const float Height = Wall.bLow ? 45.f : 170.f;
		const float Thickness = FMath::Max(8.f, float(Wall.Thickness) * UnitsPerMetre);
		const float Low = float(FMath::Min(A.Z, B.Z));
		const FRotator Rotation(0.f, float(FMath::RadiansToDegrees(FMath::Atan2(Delta.Y, Delta.X))), 0.f);
		const FVector Middle((A.X + B.X) * 0.5, (A.Y + B.Y) * 0.5, Low + Height * 0.5f);
		TileLayers[Wall.bLow ? AdvTileLowSegment : AdvTileWallSegment]->AddInstance(
			FTransform(Rotation, Middle, FVector((Length + Thickness) / 100.f, Thickness / 100.f, Height / 100.f)), true);
	}

	// Solids: a map's wall and low-wall blocks as boxes; anything else as a cylinder round the outline's middle, sized
	// to the shape, plus its edges as thin walls so odd outlines read true.
	const FName MapWall(TEXT("wall"));
	const FName MapLowWall(TEXT("low_wall"));
	for (const FSimSolid& Solid : Grid.Solids)
	{
		const int32 Count = Solid.Points.Num();
		if (Count < 3)
		{
			continue;
		}
		if (Count == 4 && (Solid.Kind == MapWall || Solid.Kind == MapLowWall))
		{
			// Heights stay in unit scale (a wall is taller than a person), whatever the board's scale.
			const float Height = Solid.bLow ? 45.f : 160.f;
			const FVector Corner = SimToWorld(Solid.Points[0]);
			const FVector SideA = SimToWorld(Solid.Points[1]) - Corner;
			const FVector SideB = SimToWorld(Solid.Points[3]) - Corner;
			const FVector Middle = (Corner + SimToWorld(Solid.Points[2])) * 0.5;
			const FRotator Rotation(0.f, float(FMath::RadiansToDegrees(FMath::Atan2(SideA.Y, SideA.X))), 0.f);
			TileLayers[Solid.bLow ? AdvTileLowWall : AdvTileWall]->AddInstance(FTransform(Rotation, FVector(Middle.X, Middle.Y, Middle.Z + Height * 0.5f),
				FVector(float(SideA.Size2D()) / 100.f, float(SideB.Size2D()) / 100.f, Height / 100.f)), true);
			continue;
		}
		FSimPos Sum(0.0, 0.0);
		for (const FSimPos& Point : Solid.Points)
		{
			Sum = Sum + Point;
		}
		const FSimPos Middle = Sum / double(Count);
		double Inner = TNumericLimits<double>::Max();
		double Outer = 0.0;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Inner = FMath::Min(Inner, SimGeo::DistanceToSegment(Middle, Solid.Points[Index], Solid.Points[(Index + 1) % Count]));
			Outer = FMath::Max(Outer, SimGeo::Distance(Middle, Solid.Points[Index]));
		}
		const bool bTree = Solid.Kind == FName(TEXT("tree"));
		const bool bPillar = Solid.Kind == FName(TEXT("pillar"));
		const float Height = bTree ? 320.f : (bPillar ? 240.f : (Solid.bLow ? 40.f : 120.f));
		const double Radius = bTree ? Outer : (Inner + Outer) * 0.5;
		const float Diameter = float(2.0 * Radius) * UnitsPerMetre / 100.f;
		const FVector Ground = SimToWorld(Middle);
		TileLayers[bTree ? AdvTileTree : AdvTileSolid]->AddInstance(FTransform(FRotator::ZeroRotator, Ground + FVector(0.f, 0.f, Height * 0.5f - 5.f),
			FVector(Diameter, Diameter, Height / 100.f)), true);
		if (!bTree)
		{
			for (int32 Index = 0; Index < Count; ++Index)
			{
				const FVector A = SimToWorld(Solid.Points[Index]);
				const FVector B = SimToWorld(Solid.Points[(Index + 1) % Count]);
				const FVector Delta = B - A;
				const float Length = float(Delta.Size2D());
				if (Length < 1.f)
				{
					continue;
				}
				const FRotator Rotation(0.f, float(FMath::RadiansToDegrees(FMath::Atan2(Delta.Y, Delta.X))), 0.f);
				const float EdgeHeight = Height * 0.85f;
				const FVector EdgeMiddle((A.X + B.X) * 0.5, (A.Y + B.Y) * 0.5, FMath::Min(A.Z, B.Z) + EdgeHeight * 0.5f - 5.f);
				TileLayers[Solid.bLow ? AdvTileLowSegment : AdvTileWallSegment]->AddInstance(
					FTransform(Rotation, EdgeMiddle, FVector((Length + 8.f) / 100.f, 0.12f, EdgeHeight / 100.f)), true);
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Board mapping. Sim X runs to the screen's right and sim Y downward when the camera looks along +X, so ASCII maps
// read the same in the level: world X = -Y, world Y = +X. The board is centred on the actor; TileSize units are 1.5 m
// (one character of a map), so map squares land where they always did.

FVector AAdvCombatDirector::SimToWorld(const FSimPos& Point) const
{
	const FVector Origin = GetActorLocation();
	const double Scale = GetUnitsPerMetre();
	const double HalfW = State.Grid.WidthMetres() * 0.5;
	const double HalfH = State.Grid.HeightMetres() * 0.5;
	// Ground height (heightfields, and high ground from character maps) lifts the point.
	const double Height = State.Grid.IsEmpty() ? 0.0 : State.Grid.HeightAt(Point);
	return FVector(Origin.X - (Point.Y - HalfH) * Scale, Origin.Y + (Point.X - HalfW) * Scale, Origin.Z + AdvPlateHeight + Height * Scale);
}

bool AAdvCombatDirector::WorldToSim(const FVector& World, FSimPos& OutPoint) const
{
	const FVector Origin = GetActorLocation();
	const double Scale = GetUnitsPerMetre();
	if (Scale <= 0.0)
	{
		return false;
	}
	OutPoint.X = (World.Y - Origin.Y) / Scale + State.Grid.WidthMetres() * 0.5;
	OutPoint.Y = -(World.X - Origin.X) / Scale + State.Grid.HeightMetres() * 0.5;
	return State.Grid.IsInBounds(OutPoint);
}

float AAdvCombatDirector::GetGridTopZ() const
{
	return GetActorLocation().Z + AdvPlateHeight;
}

FVector AAdvCombatDirector::GetGridCenter() const
{
	return FVector(GetActorLocation().X, GetActorLocation().Y, GetGridTopZ());
}

void AAdvCombatDirector::AddSegments(UInstancedStaticMeshComponent* Layer, const TArray<FSimPos>& Points, bool bClosed, float Width, float Lift)
{
	if (Points.Num() < 2)
	{
		return;
	}
	const int32 Count = bClosed ? Points.Num() : Points.Num() - 1;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		const FVector A = SimToWorld(Points[Index]) + FVector(0.f, 0.f, Lift);
		const FVector B = SimToWorld(Points[(Index + 1) % Points.Num()]) + FVector(0.f, 0.f, Lift);
		const FVector Delta = B - A;
		const float Length = float(Delta.Size2D());
		if (Length < 0.5f)
		{
			continue;
		}
		// The engine cube is 100 units a side: stretch it along the segment, flat on the board.
		const FRotator Rotation(0.f, float(FMath::RadiansToDegrees(FMath::Atan2(Delta.Y, Delta.X))), 0.f);
		Layer->AddInstance(FTransform(Rotation, (A + B) * 0.5, FVector((Length + Width) / 100.f, Width / 100.f, 0.01f)), true);
	}
}

void AAdvCombatDirector::AddRing(UInstancedStaticMeshComponent* Layer, const FAdvBoardRing& Ring, float Width, float Lift)
{
	if (Ring.Radius <= 0.0)
	{
		return;
	}
	// About one segment per 0.3 m of circumference, at least 24.
	const int32 Segments = FMath::Max(24, FMath::CeilToInt(2.0 * UE_DOUBLE_PI * Ring.Radius / 0.3));
	TArray<FSimPos> Points;
	Points.Reserve(Segments);
	for (int32 Index = 0; Index < Segments; ++Index)
	{
		const double Angle = 2.0 * UE_DOUBLE_PI * Index / Segments;
		Points.Add(Ring.Centre + FSimPos(FMath::Cos(Angle), FMath::Sin(Angle)) * Ring.Radius);
	}
	AddSegments(Layer, Points, true, Width, Lift);
}

void AAdvCombatDirector::SetMarks(const FAdvBoardMarks& Marks)
{
	if (HighlightLayers.Num() < AdvHighlightLayerCount)
	{
		return;
	}
	const float Scale = GetUnitsPerMetre();
	// Height above the floor for each layer, so overlaps stay readable.
	const float Lifts[AdvHighlightLayerCount] = { 0.6f, 2.8f, 1.6f, 0.3f, 2.2f, 2.0f };

	// Walkable cells: a square at each 0.5 m cell centre.
	if (!(Marks.MoveCells == LastMarks.MoveCells))
	{
		UInstancedStaticMeshComponent* Layer = HighlightLayers[AdvHighlightMove];
		Layer->ClearInstances();
		const float Cell = float(SimGeo::NavStep) * Scale * 0.84f / 100.f;
		for (const FSimPos& Point : Marks.MoveCells)
		{
			Layer->AddInstance(FTransform(FRotator::ZeroRotator, SimToWorld(Point) + FVector(0.f, 0.f, Lifts[AdvHighlightMove]),
				FVector(Cell, Cell, 0.01f)), true);
		}
	}

	if (!(Marks.Path == LastMarks.Path))
	{
		UInstancedStaticMeshComponent* Layer = HighlightLayers[AdvHighlightPath];
		Layer->ClearInstances();
		AddSegments(Layer, Marks.Path, false, 0.12f * Scale, Lifts[AdvHighlightPath]);
	}

	// Discs: the engine cylinder is 100 units across with its pivot in the middle.
	auto RebuildDiscs = [this, Scale, &Lifts](int32 LayerIndex, const TArray<FAdvBoardDisc>& Discs, float Grow)
	{
		UInstancedStaticMeshComponent* Layer = HighlightLayers[LayerIndex];
		Layer->ClearInstances();
		for (const FAdvBoardDisc& Disc : Discs)
		{
			const float Diameter = float(2.0 * Disc.Radius) * Scale * Grow / 100.f;
			Layer->AddInstance(FTransform(FRotator::ZeroRotator, SimToWorld(Disc.Centre) + FVector(0.f, 0.f, Lifts[LayerIndex]),
				FVector(Diameter, Diameter, 0.01f)), true);
		}
	};
	if (!(Marks.Targets == LastMarks.Targets))
	{
		RebuildDiscs(AdvHighlightTarget, Marks.Targets, 1.35f);
	}
	if (!(Marks.Hover == LastMarks.Hover))
	{
		RebuildDiscs(AdvHighlightHover, Marks.Hover, 1.1f);
	}

	if (!(Marks.Reach == LastMarks.Reach))
	{
		UInstancedStaticMeshComponent* Layer = HighlightLayers[AdvHighlightReach];
		Layer->ClearInstances();
		for (const FAdvBoardRing& Ring : Marks.Reach)
		{
			AddRing(Layer, Ring, 0.05f * Scale, Lifts[AdvHighlightReach]);
		}
	}
	if (!(Marks.Areas == LastMarks.Areas))
	{
		UInstancedStaticMeshComponent* Layer = HighlightLayers[AdvHighlightArea];
		Layer->ClearInstances();
		for (const FAdvBoardRing& Ring : Marks.Areas)
		{
			AddRing(Layer, Ring, 0.08f * Scale, Lifts[AdvHighlightArea]);
		}
	}
	LastMarks = Marks;
}

// ---------------------------------------------------------------------------------------------
// Turn control

bool AAdvCombatDirector::IsPlayerUnit(const FSimUnit& Unit) const
{
	return Unit.Team == ESimTeam::Party && !bAutoParty && (!bSoloHero || Unit.Id == HeroUnitId);
}

void AAdvCombatDirector::SetSoloHero(bool bEnabled)
{
	bSoloHero = bEnabled;
	const FSimUnit* Hero = State.FindUnit(HeroUnitId);
	if (bSoloHero && (!Hero || !Hero->IsAlive()))
	{
		CycleHero();
	}
	SyncUnits();
}

void AAdvCombatDirector::CycleHero()
{
	// The living party members in unit order, starting after the current hero.
	TArray<int32> Heroes;
	for (const FSimUnit& Unit : State.Units)
	{
		if (Unit.Team == ESimTeam::Party && Unit.IsAlive())
		{
			Heroes.Add(Unit.Id);
		}
	}
	if (Heroes.Num() == 0)
	{
		return;
	}
	const int32 Index = Heroes.IndexOfByKey(HeroUnitId);
	HeroUnitId = Heroes[(Index + 1) % Heroes.Num()]; // INDEX_NONE + 1 = 0: the first
	FocusUnitId = HeroUnitId;
	++FocusCounter;
	SyncUnits();
}

int32 AAdvCombatDirector::GetControlledUnitId() const
{
	if (!bReady || State.bCombatOver || bAutoParty)
	{
		return INDEX_NONE;
	}
	TArray<int32> Active;
	SimCombat::GetActiveUnits(State, Active);
	if (Active.Num() == 0)
	{
		return INDEX_NONE;
	}
	// Anyone the AI plays in the acting group goes first (enemies, or companions in solo mode).
	for (const int32 UnitId : Active)
	{
		const FSimUnit* Unit = State.FindUnit(UnitId);
		if (!Unit || !IsPlayerUnit(*Unit))
		{
			return INDEX_NONE;
		}
	}
	return Active.Contains(ControlledUnitId) ? ControlledUnitId : Active[0];
}

void AAdvCombatDirector::CycleControlledUnit()
{
	TArray<int32> Active;
	SimCombat::GetActiveUnits(State, Active);
	const int32 Current = GetControlledUnitId();
	if (Current == INDEX_NONE || Active.Num() < 2)
	{
		return;
	}
	const int32 Index = Active.IndexOfByKey(Current);
	ControlledUnitId = Active[(Index + 1) % Active.Num()];
	FocusUnitId = ControlledUnitId;
	++FocusCounter;
	SyncUnits();
}

bool AAdvCombatDirector::IsBusy() const
{
	for (const TPair<int32, TObjectPtr<AAdvUnitActor>>& Pair : UnitActors)
	{
		if (Pair.Value && Pair.Value->IsMoving())
		{
			return true;
		}
	}
	return false;
}

bool AAdvCombatDirector::IsPlayerTurn() const
{
	return GetControlledUnitId() != INDEX_NONE && !bHasPendingDecision && !IsBusy();
}

bool AAdvCombatDirector::SubmitPlayerCommand(const FSimCommand& Command, FString& OutError)
{
	if (!IsPlayerTurn())
	{
		OutError = TEXT("not your turn");
		return false;
	}
	return Execute(Command, OutError) != ESimApplyResult::Rejected;
}

void AAdvCombatDirector::AnswerDecision(int32 OptionIndex)
{
	if (!bHasPendingDecision)
	{
		return;
	}
	bHasPendingDecision = false;
	FSimCommand Command = PendingCommand;
	Command.ReactionAnswers.Add(OptionIndex);

	FString Error;
	if (Execute(Command, Error) == ESimApplyResult::Rejected)
	{
		// The command was legal when it opened the window; this shouldn't happen. Don't stall the AI.
		UE_LOG(LogAdvCombat, Warning, TEXT("Command rejected after a reaction answer: %s"), *Error);
		const FSimUnit* Actor = State.FindUnit(Command.ActorId);
		if (Actor && !IsPlayerUnit(*Actor))
		{
			Execute(FSimCommand::MakeEndTurn(Command.ActorId), Error);
		}
	}
}

ESimApplyResult AAdvCombatDirector::Execute(FSimCommand Command, FString& OutError)
{
	for (int32 Answers = 0; Answers <= AdvMaxDecisionsPerCommand; ++Answers)
	{
		TArray<FSimEvent> Events;
		FSimDecision Decision;
		FSimState DecisionState;
		const ESimApplyResult Result = SimCombat::ApplyCommandEx(State, Content, Command, Events, OutError, Decision, &DecisionState);
		if (Result == ESimApplyResult::Applied)
		{
			HandleEvents(Command, Events);
			return Result;
		}
		if (Result == ESimApplyResult::Rejected)
		{
			return Result;
		}

		const FSimUnit* Reactor = DecisionState.FindUnit(Decision.ReactorId);
		const bool bPlayerAnswers = Reactor && IsPlayerUnit(*Reactor);
		if (bPlayerAnswers)
		{
			PendingCommand = Command;
			PendingDecision = Decision;
			bHasPendingDecision = true;
			return ESimApplyResult::NeedsDecision;
		}
		Command.ReactionAnswers.Add(Ai.ChooseReaction(DecisionState, Content, Decision));
	}
	OutError = TEXT("too many reaction decisions");
	return ESimApplyResult::Rejected;
}

void AAdvCombatDirector::RunAiStep(int32 UnitId)
{
	int32& Count = AiCommandsThisTurn.FindOrAdd(UnitId);
	FSimCommand Command = (++Count > AdvMaxAiCommandsPerTurn)
		? FSimCommand::MakeEndTurn(UnitId)
		: Ai.ChooseCommand(State, Content, UnitId);
	Command.ActorId = UnitId;

	FString Error;
	if (Execute(Command, Error) == ESimApplyResult::Rejected)
	{
		UE_LOG(LogAdvCombat, Warning, TEXT("AI command rejected (%s): %s"), *Command.ToString(), *Error);
		Execute(FSimCommand::MakeEndTurn(UnitId), Error);
	}
}

void AAdvCombatDirector::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	for (int32 Index = FloatingTexts.Num() - 1; Index >= 0; --Index)
	{
		FloatingTexts[Index].Age += DeltaSeconds;
		if (FloatingTexts[Index].Age > 1.8f)
		{
			FloatingTexts.RemoveAt(Index);
		}
	}
	ToastTimeLeft = FMath::Max(0.f, ToastTimeLeft - DeltaSeconds);
	DrawTraces(DeltaSeconds);

	// The campaign's story ended (the vow fulfilled, or the primary doom): the profile records it (won or doomed) and
	// keeps the party; the epilogue waits for the player's choice.
	if (bHasWorld && WorldCampaign.Story.Ending != ESimCampaignEnding::None
		&& (WorldCampaign.Story.Ending != RecordedEnding || WorldCampaign.CampaignSeed != RecordedEndingSeed))
	{
		RecordedEnding = WorldCampaign.Story.Ending;
		RecordedEndingSeed = WorldCampaign.CampaignSeed;
		RecordCampaignInProfile();
		if (WorldCampaign.IsEpiloguePending())
		{
			ShowToast(FString::Printf(TEXT("%s\n\nAdvEpilogue end: close the campaign%s"), *WorldCampaign.Story.Epilogue,
				WorldCampaign.CanContinueAfterEpilogue(PartyLevel) ? TEXT("   AdvEpilogue continue: play on") : TEXT("")), 3600.f);
		}
	}

	if (!bReady || State.bCombatOver || bHasPendingDecision || IsBusy())
	{
		return;
	}

	TArray<int32> Active;
	SimCombat::GetActiveUnits(State, Active);
	if (Active.Num() == 0)
	{
		return;
	}
	// Solo mode: if the hero went down, hand the player the next living hero.
	if (bSoloHero && !bAutoParty)
	{
		const FSimUnit* Hero = State.FindUnit(HeroUnitId);
		if (!Hero || !Hero->IsAlive())
		{
			const int32 Before = HeroUnitId;
			CycleHero();
			if (HeroUnitId != Before)
			{
				if (const FSimUnit* NewHero = State.FindUnit(HeroUnitId))
				{
					ShowToast(FString::Printf(TEXT("Your hero is down: you now play %s"), *NewHero->Name), 3.f);
				}
			}
		}
	}

	// The first unit in the acting group that the AI plays.
	int32 AiUnitId = INDEX_NONE;
	for (const int32 UnitId : Active)
	{
		const FSimUnit* Unit = State.FindUnit(UnitId);
		if (Unit && !IsPlayerUnit(*Unit))
		{
			AiUnitId = UnitId;
			break;
		}
	}
	if (AiUnitId == INDEX_NONE)
	{
		return;
	}
	AiCooldown -= DeltaSeconds;
	if (AiCooldown > 0.f)
	{
		return;
	}
	AiCooldown = AiStepSeconds;
	RunAiStep(AiUnitId);
}

// ---------------------------------------------------------------------------------------------
// Events -> presentation

void AAdvCombatDirector::ShowToast(const FString& Text, float Seconds)
{
	Toast = Text;
	ToastTimeLeft = Seconds;
}

AAdvUnitActor* AAdvCombatDirector::GetUnitActor(int32 UnitId) const
{
	const TObjectPtr<AAdvUnitActor>* Found = UnitActors.Find(UnitId);
	return Found ? Found->Get() : nullptr;
}

void AAdvCombatDirector::AddFloatingText(int32 UnitId, const FString& Text, const FLinearColor& Color, TMap<int32, int32>& StackCounts)
{
	const FSimUnit* Unit = State.FindUnit(UnitId);
	if (!Unit)
	{
		return;
	}
	int32& Stack = StackCounts.FindOrAdd(UnitId);
	FAdvFloatingText Entry;
	Entry.World = SimToWorld(Unit->Position) + FVector(0.f, 0.f, 190.f + 28.f * Stack);
	Entry.Text = Text;
	Entry.Color = Color;
	Entry.Age = -0.25f * Stack; // stagger so a burst reads top to bottom
	FloatingTexts.Add(Entry);
	++Stack;
}

// ---------------------------------------------------------------------------------------------
// Collision traces (Sam, 2026-12-01): every shot, pellet, lob, swing, blast, shrapnel fragment and chain jump the sim
// traced is drawn on the board for a moment, so a hit or a miss can be seen rather than read. Party lines are blue,
// enemy lines red; a strike on the shooter's own side is yellow; a green line and ghost ring show a target's jink
// (Evasion: the body slipping as the blow came in). A struck unit gets a sphere at the point of contact,
// a shot stopped by a wall or cover a small box. Console: AdvTraces 0 (off), 1 (fade, the default), 2 (hold),
// AdvTracesClear.

namespace
{
	const FColor AdvTracePartyColor(90, 170, 255);
	const FColor AdvTraceEnemyColor(255, 90, 70);
	const FColor AdvTraceFriendlyColor(255, 220, 40);
	const FColor AdvTraceChainColor(170, 235, 255);
	const FColor AdvTraceBlockedColor(160, 120, 80);
	const FColor AdvTraceMissColor(170, 170, 170);
	/** Heights above the ground, metres: shots fly at chest height, swings a little lower, shrapnel low. */
	constexpr double AdvTraceShotLift = 1.0;
	constexpr double AdvTraceSwingLift = 0.9;
	constexpr double AdvTraceGroundLift = 0.08;
	constexpr double AdvTraceShrapnelLift = 0.45;
	/** A strike from above (Drop) is drawn falling from this high, metres. */
	constexpr double AdvTraceDropLift = 6.0;
}

void AAdvCombatDirector::SetTraceMode(EAdvTraceMode Mode)
{
	TraceMode = Mode;
	if (Mode == EAdvTraceMode::Off)
	{
		TraceMarks.Reset();
	}
}

FVector AAdvCombatDirector::TracePoint(const FSimPos& Point, double Lift) const
{
	return SimToWorld(Point) + FVector(0.0, 0.0, Lift * GetUnitsPerMetre());
}

void AAdvCombatDirector::DrawTraces(float DeltaSeconds)
{
	if (TraceMode == EAdvTraceMode::Off || TraceMarks.Num() == 0 || !GetWorld())
	{
		return;
	}
	const float Life = FMath::Max(0.1f, TraceSeconds);
	for (int32 Index = TraceMarks.Num() - 1; Index >= 0; --Index)
	{
		FAdvTraceMark& Mark = TraceMarks[Index];
		Mark.Age += DeltaSeconds;
		if (TraceMode == EAdvTraceMode::Fade && Mark.Age > Life)
		{
			TraceMarks.RemoveAt(Index);
		}
	}
	for (const FAdvTraceMark& Mark : TraceMarks)
	{
		// Full width for the first half of its life, then thinning out.
		const float Thin = TraceMode == EAdvTraceMode::Hold ? 1.f : FMath::Clamp(2.f * (1.f - Mark.Age / Life), 0.25f, 1.f);
		DrawTrace(Mark, Thin);
	}
}

void AAdvCombatDirector::DrawTrace(const FAdvTraceMark& Mark, float Thin) const
{
	UWorld* World = GetWorld();
	const FSimEvent& Event = Mark.Event;
	const float Scale = GetUnitsPerMetre();
	const bool bStruck = Event.TargetId != INDEX_NONE;
	const FColor Side = Mark.Team == ESimTeam::Party ? AdvTracePartyColor : AdvTraceEnemyColor;
	const FColor Line = Mark.bFriendly ? AdvTraceFriendlyColor : (Event.Trace == ESimTraceKind::Arc ? AdvTraceChainColor : Side);
	const uint8 Depth = SDPG_Foreground;

	auto Segment = [&](const FVector& A, const FVector& B, const FColor& Color, float Width)
	{
		DrawDebugLine(World, A, B, Color, false, -1.f, Depth, Width * Thin);
	};
	auto Polyline = [&](const TArray<FVector>& Points, const FColor& Color, float Width)
	{
		for (int32 Index = 1; Index < Points.Num(); ++Index)
		{
			Segment(Points[Index - 1], Points[Index], Color, Width);
		}
	};
	auto Impact = [&](const FVector& At)
	{
		if (bStruck)
		{
			DrawDebugSphere(World, At, 0.14f * Scale, 10, Mark.bFriendly ? AdvTraceFriendlyColor : FColor::White, false, -1.f, Depth, 1.5f * Thin);
		}
		else if (Event.bCover)
		{
			DrawDebugBox(World, At, FVector(0.1f * Scale), AdvTraceBlockedColor, false, -1.f, Depth, 2.f * Thin);
		}
	};
	// A circle on the ground, following its height.
	auto Ring = [&](const FSimPos& Centre, double Radius, const FColor& Color, float Width)
	{
		constexpr int32 Sides = 40;
		TArray<FVector> Points;
		for (int32 Step = 0; Step <= Sides; ++Step)
		{
			const double Angle = 360.0 * Step / Sides;
			Points.Add(TracePoint(Centre + SimGeo::FromAngle(Angle) * Radius, AdvTraceGroundLift));
		}
		Polyline(Points, Color, Width);
	};

	switch (Event.Trace)
	{
	case ESimTraceKind::Shot:
	case ESimTraceKind::Pellet:
	case ESimTraceKind::Thrust:
	case ESimTraceKind::Throw:
	{
		const double Lift = Event.Trace == ESimTraceKind::Thrust ? AdvTraceSwingLift : AdvTraceShotLift;
		const FVector To = TracePoint(Event.To, Lift);
		Segment(TracePoint(Event.From, Lift), To, bStruck || Event.bCover ? Line : AdvTraceMissColor, Event.Trace == ESimTraceKind::Pellet ? 1.5f : 2.5f);
		Impact(To);
		break;
	}
	case ESimTraceKind::Drop:
	{
		// Straight down from the sky to where it landed.
		const FVector To = TracePoint(Event.To, AdvTraceGroundLift);
		Segment(TracePoint(Event.To, AdvTraceDropLift), To, bStruck ? Line : AdvTraceMissColor, 2.f);
		Impact(TracePoint(Event.To, AdvTraceShotLift * 0.5));
		break;
	}
	case ESimTraceKind::Shrapnel:
	{
		const FVector To = TracePoint(Event.To, AdvTraceShrapnelLift);
		Segment(TracePoint(Event.From, AdvTraceShrapnelLift), To, bStruck ? Line : FColor(255, 160, 60), 1.f);
		Impact(To);
		break;
	}
	case ESimTraceKind::Lob:
	{
		// A throw: a parabola from the hand to where it came down, peaking at a quarter of the distance.
		constexpr int32 Steps = 20;
		const double Distance = SimGeo::Distance(Event.From, Event.To);
		const double Peak = FMath::Max(1.0, 0.25 * Distance);
		TArray<FVector> Points;
		for (int32 Step = 0; Step <= Steps; ++Step)
		{
			const double T = double(Step) / Steps;
			const FSimPos Ground = Event.From + (Event.To - Event.From) * T;
			const double Lift = FMath::Lerp(AdvTraceShotLift, AdvTraceGroundLift, T) + 4.0 * Peak * T * (1.0 - T);
			Points.Add(TracePoint(Ground, Lift));
		}
		Polyline(Points, Line, 2.f);
		Impact(Points.Last());
		break;
	}
	case ESimTraceKind::Burst:
	{
		// The blast: its edge, and the inner ring inside which it does full damage.
		Ring(Event.To, Event.Metres, FColor(255, 140, 40), 3.f);
		Ring(Event.To, Event.Metres * 0.5, FColor(255, 200, 90), 1.5f);
		break;
	}
	case ESimTraceKind::Swing:
	{
		// The blade's path: a wedge from where it started to where it met something (or swept through).
		const double Reach = FMath::Max(0.3, Event.Metres);
		const double Span = Event.ArcTo - Event.ArcFrom;
		const int32 Steps = FMath::Clamp(FMath::CeilToInt(FMath::Abs(Span) / 6.0), 2, 40);
		const FVector Centre = TracePoint(Event.From, AdvTraceSwingLift);
		TArray<FVector> Edge;
		for (int32 Step = 0; Step <= Steps; ++Step)
		{
			const double Angle = Event.ArcFrom + Span * Step / Steps;
			Edge.Add(TracePoint(Event.From + SimGeo::FromAngle(Angle) * Reach, AdvTraceSwingLift));
		}
		const FColor Color = bStruck ? Line : AdvTraceMissColor;
		Polyline(Edge, Color, 2.5f);
		Segment(Centre, Edge[0], Color, 1.f);
		Segment(Centre, Edge.Last(), Color, 2.f);
		if (bStruck)
		{
			Impact(TracePoint(Event.To, AdvTraceSwingLift));
		}
		break;
	}
	case ESimTraceKind::Jink:
	{
		// Evasion's slip: where the body stood to where it went as the blow came in, with a ghost of its footprint.
		const FColor Slip(120, 255, 170);
		const FVector From = TracePoint(Event.From, AdvTraceShrapnelLift);
		const FVector To = TracePoint(Event.To, AdvTraceShrapnelLift);
		Segment(From, To, Slip, 2.f);
		if (const FSimUnit* Body = State.FindUnit(Event.SourceId))
		{
			Ring(Event.To, Body->Radius, Slip, 1.f);
		}
		break;
	}
	case ESimTraceKind::Arc:
	{
		// A chain jump: a jagged bolt between the two units (the zigzag is fixed, so it doesn't flicker).
		const FSimPos Along = Event.To - Event.From;
		const FSimPos Across = FSimPos(-Along.Y, Along.X).Normal() * 0.18;
		constexpr int32 Kinks = 7;
		TArray<FVector> Points;
		for (int32 Step = 0; Step <= Kinks; ++Step)
		{
			const double T = double(Step) / Kinks;
			const double Offset = (Step == 0 || Step == Kinks) ? 0.0 : ((Step % 2) ? 1.0 : -1.0);
			Points.Add(TracePoint(Event.From + Along * T + Across * Offset, AdvTraceShotLift));
		}
		Polyline(Points, Line, 2.f);
		Impact(Points.Last());
		break;
	}
	default:
		break;
	}
}

void AAdvCombatDirector::HandleEvents(const FSimCommand& Command, const TArray<FSimEvent>& Events)
{
	TMap<int32, int32> StackCounts;
	for (const FSimEvent& Event : Events)
	{
		if (Event.Type == ESimEventType::CardPlayed || Event.Type == ESimEventType::CardDiscarded)
		{
			FightEvents.Add(Event); // card exhaustion reads these when the fight ends
		}
		// Intents are secret: keep them out of the on-screen log (the I overlay shows them for debugging).
		const bool bSecret = Event.Type == ESimEventType::IntentCommitted || Event.Type == ESimEventType::IntentResolved;
		const FString Line = bSecret ? FString() : SimDebugText::DescribeEvent(State, Event);
		if (!Line.IsEmpty())
		{
			Log.Add(Line);
		}

		switch (Event.Type)
		{
		case ESimEventType::Traced:
			if (TraceMode != EAdvTraceMode::Off)
			{
				FAdvTraceMark Mark;
				Mark.Event = Event;
				const FSimUnit* Source = State.FindUnit(Event.SourceId);
				const FSimUnit* Struck = State.FindUnit(Event.TargetId);
				Mark.Team = Source ? Source->Team : ESimTeam::Party;
				Mark.bFriendly = Source && Struck && Struck->Team == Source->Team && Struck->Id != Source->Id;
				TraceMarks.Add(Mark);
				// Held traces pile up over a fight: keep the newest few hundred.
				constexpr int32 MaxHeldTraces = 600;
				if (TraceMarks.Num() > MaxHeldTraces)
				{
					TraceMarks.RemoveAt(0, TraceMarks.Num() - MaxHeldTraces);
				}
			}
			break;
		case ESimEventType::Moved:
			if (AAdvUnitActor* Actor = GetUnitActor(Event.SourceId))
			{
				// Walk the commanded waypoints up to the leg the unit actually stopped on (an opportunity attack can drop
				// it partway); card moves go straight.
				TArray<FVector> Points;
				if (Command.Type == ESimCommandType::Move && Command.ActorId == Event.SourceId)
				{
					FSimPos LegStart = Event.From;
					for (const FSimPos& Waypoint : Command.Path)
					{
						if (SimGeo::DistanceToSegment(Event.To, LegStart, Waypoint) < 0.05)
						{
							break;
						}
						Points.Add(SimToWorld(Waypoint));
						LegStart = Waypoint;
					}
				}
				Points.Add(SimToWorld(Event.To));
				Actor->QueueMove(Points);
			}
			break;
		case ESimEventType::ForcedMove:
			if (AAdvUnitActor* Actor = GetUnitActor(Event.TargetId))
			{
				Actor->QueueMove({ SimToWorld(Event.To) });
			}
			break;
		case ESimEventType::AttackRolled:
			if (Event.bCrit)
			{
				AddFloatingText(Event.TargetId, TEXT("CRIT"), FLinearColor(1.f, 0.55f, 0.f), StackCounts);
			}
			else if (!Event.bHit)
			{
				AddFloatingText(Event.TargetId, TEXT("miss"), FLinearColor(0.85f, 0.85f, 0.85f), StackCounts);
			}
			break;
		case ESimEventType::Damaged:
			if (Event.Value > 0)
			{
				AddFloatingText(Event.TargetId, FString::Printf(TEXT("-%d"), Event.Value), FLinearColor(1.f, 0.25f, 0.2f), StackCounts);
			}
			else
			{
				AddFloatingText(Event.TargetId, TEXT("no damage"), FLinearColor(0.7f, 0.7f, 0.7f), StackCounts);
			}
			break;
		case ESimEventType::Healed:
			AddFloatingText(Event.TargetId, FString::Printf(TEXT("+%d"), Event.Value), FLinearColor(0.3f, 1.f, 0.4f), StackCounts);
			break;
		case ESimEventType::GuardGained:
			AddFloatingText(Event.SourceId, FString::Printf(TEXT("+%d Guard"), Event.Value), FLinearColor(0.5f, 0.8f, 1.f), StackCounts);
			break;
		case ESimEventType::StatusApplied:
			AddFloatingText(Event.TargetId, SimEnums::ToString(Event.Status), FLinearColor(0.85f, 0.5f, 1.f), StackCounts);
			break;
		case ESimEventType::ReactionUsed:
			AddFloatingText(Event.SourceId, Event.Name.ToString(), FLinearColor(1.f, 0.9f, 0.3f), StackCounts);
			break;
		case ESimEventType::PathTriggered:
			AddFloatingText(Event.SourceId, Event.Name.ToString(), FLinearColor(0.4f, 1.f, 0.9f), StackCounts);
			break;
		case ESimEventType::CardPlayed:
			AddFloatingText(Event.SourceId, Event.Name.ToString(), FLinearColor(0.9f, 0.9f, 1.f), StackCounts);
			break;
		case ESimEventType::UnitDowned:
			AddFloatingText(Event.TargetId, TEXT("DOWN"), FLinearColor(1.f, 0.1f, 0.1f), StackCounts);
			break;
		case ESimEventType::TurnStarted:
			FocusUnitId = Event.SourceId;
			++FocusCounter;
			break;
		case ESimEventType::TurnEnded:
			AiCommandsThisTurn.Remove(Event.SourceId);
			break;
		case ESimEventType::CombatEnded:
			if (bCampaignFight && bWorldFight)
			{
				// A fight from the world map: the campaign carries on from it (the journey resumes, the dungeon's next room).
				FinishCampaignFight(Event.Team);
				WorldCampaign.FightFinished(Event.Team == ESimTeam::Party, Party.IsWiped());
				SyncPartyToStory(); // a hero who fell: their personal hook passes on or closes
				if (Party.IsWiped())
				{
					// The run is over: the profile keeps it as a legend (outcome wiped), and the fallen party with it.
					RecordCampaignInProfile(ESimCampaignOutcome::Wiped);
				}
				ShowToast(Party.IsWiped() ? TEXT("Defeat.  The party is gone: AdvReset and AdvWorldNew start over")
					: (Event.Team == ESimTeam::Party ? TEXT("Victory!  O or R: back to the world map") : TEXT("Driven off.  O or R: back to the world map")), 3600.f);
			}
			else if (bCampaignFight)
			{
				FinishCampaignFight(Event.Team);
				ShowToast(Party.IsWiped() ? TEXT("Defeat.  The party is gone: R starts over")
					: (Event.Team == ESimTeam::Party ? TEXT("Victory!  R: next fight (the party keeps its wounds)") : TEXT("Defeat.  R: next fight")), 3600.f);
			}
			else
			{
				ShowToast(Event.Team == ESimTeam::Party ? TEXT("Victory!  Press R for another fight") : TEXT("Defeat.  Press R to try again"), 3600.f);
			}
			// Fights and wins by class, for the mastery readout (mastery itself counts finished campaigns).
			if (UAdvDeckSaveGame* Decks = UAdvDeckSaveGame::LoadOrCreate())
			{
				Decks->RecordFight(Content, State, Event.Team == ESimTeam::Party);
				Decks->Save();
			}
			break;
		default:
			break;
		}
	}

	if (Log.Num() > AdvMaxLogLines)
	{
		Log.RemoveAt(0, Log.Num() - AdvMaxLogLines);
	}
	SyncUnits();
}

void AAdvCombatDirector::SyncUnits()
{
	TArray<int32> Active;
	SimCombat::GetActiveUnits(State, Active);
	const int32 Controlled = GetControlledUnitId();
	for (const FSimUnit& Unit : State.Units)
	{
		AAdvUnitActor* Actor = GetUnitActor(Unit.Id);
		if (!Actor && Unit.IsAlive())
		{
			// A unit that joined mid-fight (the Trickster's Decoy Double): give it an actor where it appeared.
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Actor = GetWorld()->SpawnActor<AAdvUnitActor>(SimToWorld(Unit.Position), FRotator::ZeroRotator, Params);
			if (Actor)
			{
				Actor->Setup(Unit, GetUnitsPerMetre());
				UnitActors.Add(Unit.Id, Actor);
			}
		}
		if (Actor)
		{
			Actor->SyncFromSim(Unit, SimToWorld(Unit.Position), Active.Contains(Unit.Id), Unit.Id == Controlled);
		}
	}
}

// ---------------------------------------------------------------------------------------------
// World map (world map step 3)

FSimCampaignRules AAdvCombatDirector::WorldPartyRules() const
{
	FSimCampaignRules Rules;
	Rules.CampSupplyCost = 0; // as MakeFightRules: no supplies in the greybox yet
	return Rules;
}

FSimWorldCampaign* AAdvCombatDirector::GetWorldCampaign(bool bStartIfNone)
{
	if (!bHasWorld && bStartIfNone)
	{
		StartWorldCampaign(WorldSeed);
	}
	return bHasWorld ? &WorldCampaign : nullptr;
}

bool AAdvCombatDirector::LoadWorldRules(bool bWithBuildings, FSimWorldRules& OutWorld, FSimAreaRules& OutAreas, FSimNpcRules& OutNpcs,
	FSimStoryRules& OutStory, FSimBuildingRules& OutBuildings, TArray<FString>& OutErrors)
{
	const FString DataDir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
	const int32 Before = OutErrors.Num();
	FSimWorldRules::LoadFromDirectory(DataDir, OutWorld, OutErrors);
	FSimAreaRules::LoadFromDirectory(DataDir, OutAreas, OutErrors);
	FSimNpcRules::LoadFromDirectory(DataDir, OutNpcs, OutErrors);
	FSimStoryRules::LoadFromDirectory(DataDir, OutStory, OutErrors);
	if (bWithBuildings)
	{
		FSimBuildingRules::LoadFromDirectory(DataDir, OutBuildings, OutErrors);
	}
	if (!bUtilityLoaded)
	{
		bUtilityLoaded = FSimUtilityContent::LoadFromDirectory(DataDir, Utility, OutErrors);
	}
	if (OutErrors.Num() == Before)
	{
		OutAreas.Validate(OutWorld, Content, Utility, Sites, OutErrors);
		OutNpcs.Validate(Utility, OutWorld, Content, OutErrors);
		TArray<FString> StoryWarnings;
		OutStory.Validate(OutNpcs, OutWorld, OutErrors, StoryWarnings);
		for (const FString& Warning : StoryWarnings)
		{
			UE_LOG(LogAdvCombat, Warning, TEXT("World map: %s"), *Warning);
		}
		if (bWithBuildings)
		{
			OutBuildings.Validate(OutAreas, OutErrors);
		}
	}
	return OutErrors.Num() == Before;
}

bool AAdvCombatDirector::StartWorldCampaign(int64 InWorldSeed)
{
	TArray<FString> WorldErrors;
	FSimWorldRules WorldRules;
	FSimAreaRules AreaRules;
	FSimNpcRules NpcRules;
	FSimStoryRules StoryRules;
	FSimBuildingRules Buildings;
	bHasSaga = false;
	if (LoadWorldRules(bWalkableZones, WorldRules, AreaRules, NpcRules, StoryRules, Buildings, WorldErrors))
	{
		if (!bHandWrittenStory)
		{
			// A generated story (story step 4): the party first, since each hero's background picks their personal hook.
			FString PartyError;
			if (!bHasParty)
			{
				EnsureWorldParty(PartyError);
			}
			TArray<FSimHookHero> Heroes;
			if (bHasParty)
			{
				SimNpc::RollHeroPersonalities(NpcRules, Party);
				SimNpc::RollHeroBackgrounds(NpcRules, Party, &Content);
				Heroes = SimNpc::HookHeroes(NpcRules, Party);
			}
			// The player's recent campaigns steer the new one away from repeats (the profile's novelty ledger).
			UAdvProfileSaveGame* ProfileSave = UAdvProfileSaveGame::LoadOrCreate();
			FSimProfile Profile = ProfileSave ? ProfileSave->GetProfile() : FSimProfile();
			FSimNpcRules Applied;
			FSimStoryRules Story;
			if (GenerateSaga(static_cast<uint64>(InWorldSeed), WorldRules, NpcRules, &Profile.SagaLedger, Heroes, Saga, Applied, Story, WorldErrors))
			{
				NpcRules = Applied;
				StoryRules = Story;
				bHasSaga = true;
				if (ProfileSave)
				{
					Profile.SagaLedger.Add(Saga);
					ProfileSave->SetProfile(Profile);
					ProfileSave->Save();
				}
			}
		}
		// Start keeps the quests set before it.
		WorldCampaign.StoryRules = StoryRules;
		WorldCampaign.Start(WorldRules, AreaRules, NpcRules, Buildings, static_cast<uint64>(InWorldSeed), WorldErrors);
	}
	if (AAdvZoneView* View = GetZoneView(false))
	{
		View->ClearZone();
	}
	for (const FString& Error : WorldErrors)
	{
		UE_LOG(LogAdvCombat, Error, TEXT("World map: %s"), *Error);
	}
	bHasWorld = WorldErrors.Num() == 0;
	if (bHasWorld)
	{
		WorldSeed = InWorldSeed;
		// The party's senses, so the start zone gets its perception roll.
		FString PartyError;
		EnsureWorldParty(PartyError);
		ShowToast(FString::Printf(TEXT("World %lld: you start in %s"), InWorldSeed, *WorldCampaign.World.Zones[WorldCampaign.World.Start].Name), 4.f);
		if (bHasSaga)
		{
			ShowToast(Saga.Premise, 10.f);
			UE_LOG(LogAdvCombat, Display, TEXT("Generated story (seed %lld):\n%s"), InWorldSeed, *FString::Join(SagaSummary(), TEXT("\n")));
		}
	}
	else
	{
		ShowToast(TEXT("The world map failed to load; see the output log"), 8.f);
	}
	return bHasWorld;
}

bool AAdvCombatDirector::GenerateSaga(uint64 InSeed, const FSimWorldRules& InWorldRules, const FSimNpcRules& BaseNpcs, const FSimSagaLedger* Ledger,
	const TArray<FSimHookHero>& Heroes, FSimSagaBible& OutBible, FSimNpcRules& OutNpcs, FSimStoryRules& OutStory, TArray<FString>& OutErrors)
{
	const int32 Before = OutErrors.Num();
	if (!bSagaLibraryLoaded)
	{
		FSimSagaLibrary Library;
		const FString DataDir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
		if (FSimSagaLibrary::LoadFromDirectory(DataDir, Library, OutErrors) && Library.Validate(BaseNpcs, InWorldRules, OutErrors))
		{
			SagaLibrary = MoveTemp(Library);
			bSagaLibraryLoaded = true;
		}
	}
	if (!bSagaLibraryLoaded)
	{
		return false;
	}
	FSimSagaOptions Options;
	Options.Ledger = Ledger;
	Options.Heroes = Heroes;
	if (!SimSaga::Generate(SagaLibrary, InWorldRules, BaseNpcs, InSeed, Options, OutBible, OutErrors))
	{
		return false;
	}
	SimSaga::Apply(OutBible, BaseNpcs, OutNpcs, OutStory);
	return OutErrors.Num() == Before;
}

bool AAdvCombatDirector::StartStoryCampaign(bool bGenerated, int64 InSeed)
{
	bHandWrittenStory = !bGenerated;
	// Seed 0: a fresh world (the hand-written story keeps the default world it was written for).
	const int64 NewSeed = InSeed != 0 ? InSeed : (bGenerated ? static_cast<int64>(FMath::Rand32() % 1000000) + 1 : 1);
	return StartWorldCampaign(NewSeed);
}

TArray<FString> AAdvCombatDirector::SagaSummary() const
{
	TArray<FString> Lines;
	if (!bHasWorld || !bHasSaga)
	{
		Lines.Add(bHasWorld ? TEXT("A hand-written story (Missing Folk). AdvSaga starts a generated one.") : TEXT("No world campaign yet. AdvSaga starts one."));
		return Lines;
	}
	const FSimSpineDef* Spine = SagaLibrary.FindSpine(Saga.Spine);
	const auto Tone = [](int32 Value, const TCHAR* High, const TCHAR* Low) { return Value >= 2 ? High : Value <= -2 ? Low : TEXT("middling"); };
	Lines.Add(FString::Printf(TEXT("Seed %llu: %s. Tone: %s (grim %d), %s (weird %d), %s scale. Themes: %s"), Saga.Seed, Spine ? *Spine->Name : *Saga.Spine.ToString(),
		Tone(Saga.Grim, TEXT("grim"), TEXT("hopeful")), Saga.Grim, Tone(Saga.Weird, TEXT("weird"), TEXT("mundane")), Saga.Weird, *Saga.Scale.ToString(),
		*FString::JoinBy(Saga.Themes, TEXT(", "), [](FName Theme) { return Theme.ToString(); })));
	Lines.Add(TEXT("Premise: ") + Saga.Premise);
	Lines.Add(TEXT("Vow: ") + Saga.Vow);
	for (const FSimClockDef& Def : WorldCampaign.StoryRules.Clocks)
	{
		const FSimClockState* ClockState = WorldCampaign.Story.FindClock(Def.Id);
		Lines.Add(FString::Printf(TEXT("Threat%s: %s, %d of %d%s"), Def.bPrimary ? TEXT(" (main)") : TEXT(""), *WorldCampaign.ClockText(Def.Id, Def.Name), ClockState ? ClockState->Filled : 0,
			Def.Segments, ClockState && !ClockState->bRevealed ? TEXT(" (not yet known to the party)") : TEXT("")));
	}
	TArray<FString> Bands;
	Bands.SetNum(SimSaga::SituationBands);
	int32 Situations = 0;
	for (const FSimSagaPick& Pick : Saga.Picks)
	{
		const FSimTropeDef* Trope = SagaLibrary.FindTrope(Pick.Trope);
		const FString Name = Trope ? Trope->Name : Pick.Trope.ToString();
		if (Pick.Use == ESimTropeUse::Situation && Bands.IsValidIndex(Pick.Band))
		{
			Bands[Pick.Band] += (Bands[Pick.Band].IsEmpty() ? TEXT("") : TEXT("; ")) + Name;
			++Situations;
		}
		else if (Pick.Use == ESimTropeUse::Hook)
		{
			const FSimHookOwner* HookOwner = WorldCampaign.Story.FindHookOwner(Trope ? Trope->Quest.Id : NAME_None);
			Lines.Add(FString::Printf(TEXT("Personal hook: %s (%s) - %s%s"), *Pick.Names.FindRef(FName(TEXT("hero"))), *Pick.Background.ToString(), *Name,
				HookOwner ? (HookOwner->bClosed ? TEXT(", closed") : *FString::Printf(TEXT(", now held by %s"), *HookOwner->Name)) : TEXT("")));
		}
	}
	Lines.Add(FString::Printf(TEXT("Side situations: %d"), Situations));
	const FSimClockDef* Primary = WorldCampaign.StoryRules.Clocks.FindByPredicate([](const FSimClockDef& Def) { return Def.bPrimary; });
	for (int32 Band = 0; Band < Bands.Num(); ++Band)
	{
		if (!Bands[Band].IsEmpty())
		{
			Lines.Add(FString::Printf(TEXT("  band %d (%s): %s"), Band + 1, Band == 0 || !Primary ? TEXT("from the start")
				: *FString::Printf(TEXT("once the main threat reaches %d"), SimSaga::BandClockMin(Band, Primary->Segments)), *Bands[Band]));
		}
	}
	return Lines;
}

bool AAdvCombatDirector::SaveWorldCampaign(const FString& Slot, FString& OutMessage)
{
	if (!bHasWorld)
	{
		OutMessage = TEXT("No world campaign to save");
		return false;
	}
	FString Json;
	if (!SimSave::WriteCampaign(WorldCampaign, bHasParty ? &Party : nullptr, PartyLevel, Json, OutMessage))
	{
		return false;
	}
	if (!UAdvCampaignSaveGame::Write(Slot, Json, OutMessage))
	{
		return false;
	}
	RecordCampaignInProfile();
	OutMessage = FString::Printf(TEXT("Saved (%s): day %d, %s"), *Slot, WorldCampaign.Clock.Day, *WorldCampaign.World.Zones[WorldCampaign.Zone].Name);
	return true;
}

bool AAdvCombatDirector::LoadWorldCampaign(const FString& Slot, FString& OutMessage)
{
	const UAdvCampaignSaveGame* Saved = UAdvCampaignSaveGame::Load(Slot);
	if (!Saved)
	{
		OutMessage = FString::Printf(TEXT("No campaign saved in %s"), *Slot);
		return false;
	}
	TArray<FString> LoadErrors;
	FSimCampaignSaveInfo Info;
	if (!SimSave::PeekCampaign(Saved->CampaignJson, Info, LoadErrors))
	{
		OutMessage = LoadErrors.Num() > 0 ? LoadErrors[0] : FString(TEXT("The save can't be read"));
		return false;
	}
	FSimWorldRules WorldRules;
	FSimAreaRules AreaRules;
	FSimNpcRules NpcRules;
	FSimStoryRules StoryRules;
	FSimBuildingRules Buildings;
	// Load into a spare first: a save that fails leaves the campaign being played untouched.
	FSimWorldCampaign Loaded;
	FSimPartyState LoadedParty;
	bool bRules = LoadWorldRules(Info.bWalkable, WorldRules, AreaRules, NpcRules, StoryRules, Buildings, LoadErrors);
	// A generated story is generated again from its seed, ledger and heroes; the save checks it comes out the same.
	FSimSagaBible LoadedSaga;
	const bool bGenerated = Info.SagaSeed != 0;
	if (bRules && bGenerated)
	{
		FSimSagaLedger Ledger;
		FSimSagaLedger::FromJson(Info.SagaLedger, Ledger);
		FSimNpcRules Applied;
		FSimStoryRules Story;
		bRules = GenerateSaga(Info.SagaSeed, WorldRules, NpcRules, Info.SagaLedger.IsEmpty() ? nullptr : &Ledger, Info.SagaHeroes, LoadedSaga, Applied, Story, LoadErrors);
		NpcRules = Applied;
		StoryRules = Story;
	}
	Loaded.StoryRules = StoryRules;
	const bool bOk = bRules && SimSave::ReadCampaign(Saved->CampaignJson, WorldRules, AreaRules, NpcRules, Buildings, Loaded, LoadedParty, Info, LoadErrors);
	for (const FString& Error : LoadErrors)
	{
		UE_LOG(LogAdvCombat, Error, TEXT("Load %s: %s"), *Slot, *Error);
	}
	if (!bOk)
	{
		OutMessage = LoadErrors.Num() > 0 ? LoadErrors[0] : FString(TEXT("The save could not be loaded"));
		return false;
	}
	WorldCampaign = MoveTemp(Loaded);
	bHasWorld = true;
	bHasSaga = bGenerated;
	bHandWrittenStory = !bGenerated;
	Saga = bGenerated ? LoadedSaga : FSimSagaBible();
	bWalkableZones = Info.bWalkable;
	WorldSeed = static_cast<int64>(Info.Seed);
	bWorldFight = false;
	if (Info.bHasParty)
	{
		Party = MoveTemp(LoadedParty);
		bHasParty = true;
		PartyLevel = Info.PartyLevel;
	}
	if (AAdvZoneView* View = GetZoneView(false))
	{
		View->ClearZone();
	}
	FString PartyError;
	EnsureWorldParty(PartyError);
	ShowCurrentZone();
	WorldCampaign.Revision++;
	OutMessage = FString::Printf(TEXT("Loaded (%s): day %d, %s"), *Slot, WorldCampaign.Clock.Day, *WorldCampaign.World.Zones[WorldCampaign.Zone].Name);
	ShowToast(OutMessage, 4.f);
	return true;
}

bool AAdvCombatDirector::SetHeroTrait(const FString& HeroName, FName Axis, int32 Value, FString& OutMessage)
{
	if (!bHasParty || !bHasWorld || !WorldCampaign.NpcRules.IsLoaded())
	{
		OutMessage = TEXT("No party on a world map yet");
		return false;
	}
	FSimHeroState* Hero = Party.Heroes.FindByPredicate([&HeroName](const FSimHeroState& Each)
	{
		return Each.Name.Equals(HeroName, ESearchCase::IgnoreCase) || Each.TemplateId.ToString().Equals(HeroName, ESearchCase::IgnoreCase);
	});
	if (!Hero)
	{
		OutMessage = FString::Printf(TEXT("No hero called %s in the party"), *HeroName);
		return false;
	}
	if (!SimNpc::SetHeroTrait(WorldCampaign.NpcRules, *Hero, Axis, Value))
	{
		FString Axes;
		for (const FSimNpcAxis& Each : WorldCampaign.NpcRules.Axes)
		{
			Axes += (Axes.IsEmpty() ? TEXT("") : TEXT(", ")) + Each.Id.ToString();
		}
		OutMessage = FString::Printf(TEXT("No axis %s (axes: %s)"), *Axis.ToString(), *Axes);
		return false;
	}
	OutMessage = FString::Printf(TEXT("%s: %s"), *Hero->Name, *SimNpc::DescribeTraits(WorldCampaign.NpcRules, Hero->Personality, TEXT("nothing out of the ordinary")));
	return true;
}

bool AAdvCombatDirector::SetHeroBackground(const FString& HeroName, FName Background, FString& OutMessage)
{
	if (!bHasParty || !bHasWorld || !WorldCampaign.NpcRules.IsLoaded())
	{
		OutMessage = TEXT("No party on a world map yet");
		return false;
	}
	FSimHeroState* Hero = Party.Heroes.FindByPredicate([&HeroName](const FSimHeroState& Each)
	{
		return Each.Name.Equals(HeroName, ESearchCase::IgnoreCase) || Each.TemplateId.ToString().Equals(HeroName, ESearchCase::IgnoreCase);
	});
	if (!Hero)
	{
		OutMessage = FString::Printf(TEXT("No hero called %s in the party"), *HeroName);
		return false;
	}
	if (!SimNpc::SetHeroBackground(WorldCampaign.NpcRules, *Hero, Background))
	{
		FString Known;
		for (const FSimHeroBackground& Each : WorldCampaign.NpcRules.Backgrounds)
		{
			Known += (Known.IsEmpty() ? TEXT("") : TEXT(", ")) + Each.Id.ToString();
		}
		OutMessage = FString::Printf(TEXT("No background %s (backgrounds: %s)"), *Background.ToString(), *Known);
		return false;
	}
	SyncPartyToStory();
	WorldCampaign.Revision++;
	const FSimHeroBackground* Def = WorldCampaign.NpcRules.FindBackground(Background);
	OutMessage = FString::Printf(TEXT("%s: %s. %s"), *Hero->Name, *Def->Name, *Def->Text);
	return true;
}

bool AAdvCombatDirector::EndWorldCampaign(FString& OutMessage)
{
	if (!bHasWorld || !bHasParty)
	{
		OutMessage = TEXT("No campaign with a party to end");
		return false;
	}
	RecordCampaignInProfile(ESimCampaignOutcome::Abandoned);
	OutMessage = FString::Printf(TEXT("Campaign ended on day %d. The party is kept in the profile (AdvProfile); AdvWorldNew starts another"),
		WorldCampaign.Clock.Day);
	ShowToast(OutMessage, 6.f);
	return true;
}

bool AAdvCombatDirector::ChooseAfterEpilogue(bool bContinue, FString& OutMessage)
{
	if (!bHasWorld)
	{
		OutMessage = TEXT("No world campaign");
		return false;
	}
	const bool bDone = bContinue ? WorldCampaign.ContinueAfterEpilogue(PartyLevel, OutMessage) : WorldCampaign.EndAfterEpilogue(OutMessage);
	if (bDone)
	{
		RecordCampaignInProfile();
	}
	return bDone;
}

void AAdvCombatDirector::RecordCampaignInProfile(ESimCampaignOutcome Outcome)
{
	if (!bHasWorld)
	{
		return;
	}
	UAdvProfileSaveGame* ProfileSave = UAdvProfileSaveGame::LoadOrCreate();
	if (!ProfileSave)
	{
		return;
	}
	FSimProfile Profile = ProfileSave->GetProfile();
	FSimCampaignRecord Record = SimSave::MakeRecord(WorldCampaign, bHasParty ? &Party : nullptr, PartyLevel);
	if (Outcome != ESimCampaignOutcome::Ongoing)
	{
		Record.Outcome = Outcome;
	}
	// Class mastery (SimBooster): the first time this campaign is recorded as ended (won, wiped or doomed, not
	// abandoned), every class in its party gets a finished campaign.
	const FSimCampaignRecord* Earlier = Profile.FindRecord(Record.Id);
	const bool bWasOngoing = !Earlier || Earlier->Outcome == ESimCampaignOutcome::Ongoing;
	if (bWasOngoing && Record.Outcome != ESimCampaignOutcome::Ongoing && Record.Outcome != ESimCampaignOutcome::Abandoned)
	{
		if (UAdvDeckSaveGame* Decks = UAdvDeckSaveGame::LoadOrCreate())
		{
			TArray<FName> Heroes;
			for (const FSimHeroRecord& Hero : Record.Heroes)
			{
				Heroes.Add(Hero.TemplateId);
			}
			Decks->RecordCampaign(Content, Heroes);
			Decks->Save();
		}
	}
	// Keep what the record already knew (a hero's day of death, deeds) where this run's state no longer says it.
	if (const FSimCampaignRecord* Before = Profile.FindRecord(Record.Id))
	{
		if (Record.Outcome == ESimCampaignOutcome::Ongoing)
		{
			Record.Outcome = Before->Outcome; // a save after the end doesn't reopen it
		}
		Record.Deeds = Before->Deeds;
		Record.FightsWon = Before->FightsWon;
		for (FSimHeroRecord& Hero : Record.Heroes)
		{
			const FSimHeroRecord* Old = Before->Heroes.FindByPredicate([&Hero](const FSimHeroRecord& Each) { return Each.TemplateId == Hero.TemplateId; });
			Hero.DiedOnDay = Old && Old->bDied ? Old->DiedOnDay : (Hero.bDied ? WorldCampaign.Clock.Day : 0);
		}
	}
	else
	{
		for (FSimHeroRecord& Hero : Record.Heroes)
		{
			Hero.DiedOnDay = Hero.bDied ? WorldCampaign.Clock.Day : 0;
		}
	}
	Profile.SetRecord(Record);
	if (Record.Outcome != ESimCampaignOutcome::Ongoing && bHasParty)
	{
		// Sam, 2026-12-05: a finished campaign's party is kept, so a later story can be written for it (reuse comes later).
		TMap<FName, TArray<FName>> Decks;
		if (const UAdvDeckSaveGame* DeckSave = UAdvDeckSaveGame::LoadOrCreate())
		{
			for (const FSimHeroState& Hero : Party.Heroes)
			{
				if (const FAdvSavedDeck* Deck = DeckSave->FindActiveDeck(Hero.TemplateId))
				{
					Decks.Add(Hero.TemplateId, Deck->Slots);
				}
			}
		}
		Profile.SetParty(SimSave::MakeSavedParty(Record, Party, PartyLevel, Decks, Profile.FindParty(Record.Id)));
	}
	ProfileSave->SetProfile(Profile);
	ProfileSave->Save();
}

bool AAdvCombatDirector::SetWorldPartyLevel(int32 Level, FString& OutMessage)
{
	Level = FMath::Clamp(Level, SimFormulas::MinLevel, SimFormulas::MaxLevel);
	if (!bHasWorld)
	{
		OutMessage = TEXT("No world campaign (AdvSaga or AdvWorld first)");
		return false;
	}
	if (!EnsureWorldParty(OutMessage))
	{
		return false;
	}
	TArray<FName> Heroes;
	for (const FSimHeroState& Hero : Party.Heroes)
	{
		Heroes.Add(Hero.TemplateId);
	}
	FSimPartyState Fresh;
	TArray<FString> LevelErrors;
	if (!SimCampaign::CreateParty(Content, Heroes, Level, static_cast<uint64>(Seed), 0, WorldPartyRules(), Fresh, LevelErrors) || Fresh.Heroes.Num() != Party.Heroes.Num())
	{
		OutMessage = LevelErrors.Num() > 0 ? LevelErrors[0] : FString(TEXT("The party could not be built at that level"));
		return false;
	}
	for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
	{
		FSimHeroState& Hero = Party.Heroes[Index];
		Hero.BaseMaxHP = Fresh.Heroes[Index].BaseMaxHP;
		Hero.ResourceMax = Fresh.Heroes[Index].ResourceMax;
		if (!Hero.bDead)
		{
			Hero.HP = Hero.MaxHP(WorldPartyRules());
		}
	}
	PartyLevel = Level;
	WorldCampaign.SetPartyLevel(PartyLevel);
	if (WorldCampaign.Phase == ESimCampaignPhase::InArea)
	{
		// The zone the party stands in moves now, not on the next visit.
		WorldCampaign.SetAreaLevel(WorldCampaign.Zone, WorldCampaign.ZoneLevel(WorldCampaign.Zone));
	}
	OutMessage = FString::Printf(TEXT("The party is level %d: campaign progress adds %d danger to every zone (areas rescale as you enter them)"),
		PartyLevel, WorldCampaign.ProgressDanger());
	return true;
}

TArray<FString> AAdvCombatDirector::DangerSummary() const
{
	TArray<FString> Lines;
	if (!bHasWorld)
	{
		Lines.Add(TEXT("No world campaign"));
		return Lines;
	}
	Lines.Add(FString::Printf(TEXT("Party level %d, campaign progress +%d danger"), PartyLevel, WorldCampaign.ProgressDanger()));
	for (const FSimWorldZone& Zone : WorldCampaign.World.Zones)
	{
		if (!WorldCampaign.Knowledge.IsKnown(Zone.Index))
		{
			continue;
		}
		const FSimArea* Area = WorldCampaign.Areas.Find(Zone.Index);
		Lines.Add(FString::Printf(TEXT("  %s: danger %d -> %d, level %d%s"), *Zone.Name, Zone.Danger, WorldCampaign.ZoneDanger(Zone.Index),
			WorldCampaign.ZoneLevel(Zone.Index), Area && Area->Level != WorldCampaign.ZoneLevel(Zone.Index)
			? *FString::Printf(TEXT(" (area still at %d until you enter)"), Area->Level) : TEXT("")));
	}
	return Lines;
}

void AAdvCombatDirector::SyncPartyToStory()
{
	if (!bHasWorld || !bHasParty)
	{
		return;
	}
	WorldCampaign.SetPartyLevel(PartyLevel);
	WorldCampaign.SetPartyBackgrounds(SimNpc::PartyBackgrounds(Party));
	TArray<FString> Lines;
	WorldCampaign.UpdateHookHeroes(SimNpc::HookHeroes(WorldCampaign.NpcRules, Party), Lines);
	for (const FString& Line : Lines)
	{
		ShowToast(Line, 6.f);
	}
}

bool AAdvCombatDirector::EnsureWorldParty(FString& OutError)
{
	if (!bHasParty)
	{
		// The heroes on the board become the party.
		TArray<FName> Heroes;
		int32 Level = 1;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.bHero && Unit.Team == ESimTeam::Party && !Unit.bIllusion)
			{
				Heroes.Add(Unit.TemplateId);
				Level = FMath::Max(Level, Unit.Level);
			}
		}
		if (Heroes.Num() == 0)
		{
			Heroes = DefaultParty;
		}
		TArray<FString> PartyErrors;
		if (Heroes.Num() == 0 || !SimCampaign::CreateParty(Content, Heroes, Level, static_cast<uint64>(Seed), 0, WorldPartyRules(), Party, PartyErrors))
		{
			OutError = PartyErrors.Num() > 0 ? PartyErrors[0] : FString(TEXT("No heroes to make a party from"));
			return false;
		}
		bHasParty = true;
		PartyLevel = Level;
	}
	if (!bUtilityLoaded)
	{
		TArray<FString> UtilityErrors;
		bUtilityLoaded = FSimUtilityContent::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), Utility, UtilityErrors);
	}
	if (bHasWorld && WorldCampaign.NpcRules.IsLoaded())
	{
		// Heroes get personalities on the NPC axes and a background when they join (flavour only; the player can edit them:
		// AdvHeroTrait, AdvHeroBackground). Dialogue options read the living heroes' backgrounds.
		SimNpc::RollHeroPersonalities(WorldCampaign.NpcRules, Party);
		SimNpc::RollHeroBackgrounds(WorldCampaign.NpcRules, Party, &Content);
		SyncPartyToStory();
	}
	bool bNeedsDecks = false;
	for (const FSimHeroState& Hero : Party.Heroes)
	{
		bNeedsDecks = bNeedsDecks || (Hero.IsAlive() && Hero.UtilityDeck.Num() == 0);
	}
	if (bNeedsDecks)
	{
		SimChecks::GiveUtilityDecks(Content, Utility, Party, WorldPartyRules());
	}
	TArray<FSimHeroSheet> Sheets;
	if (bHasWorld && BuildWorldSheets(Sheets))
	{
		// Who notices what: rolled when a zone is first entered (the start zone rolls now).
		WorldCampaign.SetSenses(SimArea::Senses(Utility, Sheets, Party));
	}
	return true;
}

bool AAdvCombatDirector::BuildWorldSheets(TArray<FSimHeroSheet>& OutSheets)
{
	TArray<FString> SheetErrors;
	const bool bOk = SimChecks::BuildSheets(Content, Utility, Party, PartyLevel, OutSheets, SheetErrors);
	for (const FString& Error : SheetErrors)
	{
		UE_LOG(LogAdvCombat, Warning, TEXT("World map: %s"), *Error);
	}
	return bOk;
}

bool AAdvCombatDirector::WorldTakeOnEvent(FString& OutMessage)
{
	TArray<FSimHeroSheet> Sheets;
	if (!bHasWorld || !EnsureWorldParty(OutMessage) || !BuildWorldSheets(Sheets))
	{
		return false;
	}
	return WorldCampaign.TakeOnEvent(Utility, Sheets, Party, WorldPartyRules(), OutMessage);
}

bool AAdvCombatDirector::WorldChooseOption(int32 Option, FString& OutMessage)
{
	TArray<FSimHeroSheet> Sheets;
	if (!bHasWorld || !EnsureWorldParty(OutMessage) || !BuildWorldSheets(Sheets))
	{
		return false;
	}
	return WorldCampaign.ChooseOption(Option, Utility, Sheets, Party, WorldPartyRules(), OutMessage);
}

bool AAdvCombatDirector::WorldInteract(int32 NpcIndex, FName Verb, FString& OutMessage)
{
	TArray<FSimHeroSheet> Sheets;
	if (!bHasWorld || !EnsureWorldParty(OutMessage) || !BuildWorldSheets(Sheets))
	{
		return false;
	}
	return WorldCampaign.Interact(NpcIndex, Verb, Utility, Sheets, Party, WorldPartyRules(), OutMessage);
}

bool AAdvCombatDirector::WorldGoTo(int32 InLocation, FString& OutMessage)
{
	if (!bHasWorld || !EnsureWorldParty(OutMessage))
	{
		return false;
	}
	const FSimZoneLayout* Layout = WorldCampaign.IsWalkable() ? WorldCampaign.CurrentLayout() : nullptr;
	const int32 LotIndex = Layout ? Layout->LotOf(InLocation) : INDEX_NONE;
	if (LotIndex != INDEX_NONE && ShowCurrentZone())
	{
		// Walk there: the token goes to its door, and walking in arrives.
		const FSimZoneLot& Lot = Layout->Lots[LotIndex];
		const FIntVector Door = Lot.Front.X != INDEX_NONE ? Lot.Front
			: SimZoneLayout::NearestWalkable(*Layout, FIntVector(Lot.Min.X + Lot.Size.X / 2, Lot.Min.Y + Lot.Size.Y / 2, 0));
		return WorldWalkTo(Door, INDEX_NONE, OutMessage);
	}
	return WorldCampaign.GoTo(InLocation, OutMessage);
}

// ---- Walkable zones ----

AAdvZoneView* AAdvCombatDirector::GetZoneView(bool bSpawn)
{
	if (!ZoneView && bSpawn && GetWorld())
	{
		// Beside the board, far enough off that neither is in the other's way.
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		ZoneView = GetWorld()->SpawnActor<AAdvZoneView>(GetActorLocation() + FVector(0.f, 60000.f, 0.f), FRotator::ZeroRotator, Params);
		if (ZoneView)
		{
			ZoneView->Director = this;
			ZoneView->CellSize = TileSize;
		}
	}
	return ZoneView;
}

AAdvZoneView* AAdvCombatDirector::ShowCurrentZone()
{
	if (!bHasWorld || !WorldCampaign.IsWalkable() || WorldCampaign.Phase != ESimCampaignPhase::InArea || !WorldCampaign.CurrentLayout())
	{
		return nullptr;
	}
	AAdvZoneView* View = GetZoneView(true);
	if (View)
	{
		View->ShowZone(WorldCampaign);
	}
	return View;
}

bool AAdvCombatDirector::WorldWalkTo(const FSimPos& Point, int32 Level, int32 TalkNpc, FString& OutMessage)
{
	AAdvZoneView* View = ShowCurrentZone();
	const FSimZoneLayout* Layout = WorldCampaign.CurrentLayout();
	if (!View || !Layout || !EnsureWorldParty(OutMessage))
	{
		OutMessage = OutMessage.IsEmpty() ? FString(TEXT("Not in a walkable area")) : OutMessage;
		return false;
	}
	// Already within reach of someone to talk to: just talk.
	if (TalkNpc != INDEX_NONE && WorldCampaign.NpcsHere().Contains(TalkNpc))
	{
		View->StopWalking();
		return WorldTalk(TalkNpc, OutMessage);
	}
	// Up to an NPC: towards where they stand (the walk stops once they're within reach).
	FSimPos Target = Point;
	int32 TargetLevel = Level;
	const FIntVector NpcAt = TalkNpc != INDEX_NONE ? WorldCampaign.NpcCell(TalkNpc) : FIntVector::NoneValue;
	if (NpcAt != FIntVector::NoneValue)
	{
		Target = WorldCampaign.NpcPos(TalkNpc);
		TargetLevel = NpcAt.Z;
	}
	// No room to stand right there (by a wall, a tree): just beside it, gridless; failing that the nearest open cell.
	if (!SimZoneLayout::CanStand(*Layout, TargetLevel, Target))
	{
		const FSimPos Beside = SimZoneLayout::NearestStand(*Layout, TargetLevel, Target);
		const FIntVector Near = Beside.IsSet() ? FIntVector::NoneValue : SimZoneLayout::NearestWalkable(*Layout, Layout->CellOf(Target, TargetLevel));
		Target = Beside.IsSet() ? Beside : (Layout->InBounds(Near) ? Layout->PointOf(Near) : Target);
	}
	TArray<FSimZoneWaypoint> Walk;
	if (!SimZoneLayout::FindWalk(*Layout, WorldCampaign.PartyPos, WorldCampaign.PartyCell.Z, Target, TargetLevel, Walk))
	{
		OutMessage = TEXT("No way there");
		return false;
	}
	View->WalkRoute(Walk, TalkNpc);
	OutMessage = FString();
	return true;
}

bool AAdvCombatDirector::WorldWalkTo(const FIntVector& Cell, int32 TalkNpc, FString& OutMessage)
{
	// Where the cell's middle lies on the ground (organic zones bend the plan).
	const FSimZoneLayout* Layout = WorldCampaign.CurrentLayout();
	const FSimPos Point = Layout ? Layout->PointOf(Cell) : SimZoneLayout::PlanCentre(Cell);
	return WorldWalkTo(Point, Cell.Z, TalkNpc, OutMessage);
}

bool AAdvCombatDirector::WorldWalkStep(const FSimPos& Point, FSimWalkStep& OutStep)
{
	if (!bHasWorld)
	{
		return false;
	}
	OutStep = WorldCampaign.WalkTo(Point);
	ShowWalkNews(OutStep);
	return OutStep.bMoved;
}

bool AAdvCombatDirector::WorldTakeLink(int32 LinkIndex, FSimWalkStep& OutStep)
{
	if (!bHasWorld)
	{
		return false;
	}
	OutStep = WorldCampaign.TakeLink(LinkIndex);
	ShowWalkNews(OutStep);
	return OutStep.bMoved;
}

void AAdvCombatDirector::ShowWalkNews(const FSimWalkStep& Step)
{
	const bool bNews = Step.bArrived || Step.Entry != INDEX_NONE || !Step.bMoved || Step.Link != INDEX_NONE || Step.bFell || Step.Found > 0;
	if (!Step.Message.IsEmpty() && bNews)
	{
		ShowToast(Step.Message, 4.f);
	}
}

bool AAdvCombatDirector::WorldTalk(int32 NpcIndex, FString& OutMessage)
{
	const bool bOk = bHasWorld && WorldCampaign.Talk(NpcIndex, OutMessage);
	if (!OutMessage.IsEmpty())
	{
		ShowToast(OutMessage, 4.f);
	}
	return bOk;
}

bool AAdvCombatDirector::WorldLeaveBy(int32 Entry, FString& OutMessage)
{
	if (!bHasWorld || !WorldCampaign.LeaveBy(Entry, OutMessage))
	{
		return false;
	}
	// Through a gate or a hidden way: straight into the other zone's greybox.
	if (WorldCampaign.Phase == ESimCampaignPhase::InArea)
	{
		if (AAdvZoneView* View = GetZoneView(false))
		{
			View->StopWalking();
		}
		ShowCurrentZone();
	}
	return true;
}

bool AAdvCombatDirector::WorldLongRest(FString& OutMessage)
{
	if (!bHasWorld || !EnsureWorldParty(OutMessage))
	{
		return false;
	}
	const bool bRested = WorldCampaign.LongRest(Party, WorldPartyRules(), OutMessage);
	FString SaveMessage;
	// Autosave once the night is over (an ambush first leaves a fight pending, which saves fine: it is replayed on load).
	if (bRested && !SaveWorldCampaign(UAdvCampaignSaveGame::AutoSlot, SaveMessage))
	{
		UE_LOG(LogAdvCombat, Warning, TEXT("Autosave: %s"), *SaveMessage);
	}
	return bRested;
}

bool AAdvCombatDirector::WorldEnterDungeon(FString& OutMessage)
{
	return bHasWorld && WorldCampaign.EnterDungeon(Content, Sites, OutMessage);
}

void AAdvCombatDirector::WorldCommitTravel()
{
	if (!bHasWorld)
	{
		return;
	}
	FString Error;
	if (EnsureWorldParty(Error))
	{
		WorldCampaign.CommitTravel(Party, WorldPartyRules());
	}
	else
	{
		// No party to rest: travel still ends, so the map is never stuck.
		FSimPartyState NoParty;
		WorldCampaign.CommitTravel(NoParty, WorldPartyRules());
	}
}

bool AAdvCombatDirector::StartWorldFight()
{
	FName Fight;
	FString Error;
	if (!bHasWorld || !EnsureWorldParty(Error) || !WorldCampaign.TakePendingFight(Fight))
	{
		return false;
	}
	// World fights always carry the party's condition.
	bAttrition = true;
	if (!StartFight(Fight, Seed + 1))
	{
		// The scenario failed to build: count it as passed so the campaign isn't stuck.
		WorldCampaign.FightFinished(true, false);
		return false;
	}
	bWorldFight = true;
	ShowToast(FString::Printf(TEXT("%s: %s"), *WorldCampaign.PendingText, *Fight.ToString()), 4.f);
	return true;
}
