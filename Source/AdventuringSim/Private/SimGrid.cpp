// Adventuring - headless rules core.

#include "SimGrid.h"

void FSimGrid::Init(int32 InWidth, int32 InHeight)
{
	Width = FMath::Max(0, InWidth);
	Height = FMath::Max(0, InHeight);
	Tiles.Reset();
	Tiles.SetNum(Width * Height);
}

bool FSimGrid::FromAscii(const TArray<FString>& Rows, FSimGrid& OutGrid, FString& OutError)
{
	if (Rows.Num() == 0 || Rows[0].Len() == 0)
	{
		OutError = TEXT("map is empty");
		return false;
	}

	FSimGrid Grid;
	Grid.Init(Rows[0].Len(), Rows.Num());

	for (int32 Y = 0; Y < Rows.Num(); ++Y)
	{
		const FString& Row = Rows[Y];
		if (Row.Len() != Grid.Width)
		{
			OutError = FString::Printf(TEXT("map row %d is %d wide, expected %d"), Y, Row.Len(), Grid.Width);
			return false;
		}

		for (int32 X = 0; X < Grid.Width; ++X)
		{
			FSimTile& Tile = Grid.GetTile(FIntPoint(X, Y));
			switch (Row[X])
			{
			case TEXT('.'): Tile.Type = ESimTileType::Open; break;
			case TEXT('#'): Tile.Type = ESimTileType::Wall; break;
			case TEXT('c'): Tile.Type = ESimTileType::LowWall; break;
			case TEXT('~'): Tile.Type = ESimTileType::Difficult; break;
			case TEXT('^'): Tile.Type = ESimTileType::Open; Tile.Elevation = 1; break;
			default:
				OutError = FString::Printf(TEXT("unknown map glyph '%c' at (%d, %d)"), Row[X], X, Y);
				return false;
			}
		}
	}

	OutGrid = MoveTemp(Grid);
	return true;
}

void FSimGrid::GetPassableNeighbors(const FIntPoint& Point, TArray<FIntPoint>& OutNeighbors) const
{
	OutNeighbors.Reset();
	for (int32 DY = -1; DY <= 1; ++DY)
	{
		for (int32 DX = -1; DX <= 1; ++DX)
		{
			if (DX == 0 && DY == 0)
			{
				continue;
			}
			const FIntPoint Next(Point.X + DX, Point.Y + DY);
			if (IsPassable(Next))
			{
				OutNeighbors.Add(Next);
			}
		}
	}
}

TCHAR FSimGrid::TileGlyph(const FSimTile& Tile)
{
	switch (Tile.Type)
	{
	case ESimTileType::Wall:      return TEXT('#');
	case ESimTileType::LowWall:   return TEXT('c');
	case ESimTileType::Difficult: return TEXT('~');
	case ESimTileType::Open:
	default:                      return Tile.Elevation > 0 ? TEXT('^') : TEXT('.');
	}
}
