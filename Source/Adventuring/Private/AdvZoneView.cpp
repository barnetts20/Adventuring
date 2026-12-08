// Adventuring - greybox walkable zones (zone layouts steps 1 and 2: levels, links and ways through; gridless walls and walking).

#include "AdvZoneView.h"
#include "AdvCombatDirector.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "SimWorldCampaign.h"
#include "UObject/ConstructorHelpers.h"

namespace AdvZone
{
	const FLinearColor Party(1.00f, 0.80f, 0.15f);
	const FLinearColor Hover(1.00f, 0.90f, 0.20f);
	const FLinearColor PathMark(0.20f, 0.85f, 1.00f);

	/** Name, colour and shadows of each layer (EAdvZoneLayer order). */
	struct FLayerLook
	{
		const TCHAR* Name;
		FLinearColor Color;
		bool bShadows;
	};

	const FLayerLook LayerLooks[static_cast<int32>(EAdvZoneLayer::Count)] = {
		{ TEXT("Ground"), FLinearColor(0.22f, 0.34f, 0.16f), false },
		{ TEXT("Road"), FLinearColor(0.46f, 0.44f, 0.40f), false },
		{ TEXT("Trail"), FLinearColor(0.42f, 0.33f, 0.20f), false },
		{ TEXT("Floor"), FLinearColor(0.62f, 0.50f, 0.34f), false },
		{ TEXT("Door"), FLinearColor(0.40f, 0.22f, 0.08f), false },
		{ TEXT("Wall"), FLinearColor(0.20f, 0.19f, 0.18f), true },
		{ TEXT("Fence"), FLinearColor(0.38f, 0.28f, 0.16f), true },
		{ TEXT("Water"), FLinearColor(0.10f, 0.25f, 0.45f), false },
		{ TEXT("Trunk"), FLinearColor(0.25f, 0.16f, 0.08f), true },
		{ TEXT("Leaves"), FLinearColor(0.08f, 0.24f, 0.08f), true },
		{ TEXT("Rock"), FLinearColor(0.33f, 0.33f, 0.34f), true },
		{ TEXT("Rubble"), FLinearColor(0.40f, 0.37f, 0.33f), true },
		{ TEXT("Pit"), FLinearColor(0.02f, 0.02f, 0.02f), false },
		{ TEXT("Steps"), FLinearColor(0.52f, 0.46f, 0.38f), true },
		{ TEXT("Ladder"), FLinearColor(0.45f, 0.28f, 0.13f), true },
		{ TEXT("Grate"), FLinearColor(0.15f, 0.15f, 0.16f), false },
		{ TEXT("Roof"), FLinearColor(0.36f, 0.12f, 0.08f), true },
		{ TEXT("Wood"), FLinearColor(0.45f, 0.28f, 0.13f), true },
		{ TEXT("Stone"), FLinearColor(0.55f, 0.55f, 0.52f), true },
		{ TEXT("Fire"), FLinearColor(0.90f, 0.35f, 0.05f), true },
		{ TEXT("Cloth"), FLinearColor(0.55f, 0.16f, 0.16f), true },
		{ TEXT("Straw"), FLinearColor(0.75f, 0.62f, 0.25f), true },
		{ TEXT("Secret"), FLinearColor(0.65f, 0.25f, 0.95f), false },
		{ TEXT("RoadBand"), FLinearColor(0.46f, 0.44f, 0.40f), false },
		{ TEXT("TrailBand"), FLinearColor(0.42f, 0.33f, 0.20f), false },
	};

	/** How a prop is drawn: which layer, its box in cm and how high it sits. */
	struct FPropLook
	{
		const TCHAR* Id;
		EAdvZoneLayer Layer;
		FVector Size;
		float Bottom;
	};

	const FPropLook PropLooks[] = {
		{ TEXT("counter"), EAdvZoneLayer::Wood, FVector(180.f, 180.f, 100.f), 0.f },
		{ TEXT("bed"), EAdvZoneLayer::Cloth, FVector(170.f, 120.f, 55.f), 0.f },
		{ TEXT("table"), EAdvZoneLayer::Wood, FVector(140.f, 140.f, 80.f), 0.f },
		{ TEXT("hearth"), EAdvZoneLayer::Fire, FVector(160.f, 160.f, 120.f), 0.f },
		{ TEXT("barrels"), EAdvZoneLayer::Wood, FVector(130.f, 130.f, 110.f), 0.f },
		{ TEXT("shelf"), EAdvZoneLayer::Wood, FVector(180.f, 70.f, 190.f), 0.f },
		{ TEXT("altar"), EAdvZoneLayer::Stone, FVector(170.f, 120.f, 100.f), 0.f },
		{ TEXT("pew"), EAdvZoneLayer::Wood, FVector(80.f, 180.f, 60.f), 0.f },
		{ TEXT("anvil"), EAdvZoneLayer::Stone, FVector(90.f, 60.f, 80.f), 0.f },
		{ TEXT("forge"), EAdvZoneLayer::Fire, FVector(170.f, 170.f, 140.f), 0.f },
		{ TEXT("well"), EAdvZoneLayer::Stone, FVector(150.f, 150.f, 90.f), 0.f },
		{ TEXT("hay"), EAdvZoneLayer::Straw, FVector(170.f, 170.f, 120.f), 0.f },
		{ TEXT("crates"), EAdvZoneLayer::Wood, FVector(150.f, 150.f, 120.f), 0.f },
		{ TEXT("grave"), EAdvZoneLayer::Stone, FVector(60.f, 140.f, 90.f), 0.f },
		{ TEXT("stall"), EAdvZoneLayer::Cloth, FVector(180.f, 180.f, 150.f), 0.f },
		{ TEXT("log"), EAdvZoneLayer::Wood, FVector(170.f, 60.f, 50.f), 0.f },
		{ TEXT("boulder"), EAdvZoneLayer::Stone, FVector(170.f, 170.f, 130.f), 0.f },
		{ TEXT("campfire"), EAdvZoneLayer::Fire, FVector(100.f, 100.f, 40.f), 0.f },
		{ TEXT("tent"), EAdvZoneLayer::Cloth, FVector(190.f, 190.f, 170.f), 0.f },
		{ TEXT("statue"), EAdvZoneLayer::Stone, FVector(90.f, 90.f, 260.f), 0.f },
		{ TEXT("lantern"), EAdvZoneLayer::Fire, FVector(40.f, 40.f, 240.f), 0.f },
		{ TEXT("desk"), EAdvZoneLayer::Wood, FVector(160.f, 100.f, 80.f), 0.f },
		{ TEXT("post"), EAdvZoneLayer::Wood, FVector(40.f, 40.f, 200.f), 0.f },
		{ TEXT("grate"), EAdvZoneLayer::Stone, FVector(140.f, 140.f, 6.f), 0.f },
		{ TEXT("rug"), EAdvZoneLayer::Cloth, FVector(190.f, 190.f, 4.f), 0.f },
	};

	const FPropLook& LookFor(FName Id)
	{
		for (const FPropLook& Look : PropLooks)
		{
			if (Id == FName(Look.Id))
			{
				return Look;
			}
		}
		return PropLooks[12]; // crates
	}

	/** Bottom of a flat slab of each ground layer, under the level's floor. */
	float SlabBottom(EAdvZoneLayer Layer)
	{
		switch (Layer)
		{
		case EAdvZoneLayer::Road: return -18.f;
		case EAdvZoneLayer::Trail: return -19.f;
		case EAdvZoneLayer::Floor: return -15.f;
		case EAdvZoneLayer::Door: return -14.f;
		case EAdvZoneLayer::Water: return -45.f;
		case EAdvZoneLayer::Pit: return -16.f;
		default: return -20.f;
		}
	}

	/** Out of sight: what a cube is set to when it comes away. */
	FTransform Gone(const FTransform& Shown)
	{
		return FTransform(FRotator::ZeroRotator, Shown.GetLocation() - FVector(0.f, 0.f, 50000.f), FVector(0.001f));
	}

