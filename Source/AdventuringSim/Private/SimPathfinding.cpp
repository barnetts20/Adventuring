// Adventuring - headless rules core.

#include "SimPathfinding.h"

#include "Algo/Reverse.h"

#include "SimGrid.h"
#include "SimState.h"
#include "SimUnit.h"

namespace
{
	bool ClearOfBlockers(const FSimPos& Point, double Radius, const TArray<FSimPos>& Positions, const TArray<double>& Radii)
	{
		for (int32 Index = 0; Index < Positions.Num(); ++Index)
		{
			if (SimGeo::Overlaps(Point, Radius, Positions[Index], Radii[Index]))
			{
				return false;
			}
		}
		return true;
	}

	bool SweepClear(const FSimGrid& Grid, const FSimPos& A, const FSimPos& B, double Radius,
		const TArray<FSimPos>& Positions, const TArray<double>& Radii)
	{
		const int32 Count = SimGeo::SampleCount(A, B);
		for (int32 Index = 1; Index <= Count; ++Index)
		{
			const FSimPos Point = SimGeo::Lerp(A, B, double(Index) / Count);
			if (!Grid.IsCircleClear(Point, Radius) || !ClearOfBlockers(Point, Radius, Positions, Radii))
			{
				return false;
			}
		}
		return true;
	}

	void CollectBlockers(const FSimState& State, const FSimUnit& Mover, TArray<FSimPos>& OutPositions, TArray<double>& OutRadii)
	{
		OutPositions.Reset();
		OutRadii.Reset();
		for (const FSimUnit& Other : State.Units)
		{
			if (Other.Id != Mover.Id && Other.IsAlive())
			{
				OutPositions.Add(Other.Position);
				OutRadii.Add(Other.Radius);
			}
		}
	}

	/** A small binary min-heap of (cost, node), ties to the lower node so the search is deterministic. */
	struct FOpenEntry
	{
		double Cost = 0.0;
		int32 Node = INDEX_NONE;
	};

	bool Before(const FOpenEntry& A, const FOpenEntry& B)
	{
		return A.Cost < B.Cost || (A.Cost == B.Cost && A.Node < B.Node);
	}

	void HeapPush(TArray<FOpenEntry>& Heap, const FOpenEntry& Entry)
	{
		int32 Index = Heap.Add(Entry);
		while (Index > 0)
		{
			const int32 ParentIndex = (Index - 1) / 2;
			if (!Before(Heap[Index], Heap[ParentIndex]))
			{
				break;
			}
			Swap(Heap[Index], Heap[ParentIndex]);
			Index = ParentIndex;
		}
	}

	FOpenEntry HeapPop(TArray<FOpenEntry>& Heap)
	{
		const FOpenEntry Top = Heap[0];
		Heap[0] = Heap.Last();
		Heap.Pop();
		int32 Index = 0;
		while (true)
		{
			const int32 Left = Index * 2 + 1;
			const int32 Right = Left + 1;
			int32 Smallest = Index;
			if (Left < Heap.Num() && Before(Heap[Left], Heap[Smallest]))
			{
				Smallest = Left;
			}
			if (Right < Heap.Num() && Before(Heap[Right], Heap[Smallest]))
			{
				Smallest = Right;
			}
			if (Smallest == Index)
			{
				break;
			}
			Swap(Heap[Index], Heap[Smallest]);
			Index = Smallest;
		}
		return Top;
	}
}

int32 FSimPathMap::NodeIndex(const FSimPos& Point) const
{
	const int32 X = FMath::FloorToInt(Point.X / SimGeo::NavStep);
	const int32 Y = FMath::FloorToInt(Point.Y / SimGeo::NavStep);
	if (X < 0 || Y < 0 || X >= NavWidth || Y >= NavHeight)
	{
		return INDEX_NONE;
	}
	return Y * NavWidth + X;
}

FSimPos FSimPathMap::NodeCentre(int32 Index) const
{
	const int32 X = Index % NavWidth;
	const int32 Y = Index / NavWidth;
	return FSimPos((X + 0.5) * SimGeo::NavStep, (Y + 0.5) * SimGeo::NavStep);
}

bool FSimPathMap::IsSpotClear(const FSimPos& Point) const
{
	return Grid.IsCircleClear(Point, MoverRadius) && ClearOfBlockers(Point, MoverRadius, BlockerPositions, BlockerRadii);
}

bool FSimPathMap::IsSegmentClear(const FSimPos& A, const FSimPos& B) const
{
	return SweepClear(Grid, A, B, MoverRadius, BlockerPositions, BlockerRadii);
}

