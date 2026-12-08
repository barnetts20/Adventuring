// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimTypes.h"

struct FSimUnit;

/**
 * A point on the battlefield, in metres (gridless combat, Sam 2026-12-01). X and Y run the same way as a character
 * map's columns and rows: square (x, y) covers [1.5x, 1.5x + 1.5) on each axis, and converts to its middle, so things
 * written by column and row (scenarios, zone cells, tests) still read naturally. There is no grid under the fight.
 */
struct ADVENTURINGSIM_API FSimPos
{
	double X = 0.0;
	double Y = 0.0;

	FSimPos() = default;
	FSimPos(double InX, double InY) : X(InX), Y(InY) {}
	/** The middle of a map square / zone cell (column, row). */
	FSimPos(const FIntPoint& Tile) : X(Tile.X * 1.5 + 0.75), Y(Tile.Y * 1.5 + 0.75) {}

	/** "No point": the default for a command or event that isn't aimed at a spot. */
	static FSimPos Unset() { return FSimPos(-1.0e6, -1.0e6); }
	bool IsSet() const { return X > -1.0e5 && Y > -1.0e5; }

	/** The terrain tile the point is in. */
	FIntPoint ToCell() const { return FIntPoint(FMath::FloorToInt(X / 1.5), FMath::FloorToInt(Y / 1.5)); }

	FSimPos operator+(const FSimPos& Other) const { return FSimPos(X + Other.X, Y + Other.Y); }
	FSimPos operator-(const FSimPos& Other) const { return FSimPos(X - Other.X, Y - Other.Y); }
	FSimPos operator*(double Scale) const { return FSimPos(X * Scale, Y * Scale); }
	FSimPos operator/(double Scale) const { return FSimPos(X / Scale, Y / Scale); }
	FSimPos operator-() const { return FSimPos(-X, -Y); }
	FSimPos& operator+=(const FSimPos& Other) { X += Other.X; Y += Other.Y; return *this; }
	FSimPos& operator-=(const FSimPos& Other) { X -= Other.X; Y -= Other.Y; return *this; }

	double SizeSquared() const { return X * X + Y * Y; }
	double Size() const { return FMath::Sqrt(SizeSquared()); }
	double Dot(const FSimPos& Other) const { return X * Other.X + Y * Other.Y; }
	double Cross(const FSimPos& Other) const { return X * Other.Y - Y * Other.X; }
	bool IsZero() const { return FMath::Abs(X) < 1.0e-9 && FMath::Abs(Y) < 1.0e-9; }
	/** Unit length, or zero for a zero vector. */
	FSimPos Normal() const
	{
		const double Length = Size();
		return Length < 1.0e-9 ? FSimPos() : FSimPos(X / Length, Y / Length);
	}

	/** "(4.50, 3.00)". */
	FString ToString() const { return FString::Printf(TEXT("(%.2f, %.2f)"), X, Y); }
};

/** Positions compare to a micrometre, so a tile centre computed twice is the same point. */
inline bool operator==(const FSimPos& A, const FSimPos& B) { return FMath::Abs(A.X - B.X) < 1.0e-6 && FMath::Abs(A.Y - B.Y) < 1.0e-6; }
inline bool operator!=(const FSimPos& A, const FSimPos& B) { return !(A == B); }

/**
 * Battlefield geometry in metres. One old tile is 1.5 m. Ranges are edge to edge: the gap between two units is the
 * distance between their centres less both radii, so a unit's size counts toward being reached.
 */
namespace SimGeo
{
	/** One character of a map, one zone cell: 1.5 m (what a tile was before combat went gridless). */
	inline constexpr double TileSize = 1.5;
	/** The pathfinding lattice: three nodes a tile, so every tile centre is a node. */
	inline constexpr double NavStep = 0.5;
	/** Melee reach: "adjacent", a body's gap of 1.5 m (what an old tile's eight neighbours were). */
	inline constexpr double MeleeReach = 1.5;
	/** Reach weapons (old range 2). */
	inline constexpr double ReachWeaponReach = 3.0;
	/** Slack for comparing metres. */
	inline constexpr double Epsilon = 1.0e-6;
	/** A low wall gives cover when the line of fire crosses it this close to the target's centre. */
	inline constexpr double CoverReach = 1.6;
	/** Sampling step for sight lines and swept moves. */
	inline constexpr double SampleStep = 0.1;
	/** Eye height above the ground for line of sight over rising ground, in metres. */
	inline constexpr double EyeHeight = 1.5;
	/** Extra movement per metre climbed (going down is free). */
	inline constexpr double ClimbCost = 2.0;
	/** Standing this much higher than a target counts as high ground (Steady Aim). */
	inline constexpr double HighGroundRise = 0.75;