	/** A wall dropped to a 45 cm stub, standing on the same floor. */
	FTransform Stub(const FTransform& Shown)
	{
		FVector Location = Shown.GetLocation();
		FVector Scale = Shown.GetScale3D();
		const float Bottom = Location.Z - Scale.Z * 50.f;
		Scale.Z = 0.45f;
		Location.Z = Bottom + 22.5f;
		return FTransform(Shown.GetRotation(), Location, Scale);
	}

	FLinearColor NpcColor(const FSimWorldCampaign& Campaign, const FSimNpc& Npc)
	{
		const FName Band = Campaign.NpcRules.IsLoaded() ? Campaign.NpcRules.BandFor(Npc.Attitude) : FName(TEXT("neutral"));
		if (Band == FName(TEXT("hostile")))
		{
			return FLinearColor(0.85f, 0.08f, 0.05f);
		}
		if (Band == FName(TEXT("unfriendly")))
		{
			return FLinearColor(0.90f, 0.45f, 0.10f);
		}
		if (Band == FName(TEXT("friendly")))
		{
			return FLinearColor(0.20f, 0.75f, 0.25f);
		}
		if (Band == FName(TEXT("helpful")))
		{
			return FLinearColor(0.20f, 0.70f, 0.90f);
		}
		return FLinearColor(0.80f, 0.80f, 0.78f);
	}

	/** A run of the same flat slab along a row, drawn as one box (at most RunCells long, so a bent row stays covered). */
	constexpr int32 RunCells = 4;

	struct FSlabRun
	{
		EAdvZoneLayer Layer = EAdvZoneLayer::Ground;
		int32 X = INDEX_NONE;
		int32 Length = 0;
	};
}

AAdvZoneView::AAdvZoneView()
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
}

FSimWorldCampaign* AAdvZoneView::GetCampaign() const
{
	AAdvCombatDirector* Boss = Director.Get();
	return Boss ? Boss->GetWorldCampaign(false) : nullptr;
}

// ---------------------------------------------------------------- building blocks

UInstancedStaticMeshComponent* AAdvZoneView::MakeLayer(const FString& Name, const FLinearColor& Color, bool bShadows, UStaticMesh* Mesh)
{
	UInstancedStaticMeshComponent* Layer = NewObject<UInstancedStaticMeshComponent>(this, MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), FName(*Name)));
	Layer->SetStaticMesh(Mesh ? Mesh : CubeMesh.Get());
	Layer->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Layer->SetCastShadow(bShadows);
	Layer->SetupAttachment(Root);
	Layer->RegisterComponent();
	if (BaseMaterial)
	{
		UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(BaseMaterial, this);
		Material->SetVectorParameterValue(TEXT("Color"), Color);
		Layer->SetMaterial(0, Material);
	}
	Built.Add(Layer);
	return Layer;
}

UStaticMeshComponent* AAdvZoneView::MakeToken(const FString& Name, const FLinearColor& Color, const FVector& Scale)
{
	UStaticMeshComponent* Token = NewObject<UStaticMeshComponent>(this, MakeUniqueObjectName(this, UStaticMeshComponent::StaticClass(), FName(*Name)));
	Token->SetStaticMesh(CylinderMesh);
	Token->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Token->SetupAttachment(Root);
	Token->SetWorldScale3D(Scale);
	Token->RegisterComponent();
	if (BaseMaterial)
	{
		UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(BaseMaterial, this);
		Material->SetVectorParameterValue(TEXT("Color"), Color);
		Token->SetMaterial(0, Material);
	}
	Built.Add(Token);
	return Token;
}

UTextRenderComponent* AAdvZoneView::MakeLabel(const FString& Text, const FVector& Location, const FColor& Color, float Size)
{
	UTextRenderComponent* Label = NewObject<UTextRenderComponent>(this, MakeUniqueObjectName(this, UTextRenderComponent::StaticClass(), TEXT("Label")));
	Label->SetupAttachment(Root);
	Label->SetText(FText::FromString(Text));
	Label->SetTextRenderColor(Color);
	Label->SetWorldSize(Size);
	Label->SetHorizontalAlignment(EHTA_Center);
	Label->SetVerticalAlignment(EVRTA_TextBottom);
	Label->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Label->SetCastShadow(false);
	Label->RegisterComponent();
	Label->SetWorldLocation(Location);
	Built.Add(Label);
	Labels.Add(Label);
	return Label;
}

UTextRenderComponent* AAdvZoneView::MakeLevelLabel(int32 Level, const FString& Text, const FVector& Location, const FColor& Color, float Size)
{
	UTextRenderComponent* Label = MakeLabel(Text, Location, Color, Size);
	LevelParts.FindOrAdd(Level).Extras.Add(Label);
	Label->SetVisibility(IsLevelShown(Level));
	return Label;
}

UInstancedStaticMeshComponent* AAdvZoneView::GetLayer(int32 Level, EAdvZoneLayer Layer)
{
	const int32 Kind = static_cast<int32>(Layer);
	if (UInstancedStaticMeshComponent* Found = LevelParts.FindOrAdd(Level).Layers[Kind])
	{
		return Found;
	}
	const AdvZone::FLayerLook& Look = AdvZone::LayerLooks[Kind];
	// Road and trail patches are round (the engine cylinder), so a road's edge runs smooth; everything else is a box.
	const bool bRound = Layer == EAdvZoneLayer::Road || Layer == EAdvZoneLayer::Trail;
	UInstancedStaticMeshComponent* Made = MakeLayer(FString::Printf(TEXT("%s%+d"), Look.Name, Level), Look.Color, Look.bShadows, bRound ? CylinderMesh.Get() : nullptr);
	Made->SetVisibility(IsLevelShown(Level) && !(Layer == EAdvZoneLayer::Roof && bRoofsOff));
	LevelParts.FindChecked(Level).Layers[Kind] = Made;
	return Made;
}

FAdvZoneInstance AAdvZoneView::AddBox(EAdvZoneLayer Layer, const FIntVector& Cell, const FVector& SizeCm, float BottomZ, const FVector2D& Offset)
{
	// The engine cube is 100 cm, centred on its origin. Local space: the actor's own. Turned with the ground under the cell.
	const float Yaw = CellYaw(Cell);
	const FVector Turned = FRotator(0.f, Yaw, 0.f).RotateVector(FVector(Offset.X, Offset.Y, 0.f));
	const FVector Center = CellToWorld(Cell, BottomZ + SizeCm.Z * 0.5f) - GetActorLocation() + Turned;
	return AddBoxAt(Layer, Cell.Z, Center, SizeCm, Yaw);
}

float AAdvZoneView::CellYaw(const FIntVector& Cell) const
{
	// The plan's +X is the world's +Y; a turn of the plan by A (from +X towards +Y) is a yaw of A here too.
	return FMath::RadiansToDegrees(static_cast<float>(Layout.AngleOf(Cell)));
}

FAdvZoneInstance AAdvZoneView::AddRunBox(EAdvZoneLayer Layer, const FIntVector& First, const FIntVector& Last, float Height, float BottomZ, float Pad)
{
	const FVector From = CellToWorld(First, BottomZ + Height * 0.5f) - GetActorLocation();
	const FVector To = CellToWorld(Last, BottomZ + Height * 0.5f) - GetActorLocation();
	// Across: as far apart as the rows lie at the first cell (the warp can stretch them); along: the run plus a cell.
	const FIntVector Below = First + FIntVector(0, 1, 0);
	const FIntVector Beside = First + FIntVector(1, 0, 0);
	const float Across = Layout.InBounds(Below) ? static_cast<float>(FVector::Dist2D(CellToWorld(First), CellToWorld(Below))) : CellSize;
	const float Step = Layout.InBounds(Beside) ? static_cast<float>(FVector::Dist2D(CellToWorld(First), CellToWorld(Beside))) : CellSize;
	const FVector Along = To - From;
	const float Length = static_cast<float>(Along.Size2D());
	// The box's Y runs along the row: yaw so its +Y points from First to Last.
	const float Yaw = Length > 1.f ? FMath::RadiansToDegrees(FMath::Atan2(static_cast<float>(-Along.X), static_cast<float>(Along.Y))) : CellYaw(First);
	return AddBoxAt(Layer, First.Z, (From + To) * 0.5f, FVector(Across + Pad, Length + Step + Pad, Height), Yaw);
}

