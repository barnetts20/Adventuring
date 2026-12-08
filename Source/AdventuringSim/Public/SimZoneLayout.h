// Adventuring - headless rules core.
//
// Walkable zones. A zone's area (SimArea: its places, NPCs, events and hidden ways) is laid out on a grid of cells,
// one combat tile (200 cm) each: roads or trails from the map edge, a lot for each place built from a blueprint in
// SimData/buildings.json, NPCs at the spots their blueprint tags for them (the innkeeper behind the bar), the hidden
// ways at their places and the way down at a site. The greybox builds cubes from it; art can come later from the same data.
//
// Gridless (Sam, 2026-12-01): a cell is 1.5 m, and each level also has a Ground: the same FSimGrid the fights use, with
// thin wall segments where the wall cells run, solids for trees, rocks and blocking props, and patches of hard going for
// rubble. The party and NPCs stand anywhere in metres and walk straight
// lines through it (FindWalk); the cells stay as the plan the generator draws and the lookups the campaign reads (which
// place, which way out, which link is underfoot).
//
// Organic (Sam, 2026-12-01: "full organic rewrite"): the plan is drawn square, then laid onto the ground through a warp
// (FSimZoneWarp): a smooth bend of the whole map, so roads curve and avenues meet at odd angles, and each lot with room
// round it is turned as one stiff piece to its own angle, its yard soaking up the difference. Every level goes through
// the same warp, so stairs and ladders still stack. The logic (paths, places, links, checks) stays on the plan; the
// ground, the party and the view live in the warped metres (FSimZoneLayout::PointOf and CellOf go between them).
//
// Street graph (Sam, 2026-12-01: "a robust town and city generator"): settlements are laid out on the ground itself.
// Main roads curve in from the ways out to a square, side streets and lanes branch off them at any angle and meet where
// they run into each other, an organic ring wall goes round a walled town with a gate where the main road crosses it,
// and every building stands at its own angle, front door to its street. A turned building is drawn square on its own
// patch of the plan beside the ground (the atlas: plan X from OutdoorWidth on) and laid onto the ground as one stiff
// piece (FSimZonePiece); the ground cells under it are Covered, and Threshold links join its doors and open edges to
// the street. So the plan logic (paths, links, levels, spots, checks) is unchanged: a turned building is just cells.
//
// A layout is a stack of levels over the same footprint: 0 is the surface, +1 and up are upper floors, -1 and down are
// cellars, sewers, caves and crypts. Cells are FIntVector(X, Y, Level). Links join cells: stairs, ladders, trap doors,
// secret doors and sinkholes; the hidden ones work once the party has found them.

#pragma once

#include "CoreMinimal.h"
#include "SimGrid.h"
#include "SimWorld.h"

struct FSimArea;
struct FSimAreaRules;
struct FSimRng;

/** What a cell is made of. Props sit on top of floor or ground cells. */
enum class ESimZoneCell : uint8
{
	Ground,
	/** Paving: settlement roads and squares. */
	Road,
	/** Dirt trails in the wilds. */
	Path,
	/** Inside a building, under its roof. */
	Floor,
	Wall,
	Door,
	Fence,
	Water,
	Tree,
	Rock,
	/** Difficult ground. */
	Rubble,
	/** The way down into a site's dungeon. */
	Stairs,
	/** Nothing: open air above the ground, solid earth below it. */
	Void,
	/** Stairs to the level above, and their top end on it. */
	StairsUp,
	StairsDown,
	Ladder,
	/** A trap door or a street grate (a link down; a hidden one looks like floor until found). */
	Hatch,
	/** Looks like wall until found. */
	SecretDoor,
	/** A sinkhole or a pit: a one-way drop to the level below. A hidden one looks like ground. */
	Hole,
	/** Open ground under a turned building (the building's own cells are its floor there): drawn as ground, never walked. */
	Covered,
	Count
};

/** How two cells are linked. */
enum class ESimZoneLinkKind : uint8
{
	Stairs,
	Ladder,
	/** Hidden until found; both ways. */
	Trapdoor,
	/** A wall cell that opens once found (A and B are the same cell). */
	SecretDoor,
	/** One way down; a hidden one drops whoever steps on it. */
	Sinkhole,
	/** A step across the seam between a turned building and the ground beside it, on one level: its door to the street. */
	Threshold,
	Count
};

namespace SimZoneEnums
{
	ADVENTURINGSIM_API const TCHAR* ToString(ESimZoneCell Cell);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimZoneLinkKind Kind);
}

/** A prop kind (buildings.json "props"): a bar counter, a bed, a well. */
struct ADVENTURINGSIM_API FSimZonePropDef
{
	FName Id;
	/** Its letter in the blueprints. */
	TCHAR Symbol = TEXT('?');
	bool bBlocks = true;
	/** Half cover in a fight (a low wall on the combat grid). */
	bool bCover = false;
};