	/** A count of 1.5 m map squares, in metres. */
	constexpr double Tiles(double Count) { return Count * TileSize; }

	/** A unit's footprint radius by size. */
	ADVENTURINGSIM_API double RadiusForSize(ESimSize Size);

	ADVENTURINGSIM_API double Distance(const FSimPos& A, const FSimPos& B);

	/** Edge-to-edge gap between two circles, at least 0. */
	ADVENTURINGSIM_API double Gap(const FSimPos& A, double RadiusA, const FSimPos& B, double RadiusB);
	/** Edge-to-edge gap between two units where they stand. */
	ADVENTURINGSIM_API double Gap(const FSimUnit& A, const FSimUnit& B);
	/** Gap between A, if it stood at At, and B. */
	ADVENTURINGSIM_API double GapFrom(const FSimUnit& A, const FSimPos& At, const FSimUnit& B);
	/** Gap from a unit's edge to a point. */
	ADVENTURINGSIM_API double GapToPoint(const FSimUnit& Unit, const FSimPos& Point);

	/** Gap within Reach (with slack). */
	inline bool Within(double GapMetres, double Reach) { return GapMetres <= Reach + Epsilon; }
	/** Within melee reach of each other. */
	ADVENTURINGSIM_API bool Adjacent(const FSimUnit& A, const FSimUnit& B);
	/** Units touch or overlap (centres closer than the radii allow). */
	ADVENTURINGSIM_API bool Overlaps(const FSimPos& A, double RadiusA, const FSimPos& B, double RadiusB);

	/** Unit vector from one point toward another (zero when they're the same point). */
	ADVENTURINGSIM_API FSimPos Direction(const FSimPos& From, const FSimPos& To);

	/** Unit vector at an angle in degrees (0 = +X, 90 = +Y). */
	ADVENTURINGSIM_API FSimPos FromAngle(double Degrees);
	/** The angle of a vector in degrees, 0..360. */
	ADVENTURINGSIM_API double AngleOf(const FSimPos& Vector);

	/**
	 * Splits a segment into Count even pieces no longer than Step (at least 1). Point I of Count (1-based) is
	 * Lerp(A, B, I / Count).
	 */
	ADVENTURINGSIM_API int32 SampleCount(const FSimPos& A, const FSimPos& B, double Step = SampleStep);
	ADVENTURINGSIM_API FSimPos Lerp(const FSimPos& A, const FSimPos& B, double Alpha);

	/** Shortest distance from a point to the segment A-B. */
	ADVENTURINGSIM_API double DistanceToSegment(const FSimPos& Point, const FSimPos& A, const FSimPos& B);
	/** Segments AB and CD cross (touching counts); OutAlpha is where along AB, 0 to 1. */
	ADVENTURINGSIM_API bool SegmentsIntersect(const FSimPos& A, const FSimPos& B, const FSimPos& C, const FSimPos& D, double& OutAlpha);
	/** Shortest distance between segments AB and CD (0 if they cross). */
	ADVENTURINGSIM_API double SegmentDistance(const FSimPos& A, const FSimPos& B, const FSimPos& C, const FSimPos& D);
	/** Point inside a closed polygon (even-odd rule; the last point joins the first). */
	ADVENTURINGSIM_API bool PointInPolygon(const FSimPos& Point, const TArray<FSimPos>& Polygon);


	/** Total length of a polyline that starts at Start. */
	ADVENTURINGSIM_API double PathLength(const FSimPos& Start, const TArray<FSimPos>& Path);

	/** Formats metres for card and log text: "9 m", "3.5 m". */
	ADVENTURINGSIM_API FString Metres(double Value);
}