void AAdvZoneView::AddRoadCell(const FIntVector& Cell, bool bRoad)
{
	const float Width = static_cast<float>(SimZoneLayout::RoadRound * 2.0) * CellSize / static_cast<float>(SimGeo::TileSize);
	const EAdvZoneLayer Patch = bRoad ? EAdvZoneLayer::Road : EAdvZoneLayer::Trail;
	const EAdvZoneLayer Band = bRoad ? EAdvZoneLayer::RoadBand : EAdvZoneLayer::TrailBand;
	const ESimZoneCell Kind = Layout.At(Cell);
	const float Bottom = AdvZone::SlabBottom(Patch);
	AddBoxAt(Patch, Cell.Z, CellToWorld(Cell, Bottom + 10.f) - GetActorLocation(), FVector(Width, Width, 20.f), 0.f);
	for (const FIntVector& Step : { FIntVector(1, 0, 0), FIntVector(0, 1, 0), FIntVector(1, 1, 0), FIntVector(-1, 1, 0) })
	{
		const FIntVector Next = Cell + Step;
		if (!Layout.InBounds(Next) || Layout.At(Next) != Kind)
		{
			continue;
		}
		const FVector From = CellToWorld(Cell, Bottom + 10.f) - GetActorLocation();
		const FVector To = CellToWorld(Next, Bottom + 10.f) - GetActorLocation();
		const FVector Along = To - From;
		const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(static_cast<float>(Along.Y), static_cast<float>(Along.X)));
		AddBoxAt(Band, Cell.Z, (From + To) * 0.5f, FVector(Along.Size2D(), Width, 20.f), Yaw);
	}
}

FAdvZoneInstance AAdvZoneView::AddBoxAt(EAdvZoneLayer Layer, int32 Level, const FVector& LocalCenter, const FVector& SizeCm, float Yaw)
{
	FAdvZoneInstance Out;
	Out.Mesh = GetLayer(Level, Layer);
	Out.Layer = Layer;
	Out.Level = Level;
	Out.Shown = FTransform(FRotator(0.f, Yaw, 0.f), LocalCenter, SizeCm / 100.f);
	if (bBuilding)
	{
		TArray<FTransform>& Pending = LevelParts.FindChecked(Level).Pending[static_cast<int32>(Layer)];
		Out.Index = Out.Mesh->GetInstanceCount() + Pending.Num();
		Pending.Add(Out.Shown);
	}
	else
	{
		Out.Index = Out.Mesh->AddInstance(Out.Shown);
	}
	if (Collect)
	{
		Collect->Add(Out);
	}
	return Out;
}

void AAdvZoneView::AddRing(EAdvZoneLayer Layer, const FIntVector& Cell, float BottomZ)
{
	const float C = CellSize;
	const float Edge = C * 0.5f - 8.f;
	AddBox(Layer, Cell, FVector(16.f, C, 14.f), BottomZ, FVector2D(Edge, 0.f));
	AddBox(Layer, Cell, FVector(16.f, C, 14.f), BottomZ, FVector2D(-Edge, 0.f));
	AddBox(Layer, Cell, FVector(C, 16.f, 14.f), BottomZ, FVector2D(0.f, Edge));
	AddBox(Layer, Cell, FVector(C, 16.f, 14.f), BottomZ, FVector2D(0.f, -Edge));
}

EAdvZoneLayer AAdvZoneView::PlainAround(const FIntVector& Cell) const
{
	const FIntVector Steps[] = { FIntVector(1, 0, 0), FIntVector(-1, 0, 0), FIntVector(0, 1, 0), FIntVector(0, -1, 0) };
	for (const FIntVector& Step : Steps)
	{
		const FIntVector Near = Cell + Step;
		if (!Layout.InBounds(Near))
		{
			continue;
		}
		switch (Layout.At(Near))
		{
		case ESimZoneCell::Ground: return EAdvZoneLayer::Ground;
		case ESimZoneCell::Road:
		case ESimZoneCell::Path: return EAdvZoneLayer::Ground; // roads are round patches over ground
		case ESimZoneCell::Floor: return EAdvZoneLayer::Floor;
		default: break;
		}
	}
	return Cell.Z == 0 ? EAdvZoneLayer::Ground : EAdvZoneLayer::Floor;
}

void AAdvZoneView::FlushPending()
{
	for (TPair<int32, FAdvZoneLevel>& Pair : LevelParts)
	{
		for (int32 Kind = 0; Kind < static_cast<int32>(EAdvZoneLayer::Count); ++Kind)
		{
			TArray<FTransform>& Pending = Pair.Value.Pending[Kind];
			if (Pending.Num() > 0 && Pair.Value.Layers[Kind])
			{
				Pair.Value.Layers[Kind]->AddInstances(Pending, false);
			}
			Pending.Empty();
		}
	}
}

FVector AAdvZoneView::CellToWorld(const FIntVector& Cell, float Z) const
{
	// Cell X runs east (+Y in the world), cell Y south (-X): north is up, as in the layout's pictures. Each level a storey.
	// Organic zones: where the cell's middle lies on the ground, through the warp.
	return PointToWorld(Layout.PointOf(Cell), Cell.Z, Z);
}

FVector AAdvZoneView::PointToWorld(const FSimPos& Point, int32 Level, float Z) const
{
	// The same frame as CellToWorld: a cell's middle in metres lands on its CellToWorld. (The ground's width: the turned
	// buildings' plans past it are only an atlas, and land on the ground through their pieces.)
	const float HalfW = Layout.GroundWidth() * 0.5f;
	const float HalfH = Layout.Height * 0.5f;
	const float Tile = static_cast<float>(SimGeo::TileSize);
	return GetActorLocation() + FVector(-(static_cast<float>(Point.Y) / Tile - HalfH) * CellSize, (static_cast<float>(Point.X) / Tile - HalfW) * CellSize,
		Level * StoreyHeight + Z);
}

bool AAdvZoneView::WorldToPoint(const FVector& World, FSimPos& OutPoint) const
{
	if (ShownZone == INDEX_NONE)
	{
		return false;
	}
	const FVector Local = World - GetActorLocation();
	const double Tile = SimGeo::TileSize;
	OutPoint = FSimPos((Local.Y / CellSize + Layout.GroundWidth() * 0.5) * Tile, (-Local.X / CellSize + Layout.Height * 0.5) * Tile);
	return OutPoint.X >= 0.0 && OutPoint.Y >= 0.0 && OutPoint.X < Layout.GroundWidth() * Tile && OutPoint.Y < Layout.Height * Tile;
}

bool AAdvZoneView::WorldToCell(const FVector& World, int32 Level, FIntVector& OutCell) const
{
	if (ShownZone == INDEX_NONE)
	{
		return false;
	}
	FSimPos Point;
	WorldToPoint(World, Point);
	OutCell = Layout.CellOf(Point, Level);
	return Layout.InBounds(OutCell);
}

bool AAdvZoneView::IsLevelShown(int32 Level) const
{
	// Below ground only the party's own level; above it everything from the ground up (buildings cut away instead).
	return ViewLevel < 0 ? Level == ViewLevel : Level >= 0;
}

// ---------------------------------------------------------------- building the zone

void AAdvZoneView::ClearZone()
{
	for (UActorComponent* Component : Built)
	{
		if (Component)
		{
			Component->DestroyComponent();
		}
	}
	Built.Reset();
	Labels.Reset();
	LevelParts.Reset();
	Buildings.Reset();
	BuildingOfLot.Reset();
	InteriorCells.Reset();
	Disguises.Reset();
	NpcTokens.Reset();
	ShownHiddenWays.Reset();
	Collect = nullptr;
	bBuilding = false;
	PartyToken = nullptr;
	HoverLayer = nullptr;
	PathLayer = nullptr;
	HoverLabel = nullptr;
	Route.Reset();
	bLegStarted = false;
	TalkAfterWalk = INDEX_NONE;
	bCatchUp = false;
	Layout = FSimZoneLayout();
	ShownZone = INDEX_NONE;
	LastRevision = -1;
	ViewLevel = 0;
	CutBuilding = INDEX_NONE;
	CutLevel = 0;
	bCutDirty = true;
}