/** How a blueprint is put down. */
enum class ESimLotAnchor : uint8
{
	/** Front door or entrance on a road (settlements). */
	Road,
	/** Front entrance joined to the trails (the wilds). */
	Open,
	/** On the map edge where the main road comes in (the zone's exit place). */
	Entry,
	/** In the middle where the roads meet (the square). */
	Center
};

/** One parsed blueprint cell. */
struct ADVENTURINGSIM_API FSimBlueprintCell
{
	/** False for ' ': not part of the lot. */
	bool bInLot = false;
	ESimZoneCell Cell = ESimZoneCell::Ground;
	/** Index into FSimBuildingRules::Props, or INDEX_NONE. */
	int32 Prop = INDEX_NONE;
	/** Spot digit 1-9, or 0. */
	int32 Spot = 0;
	bool bFront = false;
	bool bSecret = false;
	/** Inside the walls: floor under a roof. */
	bool bInterior = false;
	/** A link starts here: stairs up '^' (to stairs down 'V' above), a ladder 'H', a trap door '%', a sinkhole 'U' or a secret door '$'. */
	bool bLink = false;
	ESimZoneLinkKind Link = ESimZoneLinkKind::Stairs;
	/** Stairs and ladders: up (else down). */
	bool bUp = false;
};

/** One floor of a blueprint: the ground rows (0), an upper floor (+1) or a cellar (-1). */
struct ADVENTURINGSIM_API FSimBlueprintFloor
{
	int32 Level = 0;
	TArray<FSimBlueprintCell> Cells;
};

struct ADVENTURINGSIM_API FSimBlueprint
{
	int32 Width = 0;
	int32 Height = 0;
	TArray<FSimBlueprintCell> Cells;
	/** The front door or entrance (bottom row), in blueprint cells. INDEX_NONE for Entry and Center blueprints. */
	FIntPoint Front = FIntPoint(INDEX_NONE, INDEX_NONE);
	/** Upper floors and cellars, same size as the ground rows; ' ' is not part of that floor. */
	TArray<FSimBlueprintFloor> Floors;

	const FSimBlueprintCell& At(int32 X, int32 Y) const { return Cells[Y * Width + X]; }
	/** The lowest and highest level the blueprint has (0 if it has only the ground). */
	int32 LowestLevel() const;
	int32 HighestLevel() const;
};

/** buildings.json "templates": one place's blueprints. */
struct ADVENTURINGSIM_API FSimBuildingTemplate
{
	FName Id;
	/** areas.json location ids it is used for; empty = filler. */
	TArray<FName> For;
	ESimLotAnchor Anchor = ESimLotAnchor::Road;
	/** Outside cells are paving, not ground. */
	bool bPaved = false;
	TArray<FSimBlueprint> Variants;
	/** Spot digit (1-9) to the NPC roles or archetypes that stand there ("any" takes anyone). */
	TMap<int32, TArray<FName>> Spots;
};

/** buildings.json "kinds": how one zone kind is laid out. */
/**
 * buildings.json "quarters" list entry: one kind of quarter a settlement can be split into (the market, the rich, the
 * poor, the craftsmen's). Its own streets (any of the kind's "streets" settings, the rest inherited), its own houses and
 * rows, a square of its own if Square, and the places that belong in it.
 */
struct ADVENTURINGSIM_API FSimQuarterDef
{
	FName Quarter;
	/** How often it is drawn, against the others. */
	int32 Weight = 1;
	/** Its names, one each time it appears ("Highgate", "the Smithies"). */
	TArray<FString> Names;
	/** A city district whose name holds one of these words is mostly this quarter ("Market Ward", "the Tanneries"). */
	TArray<FString> Districts;
	/** Area places (location ids) that stand in this quarter when there is one. */
	TArray<FName> Places;
	/** Its filler houses and its row buildings (a name may repeat to weight it; empty rows: none here). */
	TArray<FName> Fill;
	TArray<FName> Rows;
	int32 RowPercent = 85;
	/** A square of its own: its radius in cells (0: none). */
	int32 Square = 0;
	/** Its streets, as the kind's. */
	int32 Block = 20;
	int32 Lanes = 2;
	int32 Branch = 100;
	double Bend = 12.0;
	FIntPoint Gap = FIntPoint(1, 3);
	double SetbackMin = 0.0;
	double SetbackMax = 1.5;
};

