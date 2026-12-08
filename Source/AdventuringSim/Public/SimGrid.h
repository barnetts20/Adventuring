// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimGeo.h"
#include "SimTypes.h"

/**
 * A wall as a segment with a thickness (organic generators, Sam 2026-12-01: "irregular buildings with thin walls"). It
 * blocks movement; a full wall blocks sight, a low one (rubble, a parapet) gives half cover instead.
 */
struct ADVENTURINGSIM_API FSimWall
{
	FSimPos A;
	FSimPos B;
	double Thickness = 0.25;
	bool bLow = false;
	/** Non-zero for terrain a card made, so it can be taken away again (FSimGrid::RemoveTagged). */
	int32 Tag = 0;
};

/** A solid shape: a closed polygon (a boulder, a tree trunk, a pillar). Blocks movement; blocks sight unless low. */
struct ADVENTURINGSIM_API FSimSolid
{
	TArray<FSimPos> Points;
	bool bLow = false;
	/** What it is, for the view: rock, tree, rubble, pillar, wall (a map's # block), low_wall (a map's c block). */
	FName Kind;
	/** Non-zero for terrain a card made (FSimGrid::RemoveTagged). */
	int32 Tag = 0;
};

/** Hard going: a closed polygon of difficult ground (mud, rubble, brambles). Every metre walked inside costs more. */
struct ADVENTURINGSIM_API FSimPatch
{
	TArray<FSimPos> Points;
	/** Movement cost per metre inside (overlapping patches take the highest). */
	double MoveMultiplier = 2.0;
	/** Non-zero for terrain a card made (FSimGrid::RemoveTagged). */
	int32 Tag = 0;
};

/** Ground height in metres on a regular lattice of samples, bilinear between them. Empty means flat ground. */
struct ADVENTURINGSIM_API FSimHeightfield
{
	/** Samples along X and Y. Sample (0, 0) sits at the map's corner (0, 0) m. */
	int32 Width = 0;
	int32 Height = 0;
	double Spacing = 1.5;
	TArray<double> Samples;

	bool IsEmpty() const { return Samples.Num() == 0 || Width < 2 || Height < 2; }
	void Init(int32 InWidth, int32 InHeight, double InSpacing);
	double& Sample(int32 X, int32 Y) { return Samples[Y * Width + X]; }
	double Sample(int32 X, int32 Y) const { return Samples[Y * Width + X]; }
	/** Height at a point (clamped to the lattice). */
	double At(const FSimPos& Point) const;
};

/**
 * The battlefield: a rectangle in metres holding shapes. Combat is gridless (Sam, 2026-12-01): units stand anywhere
 * (FSimPos), ranges are measured edge to edge (SimGeo), and the ground is described only by geometry: wall segments,
 * solid polygons, difficult patches, cave rock and a heightfield. Character maps (FromAscii) are turned into those same
 * shapes when they load, so there is no tile layer underneath.
 */
struct ADVENTURINGSIM_API FSimGrid
{
	/** Size of the field in metres; (0, 0) is its corner. */
	double SizeX = 0.0;
	double SizeY = 0.0;

	/** Wall segments. Call MarkGeometryChanged after editing. */
	TArray<FSimWall> Walls;
	/** Solid shapes. Call MarkGeometryChanged after editing. */
	TArray<FSimSolid> Solids;
	/** Difficult ground. Call MarkGeometryChanged after editing. */
	TArray<FSimPatch> Patches;
	/** Ground height; empty is flat. */
	FSimHeightfield Ground;
	/**
	 * Solid rock on the 0.5 m lattice (SimGeo::NavStep cells, RockWidth across), for caves: 1 = rock. Empty = none. The
	 * cave's outline is also in Walls, so circles slide along a smooth edge; this mask says what is inside it.
	 */
	TArray<uint8> Rock;
	int32 RockWidth = 0;
	int32 RockHeight = 0;

	/** An empty field of the given size in metres. */
	void Init(double InSizeX, double InSizeY);

	/**
	 * Builds a field from a character map (all rows the same length), one character per 1.5 m square. Runs of the same
	 * character become one shape:
	 *   .  open ground
	 *   #  wall: a solid block (blocks movement and sight)
	 *   c  low wall: a low solid block (blocks movement, half cover)
	 *   ~  difficult ground: a patch that doubles movement cost
	 *   ^  high ground: the heightfield raised 1.5 m over the square, sloping down over the next 0.5 m
	 */
	static bool FromAscii(const TArray<FString>& Rows, FSimGrid& OutGrid, FString& OutError);

