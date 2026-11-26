// Adventuring - headless rules core.

#include "SimPathfinding.h"

#include "Algo/Reverse.h"

#include "SimGrid.h"
#include "SimState.h"
#include "SimUnit.h"

bool FSimPathMap::GetPath(const FIntPoint& Goal, TArray<FIntPoint>& OutPath) const
{
	OutPath.Reset();
	if (!Cost.Contains(Goal))
	{
		return false;
	}

	FIntPoint Current = Goal;
	while (Current != Origin)
	{
		OutPath.Add(Current);
		const FIntPoint* Prev = Parent.Find(Current);
		if (!Prev)
		{
			OutPath.Reset();
			return false;
		}
		Current = *Prev;
	}
	Algo::Reverse(OutPath);
	return true;
}

namespace SimPathfinding
{
	bool CanStep(const FSimState& State, const FSimUnit& Mover, const FIntPoint& From, const FIntPoint& To)
	{
		const FSimGrid& Grid = State.Grid;
		if (FSimGrid::Distance(From, To) != 1 || !Grid.IsPassable(To))
		{
			return false;
		}

		// No cutting corners past walls on diagonals.
		const int32 DX = To.X - From.X;
		const int32 DY = To.Y - From.Y;
		if (DX != 0 && DY != 0)
		{
			if (!Grid.IsPassable(FIntPoint(From.X + DX, From.Y)) || !Grid.IsPassable(FIntPoint(From.X, From.Y + DY)))
			{
				return false;
			}
		}

		// Living enemies block; allies can be passed through.
		if (const FSimUnit* Occupant = State.FindUnitAt(To))
		{
			if (Occupant->Id != Mover.Id && Occupant->Team != Mover.Team)
			{
				return false;
			}
		}
		return true;
	}

	bool CanEndOn(const FSimState& State, const FSimUnit& Mover, const FIntPoint& Tile)
	{
		if (!State.Grid.IsPassable(Tile))
		{
			return false;
		}
		const FSimUnit* Occupant = State.FindUnitAt(Tile);
		return !Occupant || Occupant->Id == Mover.Id;
	}

	int32 StepCost(const FSimState& State, const FIntPoint& Tile)
	{
		return State.Grid.GetTile(Tile).MoveCost();
	}

	void BuildPathMap(const FSimState& State, const FSimUnit& Mover, int32 MaxCost, FSimPathMap& OutMap)
	{
		OutMap.Origin = Mover.Position;
		OutMap.Cost.Reset();
		OutMap.Parent.Reset();
		OutMap.Cost.Add(Mover.Position, 0);

		// Grids are small (a few hundred tiles), so a linear-scan open list is fine and fully deterministic.
		TArray<FIntPoint> Open;
		Open.Add(Mover.Position);
		TSet<FIntPoint> Closed;

		while (Open.Num() > 0)
		{
			int32 BestIndex = 0;
			int32 BestCost = OutMap.Cost.FindRef(Open[0]);
			for (int32 Index = 1; Index < Open.Num(); ++Index)
			{
				const int32 Cost = OutMap.Cost.FindRef(Open[Index]);
				if (Cost < BestCost)
				{
					BestCost = Cost;
					BestIndex = Index;
				}
			}

			const FIntPoint Current = Open[BestIndex];
			Open.RemoveAt(BestIndex);
			if (Closed.Contains(Current))
			{
				continue;
			}
			Closed.Add(Current);

			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					if (DX == 0 && DY == 0)
					{
						continue;
					}
					const FIntPoint Next(Current.X + DX, Current.Y + DY);
					if (Closed.Contains(Next) || !CanStep(State, Mover, Current, Next))
					{
						continue;
					}

					const int32 NewCost = BestCost + StepCost(State, Next);
					if (MaxCost >= 0 && NewCost > MaxCost)
					{
						continue;
					}

					const int32* Existing = OutMap.Cost.Find(Next);
					if (!Existing || NewCost < *Existing)
					{
						OutMap.Cost.Add(Next, NewCost);
						OutMap.Parent.Add(Next, Current);
						Open.Add(Next);
					}
				}
			}
		}
	}

	int32 ValidatePath(const FSimState& State, const FSimUnit& Mover, const TArray<FIntPoint>& Path, int32 MaxCost, FString& OutError)
	{
		if (Path.Num() == 0)
		{
			OutError = TEXT("empty path");
			return -1;
		}

		int32 Total = 0;
		FIntPoint Current = Mover.Position;
		for (const FIntPoint& Next : Path)
		{
			if (!CanStep(State, Mover, Current, Next))
			{
				OutError = FString::Printf(TEXT("illegal step (%d, %d) -> (%d, %d)"), Current.X, Current.Y, Next.X, Next.Y);
				return -1;
			}
			Total += StepCost(State, Next);
			Current = Next;
		}

		if (MaxCost >= 0 && Total > MaxCost)
		{
			OutError = FString::Printf(TEXT("path costs %d, only %d movement left"), Total, MaxCost);
			return -1;
		}
		if (!CanEndOn(State, Mover, Current))
		{
			OutError = FString::Printf(TEXT("can't end movement on occupied tile (%d, %d)"), Current.X, Current.Y);
			return -1;
		}
		return Total;
	}
}