struct ADVENTURINGSIM_API FSimLayoutKindDef
{
	FName Kind;
	/** Settlement (roads, lots along them) or wilds (clearings joined by trails). */
	bool bSettlement = true;
	int32 Width = 40;
	int32 Height = 34;
	/** Settlements: main road width (1 to 3; side streets one less, lanes 1), a ring wall ('#' or '=' for a fence; none if empty). */
	int32 RoadWidth = 1;
	ESimZoneCell Ring = ESimZoneCell::Ground;
	bool bRing = false;
	/** Settlements: filler blueprints (houses, sheds) placed after the places. */
	TArray<FName> Fill;
	int32 FillMin = 0;
	int32 FillMax = 0;
	/** Percent of open ground given trees (settlements) or filled with Filler (wilds). */
	int32 Trees = 0;
	ESimZoneCell Filler = ESimZoneCell::Tree;
	int32 Density = 50;
	/** Percent of open ground turned to rubble. */
	int32 Rubble = 0;
	/** What lies under the surface: "sewers" (tunnels under the main roads, grates down), "caves" (chambers, a way down and a sinkhole), "catacombs" (rooms and passages, a secret door from a cellar), or none. */
	FName Under;
	/**
	 * buildings.json "sizes": per size class, the map size and filler count. A size class the kind doesn't list scales
	 * the plain ones (small 0.75, large 2, huge 4, vast 8 times across, at most 512; fillers by the area).
	 */
	FIntPoint SizeFor[static_cast<int32>(ESimZoneSize::Count)];
	FIntPoint FillFor[static_cast<int32>(ESimZoneSize::Count)];
	bool bSized[static_cast<int32>(ESimZoneSize::Count)] = {};
	/**
	 * buildings.json "streets": the settlement's street graph. Block: cells along a street between the side streets off
	 * it (each side, staggered). Lanes: how many generations of streets branch off the main roads (side streets, then
	 * lanes off those, and so on). Branch: percent of the places a street could branch that it does. Bend: how much a
	 * street wanders (degrees over ten metres). Plaza: the square's radius in cells. Gap: cells between neighbouring
	 * buildings along a street, least and most (0 is wall to wall). Setback: metres between a building's front and its
	 * street, least and most.
	 */
	int32 Block = 20;
	int32 Lanes = 2;
	int32 Branch = 100;
	double Bend = 12.0;
	int32 Plaza = 5;
	FIntPoint Gap = FIntPoint(1, 3);
	double SetbackMin = 0.0;
	double SetbackMax = 1.5;
	/**
	 * Dense settlements: blueprints packed wall to wall along every street and alley once the places and fillers are
	 * down (row houses, shops, tenements). A name may repeat to weight it. Empty: none.
	 */
	TArray<FName> Rows;
	/** Percent of free frontage given a row building. */
	int32 RowPercent = 85;
	/**
	 * buildings.json "warp" (the wilds; settlements take their shape from the street graph): how far the map bends
	 * (metres, the biggest wave), the bends' length (metres), and the most a lot with room round it is turned on top of
	 * that (degrees). Zero amplitude and turn: the plan as drawn.
	 */
	double WarpAmplitude = 0.0;
	double WarpWavelength = 80.0;
	double LotTurn = 0.0;
	/**
	 * buildings.json "quarters" (settlements): how wide a quarter is (metres, roughly; a bigger map has more of them) and
	 * the kinds of quarter to draw from. Empty: one character for the whole settlement.
	 */
	double QuarterSize = 60.0;
	TArray<FSimQuarterDef> Quarters;

	/** This kind's settings for a size class. */
	FSimLayoutKindDef ForSize(ESimZoneSize Size) const;
};

/** SimData/buildings.json. */
struct ADVENTURINGSIM_API FSimBuildingRules
{
	TArray<FSimZonePropDef> Props;
	TArray<FSimBuildingTemplate> Templates;
	TArray<FSimLayoutKindDef> Kinds;
	/** Game hours per cell (1.5 m) walked, scaled by the ground underfoot (search mode doubles it). */
	double HoursPerCell = 0.02;
	/** Perception DCs of hidden links, and how near (metres, same level) the party must come for the roll. */
	int32 TrapdoorDC = 13;
	int32 SecretDoorDC = 15;
	int32 SinkholeDC = 12;
	double NoticeReach = 5.0;

	bool IsLoaded() const { return Templates.Num() > 0; }
	const FSimBuildingTemplate* FindTemplate(FName Id) const;
	/** The blueprint used for an areas.json location id. */
	const FSimBuildingTemplate* TemplateFor(FName LocationId) const;
	const FSimLayoutKindDef* FindKind(FName Kind) const;
	int32 FindProp(FName Id) const;

	static bool LoadFromString(const FString& JsonText, FSimBuildingRules& Out, TArray<FString>& OutErrors);
	static bool LoadFromDirectory(const FString& Directory, FSimBuildingRules& Out, TArray<FString>& OutErrors);
	/** Every location in areas.json has a blueprint, every area kind a layout, every filler exists. */
	bool Validate(const FSimAreaRules& Areas, TArray<FString>& OutErrors) const;
};