	/** The point of a character map's column and row: the middle of its 1.5 m square. */
	static FSimPos MapPoint(int32 Column, int32 Row) { return FSimPos(FIntPoint(Column, Row)); }

	// ---- Queries (metres) ----

	double WidthMetres() const { return SizeX; }
	double HeightMetres() const { return SizeY; }
	bool IsEmpty() const { return SizeX <= 0.0 || SizeY <= 0.0; }

	bool IsInBounds(const FSimPos& Point) const
	{
		return Point.X >= 0.0 && Point.Y >= 0.0 && Point.X < SizeX && Point.Y < SizeY;
	}

	/** Ground height in metres under a point. */
	double HeightAt(const FSimPos& Point) const { return Ground.At(Point); }

	/** The 0.5 m rock cell under a point is rock. */
	bool IsRockAt(const FSimPos& Point) const;

	/** Movement cost per metre at a point: 1, or the worst difficult patch the point is in. */
	double MoveMultiplierAt(const FSimPos& Point) const;

	/** A circle of Radius at Point lies on the field and overlaps no wall, solid or rock. */
	bool IsCircleClear(const FSimPos& Point, double Radius) const;

	/**
	 * The straight line between two points crosses no wall, full solid or rising ground (low walls and units don't
	 * block sight). Eyes are SimGeo::EyeHeight above the ground at both ends.
	 */
	bool HasSightLine(const FSimPos& From, const FSimPos& To) const;

	/** The line from From to To crosses something low (a low wall or low solid) within SimGeo::CoverReach of To. */
	bool HasCoverAlong(const FSimPos& From, const FSimPos& To) const;

	/**
	 * Movement cost of walking straight from A to B: each piece's length times the multiplier of the ground it crosses,
	 * plus SimGeo::ClimbCost for every metre climbed (going down is free). Not symmetric on slopes.
	 */
	double SegmentCost(const FSimPos& A, const FSimPos& B) const;

	/** What blocks a circle at Point: 0 nothing, 1 only low things (low walls, rubble), 2 something full height. */
	int32 BlockAt(const FSimPos& Point, double Radius) const;

	/** True if the field has any segment, solid or rock geometry. */
	bool HasGeometry() const { return Walls.Num() > 0 || Solids.Num() > 0 || Rock.Num() > 0; }
	/** Rebuilds the lookup the queries use; call after changing Walls, Solids, Patches or Rock. */
	void MarkGeometryChanged() { bIndexBuilt = false; }
	/** Removes every wall, solid and patch with this tag (a card's terrain running out). Returns how many went. */
	int32 RemoveTagged(int32 Tag);

private:
	/** A collision edge: a wall, or one side of a solid (half thickness 0). */
	struct FEdge
	{
		FSimPos A;
		FSimPos B;
		double HalfThickness = 0.0;
		bool bLow = false;
	};
	/** The lookup is a set of square buckets this wide, each listing the edges, solids and patches touching it. */
	static constexpr double BucketSize = 1.5;
	mutable int32 BucketsX = 0;
	mutable int32 BucketsY = 0;
	mutable TArray<FEdge> Edges;
	mutable TArray<TArray<int32>> EdgeBuckets;
	mutable TArray<TArray<int32>> SolidBuckets;
	mutable TArray<TArray<int32>> PatchBuckets;
	mutable TArray<uint32> EdgeStamps;
	mutable uint32 Stamp = 0;
	mutable bool bIndexBuilt = false;
	void BuildIndex() const;
	/** The bucket a point falls in, clamped to the field. */
	FIntPoint BucketOf(const FSimPos& Point) const;
	/** Calls Visit(EdgeIndex) once for each edge in the buckets a box touches; Visit returns true to stop. */
	template <typename FunctorType>
	void ForEdgesInBox(double MinX, double MinY, double MaxX, double MaxY, FunctorType&& Visit) const;
	/** Calls Visit(EdgeIndex) once for each edge in the buckets a segment passes through; Visit returns true to stop. */
	template <typename FunctorType>
	void ForEdgesAlong(const FSimPos& From, const FSimPos& To, FunctorType&& Visit) const;
	/** Calls Visit(BucketIndex) for each bucket a segment passes through, in order; Visit returns true to stop. */
	template <typename FunctorType>
	void ForBucketsAlong(const FSimPos& From, const FSimPos& To, FunctorType&& Visit) const;
	bool IsInsideSolid(const FSimPos& Point, bool bLowToo) const;
};
