// Adventuring - greybox combat presentation.

#include "AdvCombatDirector.h"

#include "AdvUnitActor.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "SimContentLoader.h"
#include "SimDebugText.h"
#include "SimTypes.h"
#include "SimUnit.h"
#include "UObject/ConstructorHelpers.h"

DEFINE_LOG_CATEGORY_STATIC(LogAdvCombat, Log, All);

namespace
{
	// Tile layers, in TileLayers order.
	constexpr int32 AdvTileOpenA = 0;
	constexpr int32 AdvTileOpenB = 1;
	constexpr int32 AdvTileDifficult = 2;
	constexpr int32 AdvTileLowWall = 3;
	constexpr int32 AdvTileWall = 4;
	constexpr int32 AdvTileLayerCount = 5;

	// Highlight layers, in HighlightLayers order.
	constexpr int32 AdvHighlightMove = 0;
	constexpr int32 AdvHighlightPath = 1;
	constexpr int32 AdvHighlightTarget = 2;
	constexpr int32 AdvHighlightHover = 3;
	constexpr int32 AdvHighlightLayerCount = 4;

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
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> MaterialFinder(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	CubeMesh = CubeFinder.Object;
	BaseMaterial = MaterialFinder.Object;

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	const TCHAR* TileNames[AdvTileLayerCount] = { TEXT("TilesOpenA"), TEXT("TilesOpenB"), TEXT("TilesDifficult"), TEXT("TilesLowWall"), TEXT("TilesWall") };
	for (const TCHAR* Name : TileNames)
	{
		TileLayers.Add(MakeLayer(Name));
	}
	const TCHAR* HighlightNames[AdvHighlightLayerCount] = { TEXT("HighlightMove"), TEXT("HighlightPath"), TEXT("HighlightTarget"), TEXT("HighlightHover") };
	for (const TCHAR* Name : HighlightNames)
	{
		UInstancedStaticMeshComponent* Layer = MakeLayer(Name);
		Layer->SetCastShadow(false);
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

	SetLayerColor(TileLayers[AdvTileOpenA], FLinearColor(0.42f, 0.42f, 0.40f));
	SetLayerColor(TileLayers[AdvTileOpenB], FLinearColor(0.36f, 0.36f, 0.34f));
	SetLayerColor(TileLayers[AdvTileDifficult], FLinearColor(0.30f, 0.20f, 0.10f));
	SetLayerColor(TileLayers[AdvTileLowWall], FLinearColor(0.55f, 0.45f, 0.30f));
	SetLayerColor(TileLayers[AdvTileWall], FLinearColor(0.15f, 0.15f, 0.17f));

	SetLayerColor(HighlightLayers[AdvHighlightMove], FLinearColor(0.10f, 0.30f, 0.80f));
	SetLayerColor(HighlightLayers[AdvHighlightPath], FLinearColor(0.20f, 0.90f, 1.00f));
	SetLayerColor(HighlightLayers[AdvHighlightTarget], FLinearColor(0.90f, 0.15f, 0.10f));
	SetLayerColor(HighlightLayers[AdvHighlightHover], FLinearColor(1.00f, 0.85f, 0.10f));

	EnsureLighting();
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
	AiCommandsThisTurn.Reset();
	bHasPendingDecision = false;
	ControlledUnitId = INDEX_NONE;
	ScenarioId = InScenarioId;
	Seed = InSeed;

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

	State = FSimState();
	if (!FSimScenarioBuilder::Build(Content, ScenarioId, static_cast<uint64>(Seed), State, Errors))
	{
		for (const FString& Error : Errors)
		{
			UE_LOG(LogAdvCombat, Error, TEXT("%s"), *Error);
		}
		ShowToast(FString::Printf(TEXT("Scenario '%s' failed to build"), *ScenarioId.ToString()), 10.f);
		return false;
	}

	BuildBoard();

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	for (const FSimUnit& Unit : State.Units)
	{
		AAdvUnitActor* Actor = GetWorld()->SpawnActor<AAdvUnitActor>(TileToWorld(Unit.Position), FRotator::ZeroRotator, Params);
		if (Actor)
		{
			Actor->Setup(Unit, TileSize);
			UnitActors.Add(Unit.Id, Actor);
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
	ShowToast(FString::Printf(TEXT("Restarted: seed %lld"), Seed));
}

void AAdvCombatDirector::ClearBoard()
{
	for (UInstancedStaticMeshComponent* Layer : TileLayers)
	{
		Layer->ClearInstances();
	}
	for (int32 Index = 0; Index < HighlightLayers.Num(); ++Index)
	{
		HighlightLayers[Index]->ClearInstances();
		LastHighlights[Index].Reset();
	}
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
	const float Scale = TileSize / 100.f;
	const float BaseZ = GetActorLocation().Z;
	for (int32 Y = 0; Y < State.Grid.Height; ++Y)
	{
		for (int32 X = 0; X < State.Grid.Width; ++X)
		{
			const FIntPoint Tile(X, Y);
			const FSimTile& Data = State.Grid.GetTile(Tile);
			FVector Center = TileToWorld(Tile);

			// Floor plate under every tile.
			const int32 FloorLayer = Data.Type == ESimTileType::Difficult ? AdvTileDifficult : (((X + Y) % 2 == 0) ? AdvTileOpenA : AdvTileOpenB);
			const FVector PlateCenter(Center.X, Center.Y, BaseZ + AdvPlateHeight * 0.5f);
			TileLayers[FloorLayer]->AddInstance(FTransform(FRotator::ZeroRotator, PlateCenter, FVector(0.97f * Scale, 0.97f * Scale, AdvPlateHeight / 100.f)), true);

			if (Data.Type == ESimTileType::LowWall || Data.Type == ESimTileType::Wall)
			{
				const float Height = Data.Type == ESimTileType::Wall ? 160.f * Scale : 45.f * Scale;
				const FVector BlockCenter(Center.X, Center.Y, Center.Z + Height * 0.5f);
				const int32 Layer = Data.Type == ESimTileType::Wall ? AdvTileWall : AdvTileLowWall;
				TileLayers[Layer]->AddInstance(FTransform(FRotator::ZeroRotator, BlockCenter, FVector(0.95f * Scale, 0.95f * Scale, Height / 100.f)), true);
			}
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Grid mapping. Sim X runs to the screen's right and sim Y downward when the camera looks
// along +X, so ASCII maps read the same in the level: world X = -Y, world Y = +X.

FVector AAdvCombatDirector::TileToWorld(const FIntPoint& Tile) const
{
	const FVector Origin = GetActorLocation();
	const float HalfW = (State.Grid.Width - 1) * 0.5f;
	const float HalfH = (State.Grid.Height - 1) * 0.5f;
	return FVector(Origin.X - (Tile.Y - HalfH) * TileSize, Origin.Y + (Tile.X - HalfW) * TileSize, Origin.Z + AdvPlateHeight);
}

bool AAdvCombatDirector::WorldToTile(const FVector& World, FIntPoint& OutTile) const
{
	const FVector Origin = GetActorLocation();
	const float HalfW = (State.Grid.Width - 1) * 0.5f;
	const float HalfH = (State.Grid.Height - 1) * 0.5f;
	OutTile.X = FMath::RoundToInt((World.Y - Origin.Y) / TileSize + HalfW);
	OutTile.Y = FMath::RoundToInt(-(World.X - Origin.X) / TileSize + HalfH);
	return State.Grid.IsInBounds(OutTile);
}

float AAdvCombatDirector::GetGridTopZ() const
{
	return GetActorLocation().Z + AdvPlateHeight;
}

FVector AAdvCombatDirector::GetGridCenter() const
{
	return FVector(GetActorLocation().X, GetActorLocation().Y, GetGridTopZ());
}

void AAdvCombatDirector::SetHighlights(const TArray<FIntPoint>& MoveTiles, const TArray<FIntPoint>& PathTiles,
	const TArray<FIntPoint>& TargetTiles, const TArray<FIntPoint>& HoverTiles)
{
	const TArray<FIntPoint>* Sets[AdvHighlightLayerCount] = { &MoveTiles, &PathTiles, &TargetTiles, &HoverTiles };
	// Plate size and height above the floor for each layer, so overlaps stay readable.
	const float Sizes[AdvHighlightLayerCount] = { 0.86f, 0.36f, 0.80f, 0.96f };
	const float Lifts[AdvHighlightLayerCount] = { 0.6f, 2.4f, 1.6f, 0.3f };
	const float Scale = TileSize / 100.f;

	for (int32 Layer = 0; Layer < AdvHighlightLayerCount; ++Layer)
	{
		if (*Sets[Layer] == LastHighlights[Layer])
		{
			continue;
		}
		LastHighlights[Layer] = *Sets[Layer];
		UInstancedStaticMeshComponent* Component = HighlightLayers[Layer];
		Component->ClearInstances();
		for (const FIntPoint& Tile : *Sets[Layer])
		{
			if (!State.Grid.IsInBounds(Tile))
			{
				continue;
			}
			const FVector Center = TileToWorld(Tile) + FVector(0.f, 0.f, Lifts[Layer]);
			Component->AddInstance(FTransform(FRotator::ZeroRotator, Center, FVector(Sizes[Layer] * Scale, Sizes[Layer] * Scale, 0.01f)), true);
		}
	}
}

// ---------------------------------------------------------------------------------------------
// Turn control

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
	const FSimUnit* First = State.FindUnit(Active[0]);
	if (!First || First->Team != ESimTeam::Party)
	{
		return INDEX_NONE;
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
		if (Actor && (Actor->Team != ESimTeam::Party || bAutoParty))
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
		const bool bPlayerAnswers = Reactor && Reactor->Team == ESimTeam::Party && !bAutoParty;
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
	const FSimUnit* Unit = State.FindUnit(Active[0]);
	const bool bAiTurn = Unit && (Unit->Team != ESimTeam::Party || bAutoParty);
	if (!bAiTurn)
	{
		return;
	}
	AiCooldown -= DeltaSeconds;
	if (AiCooldown > 0.f)
	{
		return;
	}
	AiCooldown = AiStepSeconds;
	RunAiStep(Active[0]);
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
	Entry.World = TileToWorld(Unit->Position) + FVector(0.f, 0.f, 190.f + 28.f * Stack);
	Entry.Text = Text;
	Entry.Color = Color;
	Entry.Age = -0.25f * Stack; // stagger so a burst reads top to bottom
	FloatingTexts.Add(Entry);
	++Stack;
}

void AAdvCombatDirector::HandleEvents(const FSimCommand& Command, const TArray<FSimEvent>& Events)
{
	TMap<int32, int32> StackCounts;
	for (const FSimEvent& Event : Events)
	{
		// Intents are secret: keep them out of the on-screen log (the I overlay shows them for debugging).
		const bool bSecret = Event.Type == ESimEventType::IntentCommitted || Event.Type == ESimEventType::IntentResolved;
		const FString Line = bSecret ? FString() : SimDebugText::DescribeEvent(State, Event);
		if (!Line.IsEmpty())
		{
			Log.Add(Line);
		}

		switch (Event.Type)
		{
		case ESimEventType::Moved:
			if (AAdvUnitActor* Actor = GetUnitActor(Event.SourceId))
			{
				// Walk the commanded path up to where the unit actually stopped; card moves go straight.
				TArray<FVector> Points;
				if (Command.Type == ESimCommandType::Move && Command.ActorId == Event.SourceId)
				{
					for (const FIntPoint& Tile : Command.Path)
					{
						Points.Add(TileToWorld(Tile));
						if (Tile == Event.To)
						{
							break;
						}
					}
				}
				if (Points.Num() == 0 || !Points.Last().Equals(TileToWorld(Event.To), 1.f))
				{
					Points.Add(TileToWorld(Event.To));
				}
				Actor->QueueMove(Points);
			}
			break;
		case ESimEventType::ForcedMove:
			if (AAdvUnitActor* Actor = GetUnitActor(Event.TargetId))
			{
				Actor->QueueMove({ TileToWorld(Event.To) });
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
			ShowToast(Event.Team == ESimTeam::Party ? TEXT("Victory!  Press R for another fight") : TEXT("Defeat.  Press R to try again"), 3600.f);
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
		if (AAdvUnitActor* Actor = GetUnitActor(Unit.Id))
		{
			Actor->SyncFromSim(Unit, TileToWorld(Unit.Position), Active.Contains(Unit.Id), Unit.Id == Controlled);
		}
	}
}