void AAdvZoneView::ShowZone(const FSimWorldCampaign& Campaign, bool bForce)
{
	const FSimZoneLayout* Source = Campaign.CurrentLayout();
	const int64 Seed = static_cast<int64>(Campaign.CampaignSeed);
	if (!Source || Source->Cells.Num() == 0)
	{
		ClearZone();
		return;
	}
	if (!bForce && ShownZone == Campaign.Zone && ShownSeed == Seed)
	{
		return;
	}
	ClearZone();
	Layout = *Source;
	ShownZone = Campaign.Zone;
	ShownSeed = Seed;
	ViewLevel = Layout.InBounds(Campaign.PartyCell) ? Campaign.PartyCell.Z : 0;
	const FSimArea* Area = Campaign.CurrentArea();
	const float C = CellSize;
	const float WallHeight = StoreyHeight - 30.f;
	bBuilding = true;

	// Buildings, and the cells under their roofs on every level.
	for (int32 LotIndex = 0; LotIndex < Layout.Lots.Num(); ++LotIndex)
	{
		const FSimZoneLot& Lot = Layout.Lots[LotIndex];
		if (!Lot.IsBuilding())
		{
			continue;
		}
		FAdvZoneBuilding Parts;
		Parts.Lot = LotIndex;
		BuildingOfLot.Add(LotIndex, Buildings.Num());
		Buildings.Add(Parts);
		for (const FIntVector& Cell : Lot.Interior)
		{
			InteriorCells.Add(Layout.ToIndex(Cell));
		}
	}
	// A roof over each roofed cell with nothing roofed above it (the top floor, and lower wings), a box per run along a row.
	for (FAdvZoneBuilding& Parts : Buildings)
	{
		TArray<FIntVector> Roofed;
		for (const FIntVector& Cell : Layout.Lots[Parts.Lot].Interior)
		{
			const FIntVector Above = Cell + FIntVector(0, 0, 1);
			if (!Layout.InBounds(Above) || !InteriorCells.Contains(Layout.ToIndex(Above)))
			{
				Roofed.Add(Cell);
			}
		}
		Roofed.Sort([](const FIntVector& A, const FIntVector& B)
		{
			return A.Z != B.Z ? A.Z < B.Z : (A.Y != B.Y ? A.Y < B.Y : A.X < B.X);
		});
		Collect = &Parts.Parts;
		for (int32 Start = 0; Start < Roofed.Num();)
		{
			int32 End = Start + 1;
			while (End < Roofed.Num() && End - Start < AdvZone::RunCells * 2 && Roofed[End] == Roofed[End - 1] + FIntVector(1, 0, 0))
			{
				++End;
			}
			AddRunBox(EAdvZoneLayer::Roof, Roofed[Start], Roofed[End - 1], 30.f, WallHeight, 6.f);
			Start = End;
		}
		Collect = nullptr;
	}

	// Hidden links not found yet: the cells that hide them (a trap door, a secret door, a sinkhole).
	TMap<int32, int32> HiddenAt;
	for (int32 LinkIndex = 0; LinkIndex < Layout.Links.Num(); ++LinkIndex)
	{
		const FSimZoneLink& Link = Layout.Links[LinkIndex];
		if (!Link.bHidden || Link.bFound)
		{
			continue;
		}
		for (const FIntVector& End : { Link.A, Link.B })
		{
			if (!Layout.InBounds(End))
			{
				continue;
			}
			const ESimZoneCell Kind = Layout.At(End);
			if (Kind == ESimZoneCell::Hatch || Kind == ESimZoneCell::SecretDoor || Kind == ESimZoneCell::Hole)
			{
				HiddenAt.Add(Layout.ToIndex(End), LinkIndex);
			}
		}
	}

	for (const int32 Level : Layout.Levels)
	{
		for (int32 Y = 0; Y < Layout.Height; ++Y)
		{
			AdvZone::FSlabRun Run;
			auto EndRun = [&]()
			{
				if (Run.Length > 0)
				{
					AddRunBox(Run.Layer, FIntVector(Run.X, Y, Level), FIntVector(Run.X + Run.Length - 1, Y, Level), 20.f, AdvZone::SlabBottom(Run.Layer), 4.f);
				}
				Run = AdvZone::FSlabRun();
			};
			for (int32 X = 0; X < Layout.Width; ++X)
			{
				const FIntVector P(X, Y, Level);
				const int32 Index = Layout.ToIndex(P);
				const ESimZoneCell Kind = Layout.Cells[Index];
				if (Kind == ESimZoneCell::Void)
				{
					EndRun();
					continue;
				}
				const int32 LotIndex = Layout.LotAt[Index];
				const int32* BuildingPtr = LotIndex != INDEX_NONE ? BuildingOfLot.Find(LotIndex) : nullptr;
				const bool bInterior = InteriorCells.Contains(Index);
				const int32* Hidden = HiddenAt.Find(Index);
				const int32 LinkIndex = Layout.LinkAtCell(P);
				const FSimZoneLink* Link = Layout.Links.IsValidIndex(LinkIndex) ? &Layout.Links[LinkIndex] : nullptr;
				// What comes away with the cutaway: everything of a building above the ground floor, and its walls.
				const bool bWallLike = Kind == ESimZoneCell::Wall || Kind == ESimZoneCell::SecretDoor;
				const int32 Building = BuildingPtr && (Level > 0 || (Level == 0 && bInterior && bWallLike)) ? *BuildingPtr : INDEX_NONE;

				// The flat slab under the cell, if any.
				bool bSlab = true;
				EAdvZoneLayer Slab = EAdvZoneLayer::Ground;
				switch (Kind)
				{
				// Roads and trails: ground under them, and their round patches on top (below).
				case ESimZoneCell::Road:
				case ESimZoneCell::Path: Slab = EAdvZoneLayer::Ground; break;
				case ESimZoneCell::Floor: Slab = EAdvZoneLayer::Floor; break;
				case ESimZoneCell::Door: Slab = EAdvZoneLayer::Door; break;
				case ESimZoneCell::Water: Slab = EAdvZoneLayer::Water; break;
				case ESimZoneCell::Stairs:
				case ESimZoneCell::StairsDown: Slab = EAdvZoneLayer::Pit; break;
				case ESimZoneCell::StairsUp:
				case ESimZoneCell::Ladder:
				case ESimZoneCell::Hatch: Slab = PlainAround(P); break;
				case ESimZoneCell::Hole: Slab = Hidden ? PlainAround(P) : EAdvZoneLayer::Pit; break;
				// Gridless: walls are thin, so the ground runs on under them (a hidden secret door is just more wall).
				case ESimZoneCell::SecretDoor: Slab = Hidden ? PlainAround(P) : EAdvZoneLayer::Door; break;
				case ESimZoneCell::Wall:
				case ESimZoneCell::Rock: Slab = PlainAround(P); break;
				default: break;
				}
				// A ladder's top end: an opening in the floor.
				const bool bLadderTop = Kind == ESimZoneCell::Ladder && Link && Link->B == P && Link->A.Z < P.Z;
				if (bLadderTop)
				{
					Slab = EAdvZoneLayer::Pit;
				}

				TArray<FAdvZoneInstance> CellParts;
				const bool bOwnBoxes = Building != INDEX_NONE || Hidden != nullptr;
				if (bSlab && !bOwnBoxes && Slab != EAdvZoneLayer::Pit)
				{
					// Plain ground merges with its neighbours along the row.
					if (Run.Length > 0 && Run.Layer == Slab && Run.X + Run.Length == X && Run.Length < AdvZone::RunCells)
					{
						++Run.Length;
					}
					else
					{
						EndRun();
						Run.Layer = Slab;
						Run.X = X;
						Run.Length = 1;
					}
				}
				else
				{
					EndRun();
				}
				Collect = bOwnBoxes ? &CellParts : nullptr;
				if (bSlab && (bOwnBoxes || Slab == EAdvZoneLayer::Pit))
				{
					AddBox(Slab, P, FVector(C, C, 20.f), Kind == ESimZoneCell::Hole ? -60.f : AdvZone::SlabBottom(Slab));
				}

				switch (Kind)
				{
				case ESimZoneCell::SecretDoor:
					// Walls and fences are the ground's segments (below); a found secret door gets its ring.
					if (!Hidden)
					{
						AddRing(EAdvZoneLayer::Secret, P, 0.f);
					}
					break;
				case ESimZoneCell::Road:
				case ESimZoneCell::Path:
					AddRoadCell(P, Kind == ESimZoneCell::Road);
					break;
				// Trees and rocks are drawn from the ground's solids (below): they sit off their cells' middles.
				case ESimZoneCell::Rubble:
					AddBox(EAdvZoneLayer::Rubble, P, FVector(80.f, 90.f, 35.f), 0.f, FVector2D(-35.f, 30.f));
					AddBox(EAdvZoneLayer::Rubble, P, FVector(60.f, 70.f, 25.f), 0.f, FVector2D(40.f, -35.f));
					break;
				case ESimZoneCell::StairsUp:
					// Four steps climbing north to the floor above.
					for (int32 StepIndex = 0; StepIndex < 4; ++StepIndex)
					{
						AddBox(EAdvZoneLayer::Steps, P, FVector(C * 0.25f, C * 0.9f, StoreyHeight * (StepIndex + 1) * 0.25f), 0.f,
							FVector2D((StepIndex - 1.5f) * C * 0.25f, 0.f));
					}
					break;
				case ESimZoneCell::Ladder:
				{
					const float Height = bLadderTop ? 100.f : StoreyHeight;
					AddBox(EAdvZoneLayer::Ladder, P, FVector(12.f, 12.f, Height), 0.f, FVector2D(0.f, -C * 0.3f));
					AddBox(EAdvZoneLayer::Ladder, P, FVector(12.f, 12.f, Height), 0.f, FVector2D(0.f, C * 0.3f));
					for (float Rung = 50.f; Rung < Height; Rung += 70.f)
					{
						AddBox(EAdvZoneLayer::Ladder, P, FVector(8.f, C * 0.6f, 8.f), Rung);
					}
					break;
				}
				case ESimZoneCell::Hatch:
					if (!Hidden)
					{
						AddBox(EAdvZoneLayer::Grate, P, FVector(C * 0.8f, C * 0.8f, 10.f), -6.f);
						if (Link && Link->bHidden)
						{
							AddRing(EAdvZoneLayer::Secret, P, 0.f);
						}
					}
					break;
				case ESimZoneCell::Hole:
					if (!Hidden && Link && Link->bHidden)
					{
						AddRing(EAdvZoneLayer::Secret, P, 0.f);
					}
					break;
				default:
					break;
				}
				Collect = nullptr;
				if (Building != INDEX_NONE)
				{
					Buildings[Building].Parts.Append(CellParts);
				}
				if (Hidden)
				{
					Disguises.FindOrAdd(*Hidden).Append(CellParts);
				}
			}
			EndRun();
		}
	}
	// The walls: the ground's thin segments, and its lone posts.
	for (const int32 Level : Layout.Levels)
	{
		const FSimGrid* Ground = Layout.GroundOf(Level);
		if (!Ground)
		{
			continue;
		}
		for (const FSimWall& Wall : Ground->Walls)
		{
			AddWallSegment(Wall, Level, &HiddenAt);
		}
		// Posts, trees and rocks where the ground has them (off their cells' middles, of any size).
		const float UnitsPerMetre = CellSize / static_cast<float>(SimGeo::TileSize);
		for (int32 SolidIndex = 0; SolidIndex < Ground->Solids.Num(); ++SolidIndex)
		{
			const FSimSolid& Solid = Ground->Solids[SolidIndex];
			const bool bPost = Solid.Kind == FName(TEXT("post"));
			const bool bTree = Solid.Kind == FName(TEXT("tree"));
			const bool bRock = Solid.Kind == FName(TEXT("rock"));
			if (!(bPost || bTree || bRock) || Solid.Points.Num() == 0)
			{
				continue;
			}
			FSimPos Middle(0.0, 0.0);
			for (const FSimPos& Point : Solid.Points)
			{
				Middle = Middle + Point;
			}
			Middle = Middle * (1.0 / Solid.Points.Num());
			const float Radius = static_cast<float>(SimGeo::Distance(Middle, Solid.Points[0])) * UnitsPerMetre;
			const FSimPos Spoke = Solid.Points[0] - Middle;
			const float Yaw = FMath::RadiansToDegrees(static_cast<float>(FMath::Atan2(Spoke.X, -Spoke.Y)));
			const FVector Base = PointToWorld(Middle, Level) - GetActorLocation();
			if (bPost)
			{
				const float PostHeight = Solid.bLow ? 110.f : (Level < 0 ? UndergroundWallHeight : 260.f);
				AddBoxAt(Solid.bLow ? EAdvZoneLayer::Fence : EAdvZoneLayer::Wall, Level, Base + FVector(0.f, 0.f, PostHeight * 0.5f), FVector(45.f, 45.f, PostHeight), Yaw);
			}
			else if (bTree)
			{
				// A trunk under a crown about four times its width.
				const float Trunk = FMath::Max(25.f, Radius * 0.6f);
				AddBoxAt(EAdvZoneLayer::Trunk, Level, Base + FVector(0.f, 0.f, 85.f), FVector(Trunk, Trunk, 170.f), Yaw);
				AddBoxAt(EAdvZoneLayer::Leaves, Level, Base + FVector(0.f, 0.f, 230.f), FVector(Radius * 3.f, Radius * 3.f, 160.f), Yaw + 20.f);
			}
			else
			{
				const float RockHeight = Level < 0 ? UndergroundWallHeight : 120.f + 25.f * static_cast<float>(SolidIndex % 4);
				AddBoxAt(EAdvZoneLayer::Rock, Level, Base + FVector(0.f, 0.f, RockHeight * 0.5f - 20.f), FVector(Radius * 1.7f, Radius * 1.7f, RockHeight), Yaw);
			}
		}
	}
	for (const FSimZoneProp& Prop : Layout.Props)
	{
		const AdvZone::FPropLook& Look = AdvZone::LookFor(Prop.Id);
		// Turned with its lot: the box's X and Y swap on a quarter turn.
		const bool bTurned = (Prop.Rotation & 1) != 0;
		const FVector Size = bTurned ? FVector(Look.Size.Y, Look.Size.X, Look.Size.Z) : Look.Size;
		const int32* Building = Prop.Cell.Z > 0 && Prop.Lot != INDEX_NONE ? BuildingOfLot.Find(Prop.Lot) : nullptr;
		Collect = Building ? &Buildings[*Building].Parts : nullptr;
		AddBox(Look.Layer, Prop.Cell, Size, Look.Bottom);
		Collect = nullptr;
	}
	FlushPending();
	bBuilding = false;

	// Names over the places, the ways out, the way down.
	for (const FSimZoneLot& Lot : Layout.Lots)
	{
		if (Area && Area->Locations.IsValidIndex(Lot.Location))
		{
			const FIntVector At = Lot.Front.X != INDEX_NONE ? Lot.Front : FIntVector(Lot.Min.X + Lot.Size.X / 2, Lot.Min.Y + Lot.Size.Y / 2, 0);
			const float Over = Lot.IsBuilding() ? WallHeight + 90.f + FMath::Max(0, Lot.HighestLevel - At.Z) * StoreyHeight : 180.f;
			MakeLevelLabel(At.Z, Area->Locations[Lot.Location].Name, CellToWorld(At, Over), FColor(255, 236, 170), 90.f);
		}
		if (Lot.Stairs.X != INDEX_NONE)
		{
			MakeLevelLabel(Lot.Stairs.Z, TEXT("the way down"), CellToWorld(Lot.Stairs, 60.f), FColor(200, 200, 200), 60.f);
		}
	}
	for (const FSimZoneEntry& Entry : Layout.Entries)
	{
		if (!Entry.bHidden)
		{
			MakeLevelLabel(Entry.Cell.Z, Campaign.DescribeWay(Entry), CellToWorld(Entry.Cell, 160.f), FColor::White, 80.f);
		}
	}

	PartyToken = MakeToken(TEXT("Party"), AdvZone::Party, FVector(0.9f, 0.9f, 1.1f));
	HoverLayer = MakeLayer(TEXT("Hover"), AdvZone::Hover, false);
	PathLayer = MakeLayer(TEXT("PathMarks"), AdvZone::PathMark, false);
	HoverLabel = MakeLabel(FString(), GetActorLocation(), FColor::White, 70.f);
	TokenLocation = Layout.InBounds(Campaign.PartyCell) ? PointToWorld(Campaign.PartyPos, Campaign.PartyCell.Z) : GetActorLocation();
	ApplyLevels();
	Refresh(Campaign);
	bCutDirty = true;
	bWantsFocus = true;
	bFocusInstant = true;
}