double FSimPathMap::GetCost(const FSimPos& Point) const
{
	if (Point == Origin)
	{
		return 0.0;
	}
	const int32 Node = NodeIndex(Point);
	if (Node == INDEX_NONE || NodeCost[Node] < 0.0)
	{
		return -1.0;
	}
	const FSimPos Centre = NodeCentre(Node);
	if (Centre == Point)
	{
		return NodeCost[Node];
	}
	if (!IsSegmentClear(Centre, Point))
	{
		return -1.0;
	}
	return NodeCost[Node] + Grid.SegmentCost(Centre, Point);
}

bool FSimPathMap::IsReachable(const FSimPos& Point) const
{
	return Point != Origin && GetCost(Point) >= 0.0;
}

bool FSimPathMap::GetPath(const FSimPos& Goal, TArray<FSimPos>& OutPath) const
{
	OutPath.Reset();
	if (!IsReachable(Goal))
	{
		return false;
	}

	// The node chain back to the origin.
	TArray<FSimPos> Raw;
	const int32 GoalNode = NodeIndex(Goal);
	if (NodeCentre(GoalNode) != Goal)
	{
		Raw.Add(Goal);
	}
	for (int32 Node = GoalNode; Node != INDEX_NONE; Node = Parent[Node])
	{
		Raw.Add(NodeCentre(Node));
	}
	if (Raw.Last() == Origin)
	{
		Raw.Pop();
	}
	Raw.Add(Origin);
	Algo::Reverse(Raw);

	// Cost along the raw chain, so a shortcut is only taken when it is no dearer (difficult terrain can make the
	// straight line the expensive one).
	TArray<double> Running;
	Running.Add(0.0);
	for (int32 Index = 1; Index < Raw.Num(); ++Index)
	{
		Running.Add(Running.Last() + Grid.SegmentCost(Raw[Index - 1], Raw[Index]));
	}

	// String-pull: from each anchor, jump to the farthest point that a straight, clear, no-dearer segment reaches.
	int32 Anchor = 0;
	while (Anchor < Raw.Num() - 1)
	{
		int32 Next = Anchor + 1;
		for (int32 Candidate = Raw.Num() - 1; Candidate > Anchor + 1; --Candidate)
		{
			if (Grid.SegmentCost(Raw[Anchor], Raw[Candidate]) <= Running[Candidate] - Running[Anchor] + SimGeo::Epsilon
				&& IsSegmentClear(Raw[Anchor], Raw[Candidate]))
			{
				Next = Candidate;
				break;
			}
		}
		OutPath.Add(Raw[Next]);
		Anchor = Next;
	}
	return OutPath.Num() > 0;
}

namespace SimPathfinding
{
	bool CanEndOn(const FSimState& State, const FSimUnit& Mover, const FSimPos& Point)
	{
		if (!State.Grid.IsCircleClear(Point, Mover.Radius))
		{
			return false;
		}
		for (const FSimUnit& Other : State.Units)
		{
			if (Other.Id != Mover.Id && Other.IsAlive() && SimGeo::Overlaps(Point, Mover.Radius, Other.Position, Other.Radius))
			{
				return false;
			}
		}
		return true;
	}

	bool CanWalk(const FSimState& State, const FSimUnit& Mover, const FSimPos& A, const FSimPos& B)
	{
		TArray<FSimPos> Positions;
		TArray<double> Radii;
		CollectBlockers(State, Mover, Positions, Radii);
		return SweepClear(State.Grid, A, B, Mover.Radius, Positions, Radii);
	}

	double StepCost(const FSimState& State, const FSimPos& A, const FSimPos& B)
	{
		return State.Grid.SegmentCost(A, B);
	}

	bool NearestFreeSpot(const FSimState& State, const FSimUnit& Mover, const FSimPos& Around, double MaxDistance, FSimPos& OutSpot)
	{
		if (CanEndOn(State, Mover, Around))
		{
			OutSpot = Around;
			return true;
		}
		constexpr double RingStep = 0.25;
		for (int32 Ring = 1; Ring * RingStep <= MaxDistance + SimGeo::Epsilon; ++Ring)
		{
			const double Out = Ring * RingStep;
			const int32 Tries = FMath::Max(8, FMath::CeilToInt(2.0 * UE_DOUBLE_PI * Out / RingStep));
			for (int32 Try = 0; Try < Tries; ++Try)
			{
				const double Angle = -0.5 * UE_DOUBLE_PI + 2.0 * UE_DOUBLE_PI * Try / Tries;
				const FSimPos Spot = Around + FSimPos(FMath::Cos(Angle), FMath::Sin(Angle)) * Out;
				if (CanEndOn(State, Mover, Spot))
				{
					OutSpot = Spot;
					return true;
				}
			}
		}
		return false;
	}