/** A placed lot: one place of the area (or a filler house), with its footprint. */
struct ADVENTURINGSIM_API FSimZoneLot
{
	/** The area location it holds, or INDEX_NONE for a filler. */
	int32 Location = INDEX_NONE;
	FName Template;
	int32 Variant = 0;
	/** Quarter turns clockwise; 0 = front faces south (+Y). */
	int32 Rotation = 0;
	/** Bounding box on the plan (in the atlas for a turned building). */
	FIntPoint Min = FIntPoint::ZeroValue;
	FIntPoint Size = FIntPoint::ZeroValue;
	/** A turned building: its piece in the warp (FSimZoneWarp::Pieces), or INDEX_NONE for a lot drawn on the ground's own cells. */
	int32 Piece = INDEX_NONE;
	/** The front door or entrance, and the cell in front of it (both on the surface; for a turned building, the ground cell its threshold steps to). */
	FIntVector Front = FIntVector::NoneValue;
	FIntVector FrontOutside = FIntVector::NoneValue;
	/** Every cell of the lot, on every level it has. */
	TArray<FIntVector> Cells;
	/** Roofed cells (floor, and the walls and doors around them) on every level: what roofs and ceilings cover. Empty for open lots. */
	TArray<FIntVector> Interior;
	/** The way down, for a site. */
	FIntVector Stairs = FIntVector::NoneValue;
	/** The levels it has, lowest first (just 0 for most). */
	int32 LowestLevel = 0;
	int32 HighestLevel = 0;

	bool IsBuilding() const { return Interior.Num() > 0; }
};

struct ADVENTURINGSIM_API FSimZoneProp
{
	FName Id;
	FIntVector Cell = FIntVector::ZeroValue;
	int32 Lot = INDEX_NONE;
	bool bBlocks = true;
	bool bCover = false;
	/** Quarter turns, as its lot. */
	int32 Rotation = 0;
};

/** Where an NPC can stand. */
struct ADVENTURINGSIM_API FSimZoneSpot
{
	FIntVector Cell = FIntVector::ZeroValue;
	int32 Lot = INDEX_NONE;
	TArray<FName> Tags;
	/** The placement standing here, or INDEX_NONE. */
	int32 Taken = INDEX_NONE;
};

/** A link between two cells: stairs, a ladder, a trap door, a secret door, a sinkhole. */
struct ADVENTURINGSIM_API FSimZoneLink
{
	ESimZoneLinkKind Kind = ESimZoneLinkKind::Stairs;
	/** Its two ends: stairs and ladders go from A below to B above, trap doors and sinkholes from A above to B below (sinkholes only that way). A secret door has A == B. */
	FIntVector A = FIntVector::ZeroValue;
	FIntVector B = FIntVector::ZeroValue;
	/** Sinkholes: only A to B. */
	bool bOneWay = false;
	/** Must be found before the party can use it (a hidden sinkhole still drops whoever steps on it). */
	bool bHidden = false;
	/** Perception DC to find it. */
	int32 DC = 0;
	/** The lot it's in, or INDEX_NONE (sewer grates, cave ways). */
	int32 Lot = INDEX_NONE;
	/** Found by the party: set by the campaign (always true for links that aren't hidden). */
	bool bFound = true;

	bool IsUsable() const { return !bHidden || bFound; }
	/** The end other than P, or NoneValue if P is neither end (or the link only goes the other way). */
	FIntVector OtherEnd(const FIntVector& P) const;
	/** Walking cost of taking it, in cells. */
	int32 Cost() const;
};

/**
 * A way out: a road off the map edge, a hidden way inside one of the places, or the way back from a secret zone to the
 * zone that hides it. Hidden ways and ways back are transitions: the party goes straight through into the other zone's
 * layout without the world map.
 */
struct ADVENTURINGSIM_API FSimZoneEntry
{
	int32 Route = INDEX_NONE;
	/** The zone it leads to. */
	int32 To = INDEX_NONE;
	/** Where the party comes in or goes out. Edge entries cover the road's width (Cells); hidden ones are one cell. */
	FIntVector Cell = FIntVector::ZeroValue;
	TArray<FIntVector> Cells;
	bool bHidden = false;
	/** The entry the zone's exit place (the gate) is built at. */
	bool bMain = false;
	/** Walked through into the other zone's layout, not out onto the world map. */
	bool bTransition = false;
	/** How a hidden way or a way back looks: a trap door, a secret door, a sinkhole, a tunnel (Stairs). */
	ESimZoneLinkKind Look = ESimZoneLinkKind::Stairs;
	/** Hidden ways: the area location they are in. */
	int32 Location = INDEX_NONE;
};

/** Who should stand where: the caller's key (an NPC index), the area location and their tags (role, archetype). */
struct ADVENTURINGSIM_API FSimZoneNpcRequest
{
	int32 Key = INDEX_NONE;
	int32 Location = INDEX_NONE;
	TArray<FName> Tags;
};