void AAdvZoneView::Refresh(const FSimWorldCampaign& Campaign)
{
	LastRevision = Campaign.Revision;
	const FSimZoneLayout* Source = Campaign.CurrentLayout();
	if (Source && Source->Npcs.Num() != Layout.Npcs.Num())
	{
		Layout.Npcs = Source->Npcs;
		Layout.Spots = Source->Spots;
	}
	// NPC tokens, coloured by how they feel about the party.
	for (const FSimZoneNpcPlacement& Placement : Layout.Npcs)
	{
		if (!Campaign.Npcs.IsValidIndex(Placement.Key))
		{
			continue;
		}
		const FSimNpc& Npc = Campaign.Npcs[Placement.Key];
		TObjectPtr<UStaticMeshComponent>* Found = NpcTokens.Find(Placement.Key);
		UStaticMeshComponent* Token = Found ? Found->Get() : nullptr;
		if (!Token)
		{
			Token = MakeToken(FString::Printf(TEXT("Npc%d"), Placement.Key), AdvZone::NpcColor(Campaign, Npc), FVector(0.55f, 0.55f, 0.85f));
			Token->SetWorldLocation(CellToWorld(Placement.Cell, 85.f));
			Token->SetVisibility(IsLevelShown(Placement.Cell.Z));
			LevelParts.FindOrAdd(Placement.Cell.Z).Extras.Add(Token);
			NpcTokens.Add(Placement.Key, Token);
			MakeLevelLabel(Placement.Cell.Z, FString::Printf(TEXT("%s, %s"), *Npc.Name, *Npc.Role), CellToWorld(Placement.Cell, 190.f),
				Npc.bNamed ? FColor(255, 210, 90) : FColor(230, 230, 230), 55.f);
		}
		else if (UMaterialInstanceDynamic* Material = Cast<UMaterialInstanceDynamic>(Token->GetMaterial(0)))
		{
			Material->SetVectorParameterValue(TEXT("Color"), AdvZone::NpcColor(Campaign, Npc));
		}
	}
	// Hidden ways the party has found.
	for (int32 Index = 0; Index < Layout.Entries.Num(); ++Index)
	{
		const FSimZoneEntry& Entry = Layout.Entries[Index];
		if (Entry.bHidden && !ShownHiddenWays.Contains(Index) && Campaign.Knowledge.IsKnown(Entry.To))
		{
			ShownHiddenWays.Add(Index);
			AddRing(EAdvZoneLayer::Secret, Entry.Cell, 0.f);
			MakeLevelLabel(Entry.Cell.Z, Campaign.DescribeWay(Entry), CellToWorld(Entry.Cell, 120.f), FColor(220, 170, 255), 60.f);
		}
	}
	// Hidden links the party has found since.
	if (Source)
	{
		TArray<int32> Waiting;
		Disguises.GetKeys(Waiting);
		for (const int32 LinkIndex : Waiting)
		{
			if (Source->Links.IsValidIndex(LinkIndex) && Source->Links[LinkIndex].bFound)
			{
				RevealLink(Campaign, LinkIndex);
			}
		}
	}
	if (!IsWalking() && Layout.InBounds(Campaign.PartyCell) && Campaign.PartyPos.IsSet())
	{
		TokenLocation = PointToWorld(Campaign.PartyPos, Campaign.PartyCell.Z);
	}
}