	void BuildPathMap(const FSimState& State, const FSimUnit& Mover, double MaxCost, FSimPathMap& OutMap)
	{
		OutMap.Origin = Mover.Position;
		OutMap.MoverId = Mover.Id;
		OutMap.MoverRadius = Mover.Radius;
		OutMap.NavWidth = FMath::Max(0, FMath::FloorToInt(State.Grid.WidthMetres() / SimGeo::NavStep + SimGeo::Epsilon));
		OutMap.NavHeight = FMath::Max(0, FMath::FloorToInt(State.Grid.HeightMetres() / SimGeo::NavStep + SimGeo::Epsilon));
		OutMap.Grid = State.Grid;
		CollectBlockers(State, Mover, OutMap.BlockerPositions, OutMap.BlockerRadii);
		OutMap.Spots.Reset();

		const int32 NodeCount = OutMap.NavWidth * OutMap.NavHeight;
		OutMap.NodeCost.Init(-1.0, NodeCount);
		OutMap.Parent.Init(INDEX_NONE, NodeCount);
		if (NodeCount == 0)
		{
			return;
		}

		// Node standability, worked out on first touch: 0 unknown, 1 clear, 2 blocked.
		TArray<uint8> Standable;
		Standable.Init(0, NodeCount);
		auto IsClear = [&OutMap, &Standable](int32 Node)
		{
			if (Standable[Node] == 0)
			{
				Standable[Node] = OutMap.IsSpotClear(OutMap.NodeCentre(Node)) ? 1 : 2;
			}
			return Standable[Node] == 1;
		};
		const double Limit = MaxCost < 0.0 ? TNumericLimits<double>::Max() : MaxCost + SimGeo::Epsilon;

		TArray<FOpenEntry> Open;
		TArray<uint8> Closed;
		Closed.Init(0, NodeCount);

		// Seed: the node the mover stands in, and, when it stands off-centre, the nodes around it it can walk to.
		const int32 StartNode = OutMap.NodeIndex(Mover.Position);
		if (StartNode != INDEX_NONE)
		{
			const int32 SX = StartNode % OutMap.NavWidth;
			const int32 SY = StartNode / OutMap.NavWidth;
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					const int32 X = SX + DX;
					const int32 Y = SY + DY;
					if (X < 0 || Y < 0 || X >= OutMap.NavWidth || Y >= OutMap.NavHeight)
					{
						continue;
					}
					const int32 Node = Y * OutMap.NavWidth + X;
					const FSimPos Centre = OutMap.NodeCentre(Node);
					if (Centre == Mover.Position)
					{
						OutMap.NodeCost[Node] = 0.0;
						HeapPush(Open, { 0.0, Node });
						continue;
					}
					if (!IsClear(Node) || !OutMap.IsSegmentClear(Mover.Position, Centre))
					{
						continue;
					}
					const double Cost = State.Grid.SegmentCost(Mover.Position, Centre);
					if (Cost <= Limit && (OutMap.NodeCost[Node] < 0.0 || Cost < OutMap.NodeCost[Node]))
					{
						OutMap.NodeCost[Node] = Cost;
						HeapPush(Open, { Cost, Node });
					}
				}
			}
		}

		// Sixteen directions (straight, diagonal and knight's moves), so lattice costs sit within about 3% of a straight
		// line before GetPath straightens them.
		static const int32 Offsets[16][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { 1, -1 }, { -1, 1 }, { -1, -1 },
			{ 2, 1 }, { 2, -1 }, { -2, 1 }, { -2, -1 }, { 1, 2 }, { 1, -2 }, { -1, 2 }, { -1, -2 } };
		while (Open.Num() > 0)
		{
			const FOpenEntry Entry = HeapPop(Open);
			if (Closed[Entry.Node] || Entry.Cost > OutMap.NodeCost[Entry.Node] + SimGeo::Epsilon)
			{
				continue;
			}
			Closed[Entry.Node] = 1;
			const FSimPos Here = OutMap.NodeCentre(Entry.Node);
			const int32 HX = Entry.Node % OutMap.NavWidth;
			const int32 HY = Entry.Node / OutMap.NavWidth;
			if (Here != Mover.Position)
			{
				OutMap.Spots.Add(FIntPoint(HX, HY), Entry.Cost);
			}

			for (const auto& Offset : Offsets)
			{
				const int32 X = HX + Offset[0];
				const int32 Y = HY + Offset[1];
				if (X < 0 || Y < 0 || X >= OutMap.NavWidth || Y >= OutMap.NavHeight)
				{
					continue;
				}
				const int32 Node = Y * OutMap.NavWidth + X;
				if (Closed[Node] || !IsClear(Node))
				{
					continue;
				}
				// Diagonal links need both straight neighbours clear: no squeezing past a corner. A knight's move passes
				// between two nodes (the one a straight step along its long axis reaches, and the diagonal one): both clear.
				const int32 AX = FMath::Abs(Offset[0]);
				const int32 AY = FMath::Abs(Offset[1]);
				if (AX == 1 && AY == 1
					&& (!IsClear(HY * OutMap.NavWidth + X) || !IsClear(Y * OutMap.NavWidth + HX)))
				{
					continue;
				}
				if (AX + AY == 3)
				{
					const int32 SX = FMath::Sign(Offset[0]);
					const int32 SY = FMath::Sign(Offset[1]);
					const int32 Straight = AX == 2 ? HY * OutMap.NavWidth + (HX + SX) : (HY + SY) * OutMap.NavWidth + HX;
					const int32 Diagonal = (HY + SY) * OutMap.NavWidth + (HX + SX);
					if (!IsClear(Straight) || !IsClear(Diagonal))
					{
						continue;
					}
				}
				const FSimPos There = OutMap.NodeCentre(Node);
				const double Cost = Entry.Cost + State.Grid.SegmentCost(Here, There);
				if (Cost > Limit)
				{
					continue;
				}
				// Two clear nodes can still have a blocker bulging into the line between them: sweep the link itself,
				// so every path the map hands out passes ValidatePath.
				if ((OutMap.NodeCost[Node] < 0.0 || Cost < OutMap.NodeCost[Node] - SimGeo::Epsilon) && OutMap.IsSegmentClear(Here, There))
				{
					OutMap.NodeCost[Node] = Cost;
					OutMap.Parent[Node] = Entry.Node;
					HeapPush(Open, { Cost, Node });
				}
			}
		}
	}

	double ValidatePath(const FSimState& State, const FSimUnit& Mover, const TArray<FSimPos>& Path, double MaxCost, FString& OutError)
	{
		if (Path.Num() == 0)
		{
			OutError = TEXT("empty path");
			return -1.0;
		}

		TArray<FSimPos> Positions;
		TArray<double> Radii;
		CollectBlockers(State, Mover, Positions, Radii);

		double Total = 0.0;
		FSimPos Current = Mover.Position;
		for (const FSimPos& Next : Path)
		{
			if (!SweepClear(State.Grid, Current, Next, Mover.Radius, Positions, Radii))
			{
				OutError = FString::Printf(TEXT("blocked between %s and %s"), *Current.ToString(), *Next.ToString());
				return -1.0;
			}
			Total += State.Grid.SegmentCost(Current, Next);
			Current = Next;
		}

		if (MaxCost >= 0.0 && Total > MaxCost + SimGeo::Epsilon)
		{
			OutError = FString::Printf(TEXT("path costs %.1f m, only %.1f m of movement left"), Total, MaxCost);
			return -1.0;
		}
		if (!CanEndOn(State, Mover, Current))
		{
			OutError = FString::Printf(TEXT("can't end movement at %s"), *Current.ToString());
			return -1.0;
		}
		return Total;
	}

	void TrimToBudget(const FSimState& State, const FSimUnit& Mover, const TArray<FSimPos>& FullPath, double Budget, TArray<FSimPos>& OutPath)
	{
		OutPath.Reset();
		// Whole segments while they fit, then as far along the next one as the budget goes.
		TArray<FSimPos> Kept;
		FSimPos Previous = Mover.Position;
		double Spent = 0.0;
		for (const FSimPos& Waypoint : FullPath)
		{
			const double Cost = StepCost(State, Previous, Waypoint);
			if (Spent + Cost <= Budget + SimGeo::Epsilon)
			{
				Kept.Add(Waypoint);
				Spent += Cost;
				Previous = Waypoint;
				continue;
			}
			const int32 Count = SimGeo::SampleCount(Previous, Waypoint);
			for (int32 Index = Count - 1; Index >= 1; --Index)
			{
				const FSimPos Point = SimGeo::Lerp(Previous, Waypoint, double(Index) / Count);
				if (Spent + StepCost(State, Previous, Point) <= Budget + SimGeo::Epsilon)
				{
					Kept.Add(Point);
					break;
				}
			}
			break;
		}

		// Back off along the kept path until the end is somewhere the mover can stand.
		while (Kept.Num() > 0)
		{
			const FSimPos End = Kept.Last();
			const FSimPos Before = Kept.Num() > 1 ? Kept[Kept.Num() - 2] : Mover.Position;
			const int32 Count = SimGeo::SampleCount(Before, End);
			for (int32 Index = Count; Index >= 1; --Index)
			{
				const FSimPos Point = SimGeo::Lerp(Before, End, double(Index) / Count);
				if (CanEndOn(State, Mover, Point))
				{
					Kept.Last() = Point;
					OutPath = Kept;
					return;
				}
			}
			Kept.Pop();
		}
	}
}