struct ADVENTURINGSIM_API FSimZoneNpcPlacement
{
	int32 Key = INDEX_NONE;
	int32 Location = INDEX_NONE;
	FIntVector Cell = FIntVector::ZeroValue;
	/** The spot taken, or INDEX_NONE if they stand on a free cell of the lot. */
	int32 Spot = INDEX_NONE;
};

/** A point of a walk through a zone: where, on which level. A change of level is two waypoints, the link's two ends. */
struct ADVENTURINGSIM_API FSimZoneWaypoint
{
	FSimPos Point;
	int32 Level = 0;
	/** Reached by taking this link (its far end), or INDEX_NONE for a straight walk. */
	int32 Link = INDEX_NONE;
};

/** One wave of a zone's bend: a sideways push that rises and falls along Direction. */
struct ADVENTURINGSIM_API FSimZoneWave
{
	FSimPos Direction;
	/** Radians per metre along Direction, and where the wave starts. */
	double Frequency = 0.0;
	double Phase = 0.0;
	/** The push at the crest (metres, any direction). */
	FSimPos Amplitude;
};

/** A lot laid down as one stiff piece: turned and moved as a whole, its edges blending into the bend of the map around it. */
struct ADVENTURINGSIM_API FSimZoneFrame
{
	int32 Lot = INDEX_NONE;
	/** Its footprint on the plan (metres), the middle of it, and how far round it the blend runs. */
	FSimPos Min;
	FSimPos Max;
	FSimPos PlanCentre;
	double Margin = 0.0;
	/** Where the middle lands, and the lot's turn there (radians: the bend's own turn plus its extra). */
	FSimPos WorldCentre;
	double Angle = 0.0;
	double Extra = 0.0;
};

/**
 * A turned building of a settlement: a rectangle of the plan's atlas (cells Min to Min + Size - 1, every level) laid
 * onto the ground as one stiff piece, its middle at WorldCentre, turned by Angle. The cell ring round the rectangle goes
 * with it (a cellar's way out lies there).
 */
struct ADVENTURINGSIM_API FSimZonePiece
{
	int32 Lot = INDEX_NONE;
	FIntPoint Min = FIntPoint::ZeroValue;
	FIntPoint Size = FIntPoint::ZeroValue;
	FSimPos WorldCentre;
	/** Radians, the plan's +X from +X towards +Y. */
	double Angle = 0.0;

	/** The middle of the rectangle on the plan (metres). */
	FSimPos PlanCentre() const;
	FSimPos ToWorld(const FSimPos& Plan) const;
	FSimPos ToPlan(const FSimPos& World) const;
};

/**
 * How a zone's square plan lies on the ground (organic zones). The plan point P lands at ToWorld(P): the map bent by a
 * few long waves (fading out at the map edge, so the ways in stay put), and inside each frame the lot's own stiff turn.
 * ToPlan goes back. With no waves and no frames it is the plan as drawn. A settlement's turned buildings are pieces: their
 * part of the plan (the atlas) lands where the street graph put them; going back from the ground to a piece needs the
 * level as well (FSimZoneLayout::PlanOf), since a piece covers ground only where it has cells.
 */
struct ADVENTURINGSIM_API FSimZoneWarp
{
	double WidthMetres = 0.0;
	double HeightMetres = 0.0;
	/** The waves fade to nothing over this many metres in from the map edge. */
	double Taper = 20.0;
	TArray<FSimZoneWave> Waves;
	TArray<FSimZoneFrame> Frames;
	/** Per surface cell of the ground: the frame whose blend reaches into it, or INDEX_NONE. */
	int32 CellsX = 0;
	int32 CellsY = 0;
	TArray<int32> FrameAt;
	/** Turned buildings, and per surface cell of the whole plan (PlanCellsX across) the piece that cell is part of. */
	TArray<FSimZonePiece> Pieces;
	int32 PlanCellsX = 0;
	int32 PlanCellsY = 0;
	TArray<int32> PieceAt;
	/** The pieces by where they lie on the ground: buckets of BucketSize metres, BucketsX across. */
	int32 BucketsX = 0;
	int32 BucketsY = 0;
	TArray<TArray<int32>> Buckets;
	static constexpr double BucketSize = 12.0;

