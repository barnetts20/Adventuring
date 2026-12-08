// Adventuring - greybox walkable zones (zone layouts steps 1 and 2: levels, links and ways through; gridless walls and walking).

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SimZoneLayout.h"
#include "AdvZoneView.generated.h"

class AAdvCombatDirector;
class UInstancedStaticMeshComponent;
class UMaterialInterface;
class UStaticMesh;
class UStaticMeshComponent;
class UTextRenderComponent;
struct FSimWorldCampaign;

/** The greybox's cube layers: one instanced mesh of each per level, made when first used. */
enum class EAdvZoneLayer : uint8
{
	Ground,
	Road,
	Trail,
	Floor,
	Door,
	Wall,
	Fence,
	Water,
	Trunk,
	Leaves,
	Rock,
	Rubble,
	/** Openings: the way down, stairwells, holes. */
	Pit,
	Steps,
	Ladder,
	Grate,
	Roof,
	Wood,
	Stone,
	Fire,
	Cloth,
	Straw,
	/** Found hidden links and ways. */
	Secret,
	/** Organic zones: roads and trails are round patches (Road, Trail: cylinders) joined by these bands. */
	RoadBand,
	TrailBand,
	Count
};

/** One cube that changes later: with the cutaway of the building the party is in, or when the hidden link it hides is found. */
struct FAdvZoneInstance
{
	UInstancedStaticMeshComponent* Mesh = nullptr;
	EAdvZoneLayer Layer = EAdvZoneLayer::Ground;
	int32 Index = INDEX_NONE;
	int32 Level = 0;
	FTransform Shown;
};

/**
 * What of a building comes away when the party is inside it: the roofs over and at the party's floor, every floor above
 * it, and its walls on the party's floor drop to stubs.
 */
struct FAdvZoneBuilding
{
	int32 Lot = INDEX_NONE;
	TArray<FAdvZoneInstance> Parts;
};

/** Everything drawn on one level. The layers are held in the view's Built list too. */
struct FAdvZoneLevel
{
	UInstancedStaticMeshComponent* Layers[static_cast<int32>(EAdvZoneLayer::Count)] = {};
	/** Cubes waiting to be added in one go when the zone is built. */
	TArray<FTransform> Pending[static_cast<int32>(EAdvZoneLayer::Count)];
	/** Labels and tokens on this level, shown and hidden with it. */
	TArray<TWeakObjectPtr<USceneComponent>> Extras;
};

/**
 * Builds the campaign's current zone out of cubes from its layout (SimZoneLayout): ground, roads and trails, buildings
 * with walls, doors, upper floors and roofs, cellars, sewers and caves below, stairs, ladders and grates, props, trees and
 * rock, the NPCs at their spots and the party's token.
 *
 * Gridless (Sam, 2026-12-01): the walls are the thin segments of the level's ground (FSimZoneLayout::Grounds), drawn as
 * thin turned boxes, and the party walks in straight legs at any angle (SimZoneLayout::FindWalk). The token glides along
 * each leg and every half metre is a step in the campaign (FSimWorldCampaign::WalkTo), so walking into a place arrives
 * there; a leg along a link climbs it (TakeLink).
 *
 * Levels: on or above the ground everything at level 0 and up shows; inside a building the floors above the party, the
 * roof, and its walls on the party's floor come away. Below ground only the party's own level shows. Hidden trap doors,
 * secret doors and sinkholes look like what's around them until the party finds them, then get a purple ring.
 *
 * Nothing here decides anything: the layout is the sim's, and art can later replace the cubes from the same data.
 */
UCLASS()
class ADVENTURING_API AAdvZoneView : public AActor
{
	GENERATED_BODY()

public:
	AAdvZoneView();

	/** Builds the greybox of the campaign's current zone, unless it is already up (or bForce). */
	void ShowZone(const FSimWorldCampaign& Campaign, bool bForce = false);
	/** Takes the greybox down. */
	void ClearZone();
	/** The zone and world seed shown (INDEX_NONE: nothing). */
	int32 GetShownZone() const { return ShownZone; }
	int64 GetShownSeed() const { return ShownSeed; }

	/** Middle of a cell on its level's floor, raised by Z. */
	FVector CellToWorld(const FIntVector& Cell, float Z = 0.f) const;
	/** A point of the zone (metres) on a level's floor, raised by Z. */
	FVector PointToWorld(const FSimPos& Point, int32 Level, float Z = 0.f) const;
	/** The cell on a level under a point. False if off the layout. */
	bool WorldToCell(const FVector& World, int32 Level, FIntVector& OutCell) const;
	/** The zone point (metres) under a world point. False if off the layout. */
	bool WorldToPoint(const FVector& World, FSimPos& OutPoint) const;
	/** The level shown as the party's own (where the mouse picks cells), and the height of its floor. */
	int32 GetViewLevel() const { return ViewLevel; }
	float GetViewZ() const { return GetActorLocation().Z + ViewLevel * StoreyHeight; }