void AAdvZoneView::RevealLink(const FSimWorldCampaign& Campaign, int32 LinkIndex)
{
	TArray<FAdvZoneInstance> Hide;
	Disguises.RemoveAndCopyValue(LinkIndex, Hide);
	TSet<UInstancedStaticMeshComponent*> Touched;
	for (const FAdvZoneInstance& Instance : Hide)
	{
		SetInstance(Instance, AdvZone::Gone(Instance.Shown), Touched);
		// Gone for good: the cutaway mustn't bring it back.
		for (FAdvZoneBuilding& Parts : Buildings)
		{
			Parts.Parts.RemoveAll([&Instance](const FAdvZoneInstance& Part)
			{
				return Part.Mesh == Instance.Mesh && Part.Index == Instance.Index;
			});
		}
	}
	for (UInstancedStaticMeshComponent* Mesh : Touched)
	{
		Mesh->MarkRenderStateDirty();
	}
	if (!Layout.Links.IsValidIndex(LinkIndex))
	{
		return;
	}
	FSimZoneLink& Link = Layout.Links[LinkIndex];
	Link.bFound = true;
	const float C = CellSize;
	for (const FIntVector& End : { Link.A, Link.B })
	{
		if (!Layout.InBounds(End) || (End == Link.B && Link.A == Link.B))
		{
			continue;
		}
		const ESimZoneCell Kind = Layout.At(End);
		const TCHAR* Name = nullptr;
		if (Kind == ESimZoneCell::SecretDoor)
		{
			AddBox(EAdvZoneLayer::Door, End, FVector(C, C, 20.f), AdvZone::SlabBottom(EAdvZoneLayer::Door));
			Name = TEXT("secret door");
			// The wall through it came away with its disguise: the ground now has stubs up to the doorway's edges.
			const FSimZoneLayout* Source = Campaign.CurrentLayout();
			const FSimGrid* Ground = Source ? Source->GroundOf(End.Z) : nullptr;
			if (Ground)
			{
				Layout.Grounds.Add(End.Z, *Ground);
				// (Measured on the plan: the stubs end half a cell from the doorway's middle.)
				const FSimPos Door = SimZoneLayout::PlanCentre(End);
				const double Edge = 0.5 * SimGeo::TileSize;
				for (const FSimWall& Wall : Ground->Walls)
				{
					const FSimPos PlanA = Layout.PlanOf(Wall.A, End.Z);
					const FSimPos PlanB = Layout.PlanOf(Wall.B, End.Z);
					const bool bToDoor = FMath::Abs(SimGeo::Distance(PlanA, Door) - Edge) < 0.01 || FMath::Abs(SimGeo::Distance(PlanB, Door) - Edge) < 0.01;
					if (bToDoor)
					{
						AddWallSegment(Wall, End.Z, nullptr);
					}
				}
			}
		}
		else if (Kind == ESimZoneCell::Hatch)
		{
			AddBox(EAdvZoneLayer::Grate, End, FVector(C * 0.8f, C * 0.8f, 10.f), -6.f);
			Name = TEXT("trap door");
		}
		else if (Kind == ESimZoneCell::Hole)
		{
			AddBox(EAdvZoneLayer::Pit, End, FVector(C, C, 20.f), -60.f);
			Name = TEXT("sinkhole");
		}
		if (Name)
		{
			AddRing(EAdvZoneLayer::Secret, End, 0.f);
			MakeLevelLabel(End.Z, Name, CellToWorld(End, 110.f), FColor(220, 170, 255), 50.f);
		}
	}
	bCutDirty = true;
}

void AAdvZoneView::SetInstance(const FAdvZoneInstance& Instance, const FTransform& Transform, TSet<UInstancedStaticMeshComponent*>& Touched)
{
	if (Instance.Mesh && Instance.Index != INDEX_NONE)
	{
		Instance.Mesh->UpdateInstanceTransform(Instance.Index, Transform, false, false, true);
		Touched.Add(Instance.Mesh);
	}
}