	bool IsIdentity() const { return Waves.Num() == 0 && Frames.Num() == 0 && Pieces.Num() == 0; }
	/** Plan metres to ground metres. */
	FSimPos ToWorld(const FSimPos& Plan) const;
	/** Ground metres to plan metres on the ground's own part of the plan (the inverse, to a millimetre); pieces aside. */
	FSimPos ToPlan(const FSimPos& World) const;
	/** The piece a plan point is part of (its rectangle and the cell ring round it), or INDEX_NONE. */
	int32 PieceOf(const FSimPos& Plan) const;
	/** Adds a piece and indexes it (plan and ground). */
	int32 AddPiece(const FSimZonePiece& Piece);
	/** Rebuilds the indexes for a plan of this many cells (after the plan grows or shrinks). */
	void IndexPieces(int32 InPlanCellsX, int32 InPlanCellsY);
	/** The pieces whose ground bucket holds a ground point. */
	const TArray<int32>* PiecesNear(const FSimPos& World) const;
	/** How the plan's +X is turned on the ground at a plan point (radians, from +X towards +Y). */
	double AngleAt(const FSimPos& Plan) const;
	/** How much the plan is stretched at a point: the area of a plan square metre on the ground (1 unbent). */
	double StretchAt(const FSimPos& Plan) const;
	/** The bend alone, without the frames. */
	FSimPos Bend(const FSimPos& Plan) const;
};

/** A quarter of a settlement as laid out: its kind (FSimQuarterDef), its name, its middle and its square (radius 0: none). */
struct ADVENTURINGSIM_API FSimZoneQuarter
{
	FName Kind;
	FString Name;
	/** Ground metres. */
	FSimPos Centre;
	double SquareRadius = 0.0;
};

struct ADVENTURINGSIM_API FSimZoneLayout
{
	int32 Zone = INDEX_NONE;
	FName Kind;
	ESimZoneSize Size = ESimZoneSize::Medium;
	uint64 Seed = 0;
	int32 Width = 0;
	int32 Height = 0;
	/**
	 * Cells across the ground itself: plan X from here on is the atlas of turned buildings (settlements), each piece of it
	 * laid onto the ground by the warp. 0: all of it is ground (the wilds).
	 */
	int32 OutdoorWidth = 0;
	/**
	 * The levels held, in storage order: the surface (0) is always first, the others follow in the order they were
	 * added. Each level is a Width x Height slab of Cells, LotAt and PropAt.
	 */
	TArray<int32> Levels;
	TArray<ESimZoneCell> Cells;
	/** Lot index per cell, or INDEX_NONE. */
	TArray<int32> LotAt;
	/** Prop index per cell, or INDEX_NONE. */
	TArray<int32> PropAt;
	TArray<FSimZoneLot> Lots;
	TArray<FSimZoneProp> Props;
	TArray<FSimZoneSpot> Spots;
	TArray<FSimZoneEntry> Entries;
	TArray<FSimZoneNpcPlacement> Npcs;
	TArray<FSimZoneLink> Links;
	/** Cell index to the link at it (each end of each link). */
	TMap<int32, int32> LinkAt;
	/** Each level's gridless ground (SimZoneLayout::BuildGrounds): walls as thin segments, trees and props as solids. */
	TMap<int32, FSimGrid> Grounds;
	/** How the plan lies on the ground (organic zones); the same for every level. */
	FSimZoneWarp Warp;
	/** Settlements: its quarters, and which one each ground cell (Y * GroundWidth + X) lies in (INDEX_NONE: none). */
	TArray<FSimZoneQuarter> Quarters;
	TArray<int32> QuarterAt;
	/** The quarter a ground point lies in, or INDEX_NONE. */
	int32 QuarterOf(const FSimPos& Point) const;
	/** The ground of a level, or null. */
	const FSimGrid* GroundOf(int32 Level) const { return Grounds.Find(Level); }
	/** Cells across the ground (the plan's own part, without the atlas). */
	int32 GroundWidth() const { return OutdoorWidth > 0 ? OutdoorWidth : Width; }
	/** Is the cell part of the atlas of turned buildings (not the ground's own)? */
	bool IsAtlas(const FIntVector& Cell) const { return OutdoorWidth > 0 && Cell.X >= OutdoorWidth; }
	/** The plan point under a ground point on a level: a turned building's where it has a cell on that level, else the ground's. */
	FSimPos PlanOf(const FSimPos& Point, int32 Level) const;
	/** Where a cell's middle lies on the ground (metres, warped). */
	FSimPos PointOf(const FIntVector& Cell) const;
	/** The cell of the plan under a ground point on a level (may be out of bounds). */
	FIntVector CellOf(const FSimPos& Point, int32 Level) const;
	/** How a cell is turned on the ground (radians, the plan's +X from +X towards +Y). */
	double AngleOf(const FIntVector& Cell) const;

	/** Lowest and highest level held. */
	int32 LowestLevel() const;
	int32 HighestLevel() const;
	bool HasLevel(int32 Level) const { return Levels.Contains(Level); }
	/** Adds an empty (void) level if it isn't there yet. */
	void AddLevel(int32 Level);