	/** Walk this route (from the party's point, SimZoneLayout::FindWalk), then talk to TalkNpc if set (index into the campaign's Npcs). */
	void WalkRoute(const TArray<FSimZoneWaypoint>& InRoute, int32 TalkNpc);
	void StopWalking();
	bool IsWalking() const { return Route.Num() > 0 || bCatchUp; }
	FVector GetPartyLocation() const;
	/** True once after the zone was built or the party changed level: the camera should go to the party (bInstant: a new zone). */
	bool ConsumeFocus(bool& bOutInstant);

	/**
	 * The point under the mouse and its cell, and what to say about it. Label: something there to go to: a person
	 * standing at Anchor (marked where they stand), or a way on or a stair (its cell outlined). Otherwise the point itself
	 * is marked, with Note beside it (whose ground it is: a place, or the town's quarter) if any.
	 */
	void SetHover(bool bHasCell, const FIntVector& Cell, const FString& Label, const FSimPos& Point, const FString& Note = FString(),
		const FSimPos& Anchor = FSimPos::Unset());
	/** V: every roof off (or back on). */
	void ToggleRoofs();

	virtual void Tick(float DeltaSeconds) override;

	/** World size of a cell: one combat tile. */
	UPROPERTY(EditAnywhere, Category = "Zone")
	float CellSize = 200.f;

	/** Height of a level: floor to floor. */
	UPROPERTY(EditAnywhere, Category = "Zone")
	float StoreyHeight = 360.f;

	/** Walls below ground are drawn this low, so the camera sees into tunnels with the ground cut away. */
	UPROPERTY(EditAnywhere, Category = "Zone")
	float UndergroundWallHeight = 140.f;

	/** Walking pace of the token in cm per second (search mode halves it). */
	UPROPERTY(EditAnywhere, Category = "Zone")
	float WalkSpeed = 550.f;

	/** Who to tell about each step. Set by the director that spawns this. */
	TWeakObjectPtr<AAdvCombatDirector> Director;

private:
	UInstancedStaticMeshComponent* MakeLayer(const FString& Name, const FLinearColor& Color, bool bShadows = true, UStaticMesh* Mesh = nullptr);
	/** How a cell is turned on the ground (organic zones), as a yaw in degrees. */
	float CellYaw(const FIntVector& Cell) const;
	/**
	 * A flat box over a run of cells along a row (First to Last, the same level): from the first cell's middle to the
	 * last's on the ground, as wide as the rows lie apart there. Runs are kept short so a bent row stays covered.
	 */
	FAdvZoneInstance AddRunBox(EAdvZoneLayer Layer, const FIntVector& First, const FIntVector& Last, float Height, float BottomZ, float Pad);
	/** A road or trail cell: its round patch and the bands to its road neighbours (right, down, both diagonals down). */
	void AddRoadCell(const FIntVector& Cell, bool bRoad);
	UStaticMeshComponent* MakeToken(const FString& Name, const FLinearColor& Color, const FVector& Scale);
	UTextRenderComponent* MakeLabel(const FString& Text, const FVector& Location, const FColor& Color, float Size);
	/** A label that shows and hides with its level. */
	UTextRenderComponent* MakeLevelLabel(int32 Level, const FString& Text, const FVector& Location, const FColor& Color, float Size);
	/** The layer of a kind on a level, made on first use. */
	UInstancedStaticMeshComponent* GetLayer(int32 Level, EAdvZoneLayer Layer);
	/**
	 * A cube on a cell (its level from Cell.Z): SizeCm, its bottom BottomZ over the level's floor, moved by Offset (cm, world
	 * X and Y). While the zone is being built it waits in Pending; afterwards it goes in at once. Also added to Collect if set.
	 */
	FAdvZoneInstance AddBox(EAdvZoneLayer Layer, const FIntVector& Cell, const FVector& SizeCm, float BottomZ, const FVector2D& Offset = FVector2D::ZeroVector);
	/** A box anywhere: its centre in the actor's space, turned by Yaw. Pending, Collect and the level as AddBox. */
	FAdvZoneInstance AddBoxAt(EAdvZoneLayer Layer, int32 Level, const FVector& LocalCenter, const FVector& SizeCm, float Yaw);
	/**
	 * One wall segment of a level's ground as a thin turned box, as high as the wall it belongs to (by the wall cell at its
	 * A end: a building's, a garden wall, a cellar's). Goes with its building's cutaway; HiddenAt (cell index to hidden
	 * link) makes the segments through an unfound secret door its disguise.
	 */
	void AddWallSegment(const FSimWall& Wall, int32 Level, const TMap<int32, int32>* HiddenAt);
	/** Thin boxes round the edge of a cell: a found secret. */
	void AddRing(EAdvZoneLayer Layer, const FIntVector& Cell, float BottomZ);
	/** The ground a disguised or open cell sits on: its first plain neighbour's (ground, road, trail or floor). */
	EAdvZoneLayer PlainAround(const FIntVector& Cell) const;
	/** Adds every waiting cube. */
	void FlushPending();
	/** NPC colours, found hidden ways and links, and the party token from the campaign (when its revision moves). */
	void Refresh(const FSimWorldCampaign& Campaign);
	/** A hidden link just found: its disguise goes, its ring and label come. */
	void RevealLink(const FSimWorldCampaign& Campaign, int32 LinkIndex);
	/** Shows the party's levels and hides the rest. */
	void ApplyLevels();
	/** Cutaway of the building the party stands in. */
	void UpdateCutaway(const FSimWorldCampaign& Campaign);
	void SetInstance(const FAdvZoneInstance& Instance, const FTransform& Transform, TSet<UInstancedStaticMeshComponent*>& Touched);
	/** Path marks on the party's level, along what is left of the route. */
	void ShowPathMarks();
	/** Starts the next leg of the route from where the campaign has the party. */
	void BeginLeg(const FSimWorldCampaign& Campaign);
	bool IsLevelShown(int32 Level) const;
	FSimWorldCampaign* GetCampaign() const;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> Root;