void AAdvZoneView::ApplyLevels()
{
	for (TPair<int32, FAdvZoneLevel>& Pair : LevelParts)
	{
		const bool bShown = IsLevelShown(Pair.Key);
		for (int32 Kind = 0; Kind < static_cast<int32>(EAdvZoneLayer::Count); ++Kind)
		{
			if (UInstancedStaticMeshComponent* Mesh = Pair.Value.Layers[Kind])
			{
				Mesh->SetVisibility(bShown && !(Kind == static_cast<int32>(EAdvZoneLayer::Roof) && bRoofsOff));
			}
		}
		for (const TWeakObjectPtr<USceneComponent>& Extra : Pair.Value.Extras)
		{
			if (USceneComponent* Component = Extra.Get())
			{
				Component->SetVisibility(bShown);
			}
		}
	}
}

void AAdvZoneView::ToggleRoofs()
{
	bRoofsOff = !bRoofsOff;
	ApplyLevels();
}

void AAdvZoneView::UpdateCutaway(const FSimWorldCampaign& Campaign)
{
	const FIntVector P = Campaign.PartyCell;
	int32 Inside = INDEX_NONE;
	if (Layout.InBounds(P))
	{
		const int32 Index = Layout.ToIndex(P);
		const int32 LotIndex = Layout.LotAt[Index];
		const int32* Building = LotIndex != INDEX_NONE ? BuildingOfLot.Find(LotIndex) : nullptr;
		Inside = Building && (P.Z > 0 || InteriorCells.Contains(Index)) ? *Building : INDEX_NONE;
	}
	if (!bCutDirty && Inside == CutBuilding && P.Z == CutLevel)
	{
		return;
	}
	bCutDirty = false;
	TSet<UInstancedStaticMeshComponent*> Touched;
	if (Buildings.IsValidIndex(CutBuilding))
	{
		for (const FAdvZoneInstance& Part : Buildings[CutBuilding].Parts)
		{
			SetInstance(Part, Part.Shown, Touched);
		}
	}
	CutBuilding = Inside;
	CutLevel = P.Z;
	if (Buildings.IsValidIndex(CutBuilding))
	{
		// Roofs at and over the party's floor, every floor above, and the walls round the party drop to stubs.
		for (const FAdvZoneInstance& Part : Buildings[CutBuilding].Parts)
		{
			const bool bGone = Part.Layer == EAdvZoneLayer::Roof ? Part.Level >= CutLevel : Part.Level > CutLevel;
			if (bGone)
			{
				SetInstance(Part, AdvZone::Gone(Part.Shown), Touched);
			}
			else if (Part.Layer == EAdvZoneLayer::Wall && Part.Level == CutLevel)
			{
				SetInstance(Part, AdvZone::Stub(Part.Shown), Touched);
			}
		}
	}
	for (UInstancedStaticMeshComponent* Mesh : Touched)
	{
		Mesh->MarkRenderStateDirty();
	}
}

// ---------------------------------------------------------------- walls

void AAdvZoneView::AddWallSegment(const FSimWall& Wall, int32 Level, const TMap<int32, int32>* HiddenAt)
{
	const FIntVector WallCell = Layout.CellOf(Wall.A, Level);
	if (!Layout.InBounds(WallCell))
	{
		return;
	}
	// As high as the wall it belongs to, by its wall cell (the A end): a building's, a garden wall, a cellar's, a fence.
	const int32 Index = Layout.ToIndex(WallCell);
	const int32 LotIndex = Layout.LotAt[Index];
	const int32* BuildingPtr = LotIndex != INDEX_NONE ? BuildingOfLot.Find(LotIndex) : nullptr;
	const bool bInterior = InteriorCells.Contains(Index);
	const float WallHeight = StoreyHeight - 30.f;
	float Height = Level > 0 ? 110.f : 260.f;
	if (Wall.bLow)
	{
		Height = 100.f;
	}
	else if (Level < 0)
	{
		Height = UndergroundWallHeight;
	}
	else if (BuildingPtr && bInterior)
	{
		Height = WallHeight;
	}
	const float UnitsPerMetre = CellSize / static_cast<float>(SimGeo::TileSize);
	const float Thickness = Wall.bLow ? 20.f : FMath::Max(20.f, static_cast<float>(Wall.Thickness) * UnitsPerMetre);

	// Ends on a cell's middle are joints: run on by half the thickness there so corners close. Ends on a doorway's edge stop there.
	auto IsJoint = [this, Level](const FSimPos& End)
	{
		// (On the plan it lies on: a turned building's own, or the ground's.)
		const FSimPos Plan = Layout.PlanOf(End, Level);
		return SimGeo::Distance(Plan, SimZoneLayout::PlanCentre(SimZoneLayout::PlanCellAt(Plan, 0))) < 0.01;
	};
	const FVector From = PointToWorld(Wall.A, Level) - GetActorLocation();
	const FVector To = PointToWorld(Wall.B, Level) - GetActorLocation();
	FVector Along = To - From;
	const float Length = static_cast<float>(Along.Size2D());
	if (Length < 1.f)
	{
		return;
	}
	Along /= Length;
	const float StartExtra = IsJoint(Wall.A) ? Thickness * 0.5f : 0.f;
	const float EndExtra = IsJoint(Wall.B) ? Thickness * 0.5f : 0.f;
	const FVector Middle = (From - Along * StartExtra + To + Along * EndExtra) * 0.5f + FVector(0.f, 0.f, Height * 0.5f);
	const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(Along.Y, Along.X));

	// Hidden secret doors: the segments through one disguise it until it is found.
	const int32* Hidden = nullptr;
	if (HiddenAt)
	{
		for (const FSimPos& End : { Wall.A, Wall.B })
		{
			const FIntVector EndCell = Layout.CellOf(End, Level);
			if (!Hidden && IsJoint(End) && Layout.InBounds(EndCell))
			{
				Hidden = HiddenAt->Find(Layout.ToIndex(EndCell));
			}
		}
	}
	TArray<FAdvZoneInstance> Parts;
	Collect = &Parts;
	AddBoxAt(Wall.bLow ? EAdvZoneLayer::Fence : EAdvZoneLayer::Wall, Level, Middle, FVector(Length + StartExtra + EndExtra, Thickness, Height), Yaw);
	Collect = nullptr;
	if (BuildingPtr && (Level > 0 || bInterior))
	{
		Buildings[*BuildingPtr].Parts.Append(Parts);
	}
	if (Hidden)
	{
		Disguises.FindOrAdd(*Hidden).Append(Parts);
	}
}

// ---------------------------------------------------------------- walking

void AAdvZoneView::WalkRoute(const TArray<FSimZoneWaypoint>& InRoute, int32 TalkNpc)
{
	Route = InRoute;
	bLegStarted = false;
	TalkAfterWalk = TalkNpc;
	ShowPathMarks();
}

void AAdvZoneView::BeginLeg(const FSimWorldCampaign& Campaign)
{
	LegFrom = Campaign.PartyPos;
	LegDone = 0.0;
	LegReported = 0.0;
	bLegStarted = true;
}

void AAdvZoneView::ShowPathMarks()
{
	if (!PathLayer)
	{
		return;
	}
	PathLayer->ClearInstances();
	const FSimWorldCampaign* Campaign = GetCampaign();
	if (!Campaign || Route.Num() == 0 || !Campaign->PartyPos.IsSet())
	{
		return;
	}
	// A mark every metre along the legs left, on the level shown.
	TArray<FTransform> Marks;
	const FVector Size(CellSize * 0.18f, CellSize * 0.18f, 6.f);
	FSimPos At = Campaign->PartyPos;
	int32 AtLevel = Campaign->PartyCell.Z;
	for (const FSimZoneWaypoint& Way : Route)
	{
		if (Way.Link == INDEX_NONE && AtLevel == ViewLevel)
		{
			const double Length = SimGeo::Distance(At, Way.Point);
			for (double Along = 1.0; Along < Length + 0.5; Along += 1.0)
			{
				const FSimPos Mark = At + (Way.Point - At) * FMath::Min(1.0, Along / FMath::Max(Length, 1.0e-3));
				Marks.Add(FTransform(FRotator::ZeroRotator, PointToWorld(Mark, AtLevel, 5.f) - GetActorLocation(), Size / 100.f));
			}
		}
		At = Way.Point;
		AtLevel = Way.Level;
	}
	if (Marks.Num() > 0)
	{
		PathLayer->AddInstances(Marks, false);
	}
}