	/** The surface: 2D cells are level 0. */
	bool InBounds(const FIntPoint& P) const { return P.X >= 0 && P.Y >= 0 && P.X < Width && P.Y < Height; }
	int32 ToIndex(const FIntPoint& P) const { return P.Y * Width + P.X; }
	ESimZoneCell At(const FIntPoint& P) const { return Cells[ToIndex(P)]; }

	bool InBounds(const FIntVector& P) const;
	/** Cell index of P (InBounds first). */
	int32 ToIndex(const FIntVector& P) const;
	FIntVector ToCell(int32 Index) const;
	ESimZoneCell At(const FIntVector& P) const { return Cells[ToIndex(P)]; }
	/** Can be stood on and walked through: open ground, floor, a door or a link end, with no blocking prop. A secret door only once found. */
	bool IsWalkable(const FIntVector& P) const;
	/** Walking cost of a cell (rubble costs double). */
	int32 StepCost(const FIntVector& P) const;
	/** The area location whose lot holds the cell, or INDEX_NONE. */
	int32 LocationAt(const FIntVector& P) const;
	/** The lot of an area location, or INDEX_NONE. */
	int32 LotOf(int32 Location) const;
	/** The entry whose cells include P, or INDEX_NONE. */
	int32 EntryAt(const FIntVector& P) const;
	/** The link with an end at P, or INDEX_NONE. */
	int32 LinkAtCell(const FIntVector& P) const;
	/** The hidden links within Reach cells of P on its level, found or not. */
	TArray<int32> HiddenLinksNear(const FIntVector& P, int32 Reach) const;
	/** The same, gridless: hidden links whose upper end's middle is within Reach metres of Point on Level. */
	TArray<int32> HiddenLinksNear(const FSimPos& Point, int32 Level, double Reach) const;
	/** Cells per level that aren't void, for logs. */
	int32 SolidCells(int32 Level) const;
	/** The entry for a route, or INDEX_NONE. */
	int32 EntryFor(int32 Route) const;
	const FSimZoneNpcPlacement* FindNpc(int32 Key) const;
};

namespace SimZoneLayout
{
	/** Thickness of a wall segment, and of a fence (metres). */
	inline constexpr double WallThickness = 0.3;
	/** Thickness of the edge round water, solid earth and open air: there to stop walkers, not drawn. */
	inline constexpr double EdgeThickness = 0.1;
	/** Roads and trails are drawn as round patches (this radius, metres) on each cell joined by bands as wide to their road neighbours, so their edges run smooth. */
	inline constexpr double RoadRound = 0.9;
	/** The size the party walks as: a medium body. */
	inline constexpr double WalkerRadius = 0.4;
	/** How near (metres, centre to the end's cell centre) the party must stand to take a link. */
	inline constexpr double LinkReach = 0.8;

	/** The middle of a cell on the square plan, in plan metres (before the warp: FSimZoneLayout::PointOf is on the ground). */
	ADVENTURINGSIM_API FSimPos PlanCentre(const FIntVector& Cell);
	/** The cell under a plan point on a level (it may be off the layout: check InBounds). */
	ADVENTURINGSIM_API FIntVector PlanCellAt(const FSimPos& Plan, int32 Level);

	/**
	 * Lays a finished plan onto the ground (organic zones): the bend of the map from the kind's warp settings, and a frame
	 * for each lot with room round it (turned by up to LotTurn). Checks the result never folds (every plan square stays a
	 * fair shape) and eases it off until it doesn't. Generate does it before building the grounds. A settlement keeps the
	 * pieces its street graph laid down and is not bent.
	 */
	ADVENTURINGSIM_API void Shape(FSimZoneLayout& Layout, const FSimLayoutKindDef& Kind, FSimRng& Rng);

	/**
	 * One level as gridless ground, laid through the warp: wall and unfound secret door cells joined by thin wall segments
	 * (stopping at door edges), fences as low ones; trees, rocks and blocking props as solids (cover props low); thin edges
	 * (EdgeThickness) where open ground meets water (low) or solid earth and open air (full); rubble difficult.
	 */
	ADVENTURINGSIM_API void BuildGround(const FSimZoneLayout& Layout, int32 Level, FSimGrid& OutGrid);
	/** BuildGround for every level (Generate does it; call again after a secret door is found). */
	ADVENTURINGSIM_API void BuildGrounds(FSimZoneLayout& Layout);
	/** A walker of Radius can stand at Point on a level. */
	ADVENTURINGSIM_API bool CanStand(const FSimZoneLayout& Layout, int32 Level, const FSimPos& Point, double Radius = WalkerRadius);
	/**
	 * The point nearest to Point on a level where a walker can stand, no further than Reach metres off (Point itself if
	 * it will do): a click by a wall walks to just beside it. Unset if nowhere within Reach.
	 */
	ADVENTURINGSIM_API FSimPos NearestStand(const FSimZoneLayout& Layout, int32 Level, const FSimPos& Point, double Reach = 1.5);
	/** A walker of Radius can sweep straight from A to B on a level. */
	ADVENTURINGSIM_API bool CanWalk(const FSimZoneLayout& Layout, int32 Level, const FSimPos& A, const FSimPos& B, double Radius = WalkerRadius);
	/**
	 * A walk from a point to a point, through usable links: the cheapest way over the cells (FindPath), pulled straight
	 * against the ground so it is a few straight legs. Excludes From, ends on To. False if there is no way.
	 */
	ADVENTURINGSIM_API bool FindWalk(const FSimZoneLayout& Layout, const FSimPos& From, int32 FromLevel, const FSimPos& To, int32 ToLevel,
		TArray<FSimZoneWaypoint>& OutWalk);

