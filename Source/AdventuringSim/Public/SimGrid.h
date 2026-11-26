// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimTypes.h"

struct ADVENTURINGSIM_API FSimTile
{
	ESimTileType Type = ESimTileType::Open;
	/** 0 = ground. Higher tiles are high ground for Steady Aim and similar rules. */
	int8 Elevation = 0;

	bool BlocksMovement() const { return Type == ESimTileType::Wall || Type == ESimTileType::LowWall; }
	bool BlocksSight() const { return Type == ESimTileType::Wall; }
	bool GivesCover() const { return Type == ESimTileType::LowWall; }
	/** Movement cost to enter this tile. */
	int32 MoveCost() const { return Type == ESimTileType::Difficult ? 2 : 1; }
};

/**
 * The combat grid. Square tiles, 8-way movement, Chebyshev distance (a diagonal
 * step counts as 1), so "within 2 tiles" is a 5x5 square.
 */
struct ADVENTURINGSIM_API FSimGrid
{
	int32 Width = 0;
	int32 Height = 0;
	TArray<FSimTile> Tiles;

	void Init(int32 InWidth, int32 InHeight);

	/**
	 * Builds a grid from ASCII rows (all rows the same length):
	 *   .  open          #  wall (blocks movement and sight)
	 *   c  low wall (blocks movement, half cover)
	 *   ~  difficult terrain (double movement cost)
	 *   ^  high ground (open, elevation 1)
	 */
	static bool FromAscii(const TArray<FString>& Rows, FSimGrid& OutGrid, FString& OutError);

	bool IsInBounds(const FIntPoint& Point) const
	{
		return Point.X >= 0 && Point.Y >= 0 && Point.X < Width && Point.Y < Height;
	}

	const FSimTile& GetTile(const FIntPoint& Point) const { return Tiles[ToIndex(Point)]; }
	FSimTile& GetTile(const FIntPoint& Point) { return Tiles[ToIndex(Point)]; }

	/** In bounds and not blocked by terrain. Does not consider units. */
	bool IsPassable(const FIntPoint& Point) const { return IsInBounds(Point) && !GetTile(Point).BlocksMovement(); }

	/** Chebyshev distance in tiles. */
	static int32 Distance(const FIntPoint& A, const FIntPoint& B)
	{
		return FMath::Max(FMath::Abs(A.X - B.X), FMath::Abs(A.Y - B.Y));
	}

	/** The up-to-8 passable neighbours of a tile (terrain only). */
	void GetPassableNeighbors(const FIntPoint& Point, TArray<FIntPoint>& OutNeighbors) const;

	/** The ASCII glyph for one tile (inverse of FromAscii). */
	static TCHAR TileGlyph(const FSimTile& Tile);

private:
	int32 ToIndex(const FIntPoint& Point) const
	{
		check(IsInBounds(Point));
		return Point.Y * Width + Point.X;
	}
};