void AAdvZoneView::StopWalking()
{
	Route.Reset();
	bLegStarted = false;
	TalkAfterWalk = INDEX_NONE;
	if (PathLayer)
	{
		PathLayer->ClearInstances();
	}
}

FVector AAdvZoneView::GetPartyLocation() const
{
	return TokenLocation;
}

bool AAdvZoneView::ConsumeFocus(bool& bOutInstant)
{
	if (!bWantsFocus)
	{
		return false;
	}
	bOutInstant = bFocusInstant;
	bWantsFocus = false;
	bFocusInstant = false;
	return true;
}

void AAdvZoneView::SetHover(bool bHasCell, const FIntVector& Cell, const FString& Label, const FSimPos& Point, const FString& Note,
	const FSimPos& Anchor)
{
	if (!HoverLayer)
	{
		return;
	}
	HoverLayer->ClearInstances();
	if (bHasCell && Layout.InBounds(Cell))
	{
		if (!Label.IsEmpty() && Anchor.IsSet())
		{
			// Someone there: where they stand.
			const FVector Size(CellSize * 0.6f, CellSize * 0.6f, 4.f);
			HoverLayer->AddInstance(FTransform(FRotator(0.f, 45.f, 0.f), PointToWorld(Anchor, Cell.Z, 5.f) - GetActorLocation(), Size / 100.f));
		}
		else if (!Label.IsEmpty())
		{
			// Something there (a way on, a stair): its cell.
			const FVector Size(CellSize * 0.9f, CellSize * 0.9f, 4.f);
			HoverLayer->AddInstance(FTransform(FRotator(0.f, CellYaw(Cell), 0.f), CellToWorld(Cell, 5.f) - GetActorLocation(), Size / 100.f));
		}
		else if (Point.IsSet())
		{
			// Just ground: the point itself, where the party would walk to.
			const FVector Size(CellSize * 0.25f, CellSize * 0.25f, 4.f);
			HoverLayer->AddInstance(FTransform(FRotator(0.f, 45.f, 0.f), PointToWorld(Point, Cell.Z, 5.f) - GetActorLocation(), Size / 100.f));
		}
	}
	if (HoverLabel)
	{
		// (Over the person, over the outlined cell, or over the point for a note on open ground.)
		const bool bNote = Label.IsEmpty() && Point.IsSet();
		HoverLabel->SetText(FText::FromString(bHasCell ? (bNote ? Note : Label) : FString()));
		HoverLabel->SetWorldLocation(!Label.IsEmpty() && Anchor.IsSet() ? PointToWorld(Anchor, Cell.Z, 260.f)
			: (bNote ? PointToWorld(Point, Cell.Z, 260.f) : CellToWorld(Cell, 260.f)));
	}
}

void AAdvZoneView::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	FSimWorldCampaign* Campaign = GetCampaign();
	if (ShownZone == INDEX_NONE || !Campaign)
	{
		return;
	}
	const bool bHere = Campaign->Zone == ShownZone && Campaign->Phase == ESimCampaignPhase::InArea;
	if (!bHere)
	{
		StopWalking();
		bCatchUp = false;
	}
	else if (Campaign->Revision != LastRevision)
	{
		Refresh(*Campaign);
	}
	// Up or down a level: show it.
	if (bHere && Campaign->PartyCell.Z != ViewLevel && Layout.InBounds(Campaign->PartyCell))
	{
		ViewLevel = Campaign->PartyCell.Z;
		ApplyLevels();
		ShowPathMarks();
		bWantsFocus = true;
	}

	const float Speed = WalkSpeed * (Campaign->bSearchMode ? 0.5f : 1.f);
	AAdvCombatDirector* Boss = Director.Get();
	if (bCatchUp && bHere)
	{
		// Up or down a link, or through a sinkhole: the token goes to where the party is now.
		const FVector Target = PointToWorld(Campaign->PartyPos, Campaign->PartyCell.Z);
		TokenLocation = FMath::VInterpConstantTo(TokenLocation, Target, DeltaSeconds, Speed * 2.f);
		bCatchUp = FVector::DistSquared(TokenLocation, Target) >= 1.f;
	}
	else if (Route.Num() > 0 && bHere && Boss)
	{
		const FSimZoneWaypoint Way = Route[0];
		FSimWalkStep Step;
		bool bGoOn = true;
		bool bLegDone = false;
		if (Way.Link != INDEX_NONE)
		{
			// A leg along a link: the campaign climbs it at once, and the token follows.
			bGoOn = Boss->WorldTakeLink(Way.Link, Step) && !Step.bStop;
			bCatchUp = true;
			bLegDone = true;
		}
		else
		{
			if (!bLegStarted)
			{
				BeginLeg(*Campaign);
			}
			// Along the leg in metres; every half metre (and the leg's end) is a step in the campaign.
			const double Length = SimGeo::Distance(LegFrom, Way.Point);
			const double MetresPerSecond = Speed / (CellSize / SimGeo::TileSize);
			LegDone = FMath::Min(Length, LegDone + MetresPerSecond * DeltaSeconds);
			const FSimPos There = Length > 1.0e-6 ? LegFrom + (Way.Point - LegFrom) * (LegDone / Length) : Way.Point;
			TokenLocation = PointToWorld(There, Campaign->PartyCell.Z);
			if (LegDone - LegReported >= 0.5 || LegDone >= Length)
			{
				LegReported = LegDone;
				bGoOn = Boss->WorldWalkStep(LegDone >= Length ? Way.Point : There, Step) && !Step.bStop;
				bLegDone = LegDone >= Length;
				if (Step.bFell)
				{
					// Down a sinkhole: on to the leg after it if the route meant to climb down it; fallen through one, stop.
					bCatchUp = true;
					const bool bPlanned = Route.Num() > 1 && Route[1].Link == Step.Link && Campaign->PartyCell.Z == Route[1].Level;
					if (bPlanned)
					{
						Route.RemoveAt(0);
					}
					bGoOn = bGoOn && bPlanned;
					bLegDone = true;
				}
				else if (!bGoOn)
				{
					bCatchUp = true; // stopped short (a fight, a door): the token goes to where the party stands
				}
			}
		}
		if (bLegDone && Route.Num() > 0)
		{
			Route.RemoveAt(0);
			bLegStarted = false;
		}
		// Walking up to someone: stop as soon as they're within reach, and talk.
		const int32 TalkTo = TalkAfterWalk;
		const bool bInReach = TalkTo != INDEX_NONE && Campaign->NpcsHere().Contains(TalkTo);
		const bool bEnded = !bGoOn || bInReach || Route.Num() == 0;
		if (bEnded)
		{
			StopWalking();
		}
		else if (bLegDone)
		{
			ShowPathMarks();
		}
		if (bGoOn && (bInReach || (Route.Num() == 0 && TalkTo != INDEX_NONE)))
		{
			FString Message;
			Boss->WorldTalk(TalkTo, Message);
		}
	}
	if (PartyToken)
	{
		PartyToken->SetWorldLocation(TokenLocation + FVector(0.f, 0.f, 55.f));
	}
	if (bHere)
	{
		UpdateCutaway(*Campaign);
	}

	// Labels face the camera.
	const APlayerController* Player = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (Player && Player->PlayerCameraManager)
	{
		const FRotator Facing(0.f, Player->PlayerCameraManager->GetCameraRotation().Yaw + 180.f, 0.f);
		for (UTextRenderComponent* Label : Labels)
		{
			if (Label)
			{
				Label->SetWorldRotation(Facing);
			}
		}
	}
}