	/** A picture of one level as it lies on the ground (SVG): roads, water and floors as warped cells, walls, solids, places and ways. */
	ADVENTURINGSIM_API FString ToGroundSvg(const FSimZoneLayout& Layout, const FSimArea& Area, int32 PixelsPerMetre, int32 Level);

	/**
	 * Lays out a zone's area: entries on the map edge toward each neighbour, then roads to the middle and lots along them
	 * (settlements) or clearings joined by trails (the wilds), filler houses, trees, hidden ways at their places and NPCs
	 * at their spots. Deterministic from the area's seed. False with errors if a place could not be fitted.
	 */
	ADVENTURINGSIM_API bool Generate(const FSimBuildingRules& Rules, const FSimWorld& World, const FSimArea& Area,
		const TArray<FSimZoneNpcRequest>& Npcs, FSimZoneLayout& OutLayout, TArray<FString>& OutErrors);

	/**
	 * Puts NPCs at spots in their place's lot: a spot tagged with their role, then their archetype, then "any", then any
	 * free spot there, then a free cell of the lot. Already placed keys stay. False if a lot had no room.
	 */
	ADVENTURINGSIM_API bool PlaceNpcs(FSimZoneLayout& Layout, const TArray<FSimZoneNpcRequest>& Npcs, TArray<FString>& OutErrors);

	/**
	 * Can a walker step from From onto To: a walkable neighbour on the same level, not cutting past a blocked corner, or
	 * the other end of a usable link at From?
	 */
	ADVENTURINGSIM_API bool CanStep(const FSimZoneLayout& Layout, const FIntVector& From, const FIntVector& To);

	/**
	 * Cheapest walk between two cells (8-way, no cutting corners, through usable links), From and To included. Steps that
	 * change level are the link's two ends one after the other. False if there is no way. bAllLinks: as if every hidden link
	 * were found (checks).
	 */
	ADVENTURINGSIM_API bool FindPath(const FSimZoneLayout& Layout, const FIntVector& From, const FIntVector& To, TArray<FIntVector>& OutPath,
		bool bAllLinks = false);

	/** The free walkable cell nearest to Near on its level (NPCs and the party stand there). */
	ADVENTURINGSIM_API FIntVector NearestWalkable(const FSimZoneLayout& Layout, const FIntVector& Near);

	/**
	 * Checks a layout: every place has a lot, no lot overlaps another, every link joins walkable ends, and from the main
	 * entry the party can walk to every entry, door, spot, NPC, hidden way, way down and floor cell on every level (through
	 * hidden links too), and to every place's front without them.
	 */
	ADVENTURINGSIM_API bool Check(const FSimZoneLayout& Layout, const FSimArea& Area, TArray<FString>& OutErrors);

	/**
	 * A combat grid over part of one level, cut from the level's ground (the one the party walks on): its tiles, its wall
	 * segments clipped to the box, and its solids (trees, rocks, blocking props; cover props are low). The box is of the
	 * ground's own 1.5 m tiles round where Center lies on the ground; OutOrigin is its first tile, and the cut's metres
	 * start there (a ground point P is P - Origin * 1.5 in the cut).
	 */
	ADVENTURINGSIM_API void ToCombatGrid(const FSimZoneLayout& Layout, const FIntVector& Center, int32 HalfWidth, int32 HalfHeight, FSimGrid& OutGrid,
		FIntPoint& OutOrigin);

	/** One character per cell of one level, for logs and tests. */
	ADVENTURINGSIM_API FString ToAscii(const FSimZoneLayout& Layout, int32 Level = 0);

	/**
	 * A labelled picture of one level of the layout (places, NPCs, entries, links), PixelsPerCell to a cell. NpcNames by
	 * placement key, may be empty. Other levels show faintly where they have cells.
	 */
	ADVENTURINGSIM_API FString ToSvg(const FSimZoneLayout& Layout, const FSimArea& Area, const FSimWorld& World, const TMap<int32, FString>& NpcNames,
		int32 PixelsPerCell = 14, int32 Level = 0);
}