	UPROPERTY()
	TObjectPtr<UStaticMesh> CubeMesh;

	UPROPERTY()
	TObjectPtr<UStaticMesh> CylinderMesh;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseMaterial;

	/** Everything built for the current zone, destroyed on ClearZone. */
	UPROPERTY()
	TArray<TObjectPtr<UActorComponent>> Built;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> PartyToken;

	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> HoverLayer;

	UPROPERTY()
	TObjectPtr<UInstancedStaticMeshComponent> PathLayer;

	UPROPERTY()
	TObjectPtr<UTextRenderComponent> HoverLabel;

	/** Every label, turned to face the camera each frame. */
	UPROPERTY()
	TArray<TObjectPtr<UTextRenderComponent>> Labels;

	/** Each level's layers and labels. */
	TMap<int32, FAdvZoneLevel> LevelParts;
	/** Held in Built too, so they stay alive. */
	TArray<FAdvZoneBuilding> Buildings;
	/** Lot index to its entry in Buildings. */
	TMap<int32, int32> BuildingOfLot;
	/** Cell indices under a roof, on every level. */
	TSet<int32> InteriorCells;
	/** Hidden links not yet found, to the cubes that disguise them. */
	TMap<int32, TArray<FAdvZoneInstance>> Disguises;
	/** NPC index to its token. */
	TMap<int32, TObjectPtr<UStaticMeshComponent>> NpcTokens;
	/** Hidden ways shown so far (entry index), so a newly found one gets its marker. */
	TArray<int32> ShownHiddenWays;
	/** Where AddBox also puts what it adds, while a cell is being built. */
	TArray<FAdvZoneInstance>* Collect = nullptr;
	bool bBuilding = false;

	FSimZoneLayout Layout;
	int32 ShownZone = INDEX_NONE;
	int64 ShownSeed = 0;
	int32 LastRevision = -1;
	int32 ViewLevel = 0;
	/** The building cut away (Buildings index) and the floor it was cut at. */
	int32 CutBuilding = INDEX_NONE;
	int32 CutLevel = 0;
	bool bCutDirty = true;
	bool bRoofsOff = false;
	bool bWantsFocus = false;
	bool bFocusInstant = false;

	/** The legs left to walk (the first is under way). */
	TArray<FSimZoneWaypoint> Route;
	/** The leg under way: where it started, how far along it the token is, how far the campaign has been told. */
	FSimPos LegFrom = FSimPos::Unset();
	double LegDone = 0.0;
	double LegReported = 0.0;
	bool bLegStarted = false;
	int32 TalkAfterWalk = INDEX_NONE;
	FVector TokenLocation = FVector::ZeroVector;
	/** Up or down a link, or through a sinkhole: the token goes to where the party is before anything else. */
	bool bCatchUp = false;
};
