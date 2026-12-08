// Adventuring - headless rules core.

#include "SimGrid.h"

void FSimGrid::Init(double InSizeX, double InSizeY)
{
	SizeX = FMath::Max(0.0, InSizeX);
	SizeY = FMath::Max(0.0, InSizeY);
	Walls.Reset();
	Solids.Reset();
	Patches.Reset();
	Ground = FSimHeightfield();
	Rock.Reset();
	RockWidth = 0;
	RockHeight = 0;
	MarkGeometryChanged();
}

bool FSimGrid::FromAscii(const TArray<FString>& Rows, FSimGrid& OutGrid, FString& OutError)
{
	if (Rows.Num() == 0 || Rows[0].Len() == 0)
	{
		OutError = TEXT("map is empty");
		return false;
	}

	const int32 Columns = Rows[0].Len();
	const int32 Lines = Rows.Num();
	for (int32 Y = 0; Y < Lines; ++Y)
	{
		const FString& Row = Rows[Y];
		if (Row.Len() != Columns)
		{
			OutError = FString::Printf(TEXT("map row %d is %d wide, expected %d"), Y, Row.Len(), Columns);
			return false;
		}
		for (int32 X = 0; X < Columns; ++X)
		{
			const TCHAR Glyph = Row[X];
			if (Glyph != TEXT('.') && Glyph != TEXT('#') && Glyph != TEXT('c') && Glyph != TEXT('~') && Glyph != TEXT('^'))
			{
				OutError = FString::Printf(TEXT("unknown map glyph '%c' at (%d, %d)"), Glyph, X, Y);
				return false;
			}
		}
	}

	const double Step = SimGeo::TileSize;
	FSimGrid Grid;
	Grid.Init(Columns * Step, Lines * Step);

	// Runs of one character merge into rectangles: as wide as the run goes, then as tall as whole rows allow.
	TArray<bool> Used;
	Used.Init(false, Columns * Lines);
	auto Merge = [&Rows, &Used, Columns, Lines, Step](TCHAR Glyph, TArray<TArray<FSimPos>>& OutBoxes)
	{
		for (int32 Y = 0; Y < Lines; ++Y)
		{
			for (int32 X = 0; X < Columns; ++X)
			{
				if (Rows[Y][X] != Glyph || Used[Y * Columns + X])
				{
					continue;
				}
				int32 EndX = X + 1;
				while (EndX < Columns && Rows[Y][EndX] == Glyph && !Used[Y * Columns + EndX])
				{
					++EndX;
				}
				int32 EndY = Y + 1;
				for (bool bGrow = true; bGrow && EndY < Lines; )
				{
					for (int32 Column = X; Column < EndX; ++Column)
					{
						if (Rows[EndY][Column] != Glyph || Used[EndY * Columns + Column])
						{
							bGrow = false;
							break;
						}
					}
					if (bGrow)
					{
						++EndY;
					}
				}
				for (int32 Line = Y; Line < EndY; ++Line)
				{
					for (int32 Column = X; Column < EndX; ++Column)
					{
						Used[Line * Columns + Column] = true;
					}
				}
				OutBoxes.Add({ FSimPos(X * Step, Y * Step), FSimPos(EndX * Step, Y * Step), FSimPos(EndX * Step, EndY * Step),
					FSimPos(X * Step, EndY * Step) });
			}
		}
	};

	TArray<TArray<FSimPos>> Boxes;
	Merge(TEXT('#'), Boxes);
	for (TArray<FSimPos>& Box : Boxes)
	{
		FSimSolid& Solid = Grid.Solids.AddDefaulted_GetRef();
		Solid.Points = MoveTemp(Box);
		Solid.Kind = FName(TEXT("wall"));
	}
	Boxes.Reset();
	Merge(TEXT('c'), Boxes);
	for (TArray<FSimPos>& Box : Boxes)
	{
		FSimSolid& Solid = Grid.Solids.AddDefaulted_GetRef();
		Solid.Points = MoveTemp(Box);
		Solid.bLow = true;
		Solid.Kind = FName(TEXT("low_wall"));
	}
	Boxes.Reset();
	Merge(TEXT('~'), Boxes);
	for (TArray<FSimPos>& Box : Boxes)
	{
		Grid.Patches.AddDefaulted_GetRef().Points = MoveTemp(Box);
	}

	// High ground: samples every 0.5 m, raised 1.5 m on and around the edge of every ^ square, so the ground slopes
	// up over the half metre outside it.
	bool bHigh = false;
	for (const FString& Row : Rows)
	{
		int32 Found = INDEX_NONE;
		bHigh = bHigh || Row.FindChar(TEXT('^'), Found);
	}
	if (bHigh)
	{
		constexpr int32 PerSquare = 3;
		Grid.Ground.Init(Columns * PerSquare + 1, Lines * PerSquare + 1, Step / PerSquare);
		auto IsHigh = [&Rows, Columns, Lines](int32 X, int32 Y)
		{
			return X >= 0 && Y >= 0 && X < Columns && Y < Lines && Rows[Y][X] == TEXT('^');
		};
		for (int32 SY = 0; SY < Grid.Ground.Height; ++SY)
		{
			for (int32 SX = 0; SX < Grid.Ground.Width; ++SX)
			{
				// The squares whose closed outline holds this sample: one, or two or four on a shared edge or corner.
				const int32 X0 = SX % PerSquare == 0 ? SX / PerSquare - 1 : SX / PerSquare;
				const int32 Y0 = SY % PerSquare == 0 ? SY / PerSquare - 1 : SY / PerSquare;
				const bool bRaised = IsHigh(X0, Y0) || IsHigh(SX / PerSquare, Y0) || IsHigh(X0, SY / PerSquare)
					|| IsHigh(SX / PerSquare, SY / PerSquare);
				Grid.Ground.Sample(SX, SY) = bRaised ? Step : 0.0;
			}
		}
	}

	Grid.MarkGeometryChanged();
	OutGrid = MoveTemp(Grid);
	return true;
}

int32 FSimGrid::RemoveTagged(int32 Tag)
{
	if (Tag == 0)
	{
		return 0;
	}
	const int32 Removed = Walls.RemoveAll([Tag](const FSimWall& Wall) { return Wall.Tag == Tag; })
		+ Solids.RemoveAll([Tag](const FSimSolid& Solid) { return Solid.Tag == Tag; })
		+ Patches.RemoveAll([Tag](const FSimPatch& Patch) { return Patch.Tag == Tag; });
	if (Removed > 0)
	{
		MarkGeometryChanged();
	}
	return Removed;
}

// ---------------------------------------------------------------------------------------------
// Geometry (organic generators, Sam 2026-12-01): wall segments, solid shapes, rock and a heightfield.

void FSimHeightfield::Init(int32 InWidth, int32 InHeight, double InSpacing)
{
	Width = FMath::Max(0, InWidth);
	Height = FMath::Max(0, InHeight);
	Spacing = InSpacing > 0.0 ? InSpacing : 1.5;
	Samples.Reset();
	Samples.SetNumZeroed(Width * Height);
}

double FSimHeightfield::At(const FSimPos& Point) const
{
	if (IsEmpty())
	{
		return 0.0;
	}
	const double FX = FMath::Clamp(Point.X / Spacing, 0.0, double(Width - 1));
	const double FY = FMath::Clamp(Point.Y / Spacing, 0.0, double(Height - 1));
	const int32 X0 = FMath::Min(FMath::FloorToInt(FX), Width - 2);
	const int32 Y0 = FMath::Min(FMath::FloorToInt(FY), Height - 2);
	const double TX = FX - X0;
	const double TY = FY - Y0;
	const double Top = Sample(X0, Y0) * (1.0 - TX) + Sample(X0 + 1, Y0) * TX;
	const double Bottom = Sample(X0, Y0 + 1) * (1.0 - TX) + Sample(X0 + 1, Y0 + 1) * TX;
	return Top * (1.0 - TY) + Bottom * TY;
}

FIntPoint FSimGrid::BucketOf(const FSimPos& Point) const
{
	return FIntPoint(FMath::Clamp(FMath::FloorToInt(Point.X / BucketSize), 0, FMath::Max(0, BucketsX - 1)),
		FMath::Clamp(FMath::FloorToInt(Point.Y / BucketSize), 0, FMath::Max(0, BucketsY - 1)));
}

void FSimGrid::BuildIndex() const
{
	bIndexBuilt = true;
	Edges.Reset();
	BucketsX = SizeX > 0.0 ? FMath::Max(1, FMath::CeilToInt(SizeX / BucketSize - SimGeo::Epsilon)) : 0;
	BucketsY = SizeY > 0.0 ? FMath::Max(1, FMath::CeilToInt(SizeY / BucketSize - SimGeo::Epsilon)) : 0;
	const int32 BucketCount = BucketsX * BucketsY;
	EdgeBuckets.Reset();
	EdgeBuckets.SetNum(BucketCount);
	SolidBuckets.Reset();
	SolidBuckets.SetNum(BucketCount);
	PatchBuckets.Reset();
	PatchBuckets.SetNum(BucketCount);
	EdgeStamps.Reset();
	Stamp = 0;
	if (BucketCount == 0)
	{
		return;
	}

	auto BoxOfPoints = [](const TArray<FSimPos>& Points, FSimPos& OutMin, FSimPos& OutMax)
	{
		OutMin = Points[0];
		OutMax = Points[0];
		for (const FSimPos& Point : Points)
		{
			OutMin = FSimPos(FMath::Min(OutMin.X, Point.X), FMath::Min(OutMin.Y, Point.Y));
			OutMax = FSimPos(FMath::Max(OutMax.X, Point.X), FMath::Max(OutMax.Y, Point.Y));
		}
	};
	auto AddToBox = [this](TArray<TArray<int32>>& Buckets, const FSimPos& Min, const FSimPos& Max, int32 Index)
	{
		const FIntPoint Low = BucketOf(Min);
		const FIntPoint High = BucketOf(Max);
		for (int32 Y = Low.Y; Y <= High.Y; ++Y)
		{
			for (int32 X = Low.X; X <= High.X; ++X)
			{
				Buckets[Y * BucketsX + X].Add(Index);
			}
		}
	};
	auto AddEdge = [this](const FSimPos& A, const FSimPos& B, double HalfThickness, bool bLow)
	{
		const int32 Index = Edges.Add({ A, B, HalfThickness, bLow });
		const FIntPoint Low = BucketOf(FSimPos(FMath::Min(A.X, B.X) - HalfThickness, FMath::Min(A.Y, B.Y) - HalfThickness));
		const FIntPoint High = BucketOf(FSimPos(FMath::Max(A.X, B.X) + HalfThickness, FMath::Max(A.Y, B.Y) + HalfThickness));
		for (int32 Y = Low.Y; Y <= High.Y; ++Y)
		{
			for (int32 X = Low.X; X <= High.X; ++X)
			{
				// Only buckets the (thickened) segment really touches.
				const FSimPos Centre((X + 0.5) * BucketSize, (Y + 0.5) * BucketSize);
				if (SimGeo::DistanceToSegment(Centre, A, B) <= HalfThickness + BucketSize * 0.7072)
				{
					EdgeBuckets[Y * BucketsX + X].Add(Index);
				}
			}
		}
	};

	for (const FSimWall& Wall : Walls)
	{
		AddEdge(Wall.A, Wall.B, FMath::Max(0.0, Wall.Thickness) * 0.5, Wall.bLow);
	}
	for (int32 SolidIndex = 0; SolidIndex < Solids.Num(); ++SolidIndex)
	{
		const FSimSolid& Solid = Solids[SolidIndex];
		const int32 Count = Solid.Points.Num();
		if (Count < 3)
		{
			continue;
		}
		for (int32 Index = 0; Index < Count; ++Index)
		{
			AddEdge(Solid.Points[Index], Solid.Points[(Index + 1) % Count], 0.0, Solid.bLow);
		}
		FSimPos Min;
		FSimPos Max;
		BoxOfPoints(Solid.Points, Min, Max);
		AddToBox(SolidBuckets, Min, Max, SolidIndex);
	}
	for (int32 PatchIndex = 0; PatchIndex < Patches.Num(); ++PatchIndex)
	{
		if (Patches[PatchIndex].Points.Num() < 3)
		{
			continue;
		}
		FSimPos Min;
		FSimPos Max;
		BoxOfPoints(Patches[PatchIndex].Points, Min, Max);
		AddToBox(PatchBuckets, Min, Max, PatchIndex);
	}
	EdgeStamps.Init(0, Edges.Num());
}

template <typename FunctorType>
void FSimGrid::ForEdgesInBox(double MinX, double MinY, double MaxX, double MaxY, FunctorType&& Visit) const
{
	if (!bIndexBuilt)
	{
		BuildIndex();
	}
	if (Edges.Num() == 0 || BucketsX == 0 || BucketsY == 0)
	{
		return;
	}
	if (++Stamp == 0)
	{
		EdgeStamps.Init(0, Edges.Num());
		Stamp = 1;
	}
	const FIntPoint Low = BucketOf(FSimPos(MinX, MinY));
	const FIntPoint High = BucketOf(FSimPos(MaxX, MaxY));
	for (int32 Y = Low.Y; Y <= High.Y; ++Y)
	{
		for (int32 X = Low.X; X <= High.X; ++X)
		{
			for (const int32 Index : EdgeBuckets[Y * BucketsX + X])
			{
				if (EdgeStamps[Index] != Stamp)
				{
					EdgeStamps[Index] = Stamp;
					if (Visit(Index))
					{
						return;
					}
				}
			}
		}
	}
}

template <typename FunctorType>
void FSimGrid::ForBucketsAlong(const FSimPos& From, const FSimPos& To, FunctorType&& Visit) const
{
	if (!bIndexBuilt)
	{
		BuildIndex();
	}
	if (BucketsX == 0 || BucketsY == 0)
	{
		return;
	}
	// Walk the buckets the segment passes through (Amanatides and Woo).
	int32 X = FMath::FloorToInt(From.X / BucketSize);
	int32 Y = FMath::FloorToInt(From.Y / BucketSize);
	const int32 EndX = FMath::FloorToInt(To.X / BucketSize);
	const int32 EndY = FMath::FloorToInt(To.Y / BucketSize);
	const double DX = To.X - From.X;
	const double DY = To.Y - From.Y;
	const int32 StepX = DX > 0.0 ? 1 : -1;
	const int32 StepY = DY > 0.0 ? 1 : -1;
	const double Huge = TNumericLimits<double>::Max();
	const double DeltaX = FMath::Abs(DX) > SimGeo::Epsilon ? BucketSize / FMath::Abs(DX) : Huge;
	const double DeltaY = FMath::Abs(DY) > SimGeo::Epsilon ? BucketSize / FMath::Abs(DY) : Huge;
	double MaxX = FMath::Abs(DX) > SimGeo::Epsilon ? ((StepX > 0 ? (X + 1) * BucketSize : X * BucketSize) - From.X) / DX : Huge;
	double MaxY = FMath::Abs(DY) > SimGeo::Epsilon ? ((StepY > 0 ? (Y + 1) * BucketSize : Y * BucketSize) - From.Y) / DY : Huge;
	const int32 Limit = FMath::Abs(EndX - X) + FMath::Abs(EndY - Y) + 1;
	for (int32 Steps = 0; Steps < Limit; ++Steps)
	{
		if (X >= 0 && Y >= 0 && X < BucketsX && Y < BucketsY && Visit(Y * BucketsX + X))
		{
			return;
		}
		if (X == EndX && Y == EndY)
		{
			break;
		}
		if (MaxX < MaxY)
		{
			MaxX += DeltaX;
			X += StepX;
		}
		else
		{
			MaxY += DeltaY;
			Y += StepY;
		}
	}
}

template <typename FunctorType>
void FSimGrid::ForEdgesAlong(const FSimPos& From, const FSimPos& To, FunctorType&& Visit) const
{
	if (!bIndexBuilt)
	{
		BuildIndex();
	}
	if (Edges.Num() == 0)
	{
		return;
	}
	if (++Stamp == 0)
	{
		EdgeStamps.Init(0, Edges.Num());
		Stamp = 1;
	}
	ForBucketsAlong(From, To, [this, &Visit](int32 Bucket)
	{
		for (const int32 Index : EdgeBuckets[Bucket])
		{
			if (EdgeStamps[Index] != Stamp)
			{
				EdgeStamps[Index] = Stamp;
				if (Visit(Index))
				{
					return true;
				}
			}
		}
		return false;
	});
}

bool FSimGrid::IsInsideSolid(const FSimPos& Point, bool bLowToo) const
{
	if (!bIndexBuilt)
	{
		BuildIndex();
	}
	if (IsRockAt(Point))
	{
		return true;
	}
	if (Solids.Num() == 0 || !IsInBounds(Point) || BucketsX == 0 || BucketsY == 0)
	{
		return false;
	}
	const FIntPoint Bucket = BucketOf(Point);
	for (const int32 Index : SolidBuckets[Bucket.Y * BucketsX + Bucket.X])
	{
		const FSimSolid& Solid = Solids[Index];
		if ((bLowToo || !Solid.bLow) && SimGeo::PointInPolygon(Point, Solid.Points))
		{
			return true;
		}
	}
	return false;
}

bool FSimGrid::IsRockAt(const FSimPos& Point) const
{
	if (Rock.Num() == 0)
	{
		return false;
	}
	const int32 X = FMath::FloorToInt(Point.X / SimGeo::NavStep);
	const int32 Y = FMath::FloorToInt(Point.Y / SimGeo::NavStep);
	if (X < 0 || Y < 0 || X >= RockWidth || Y >= RockHeight)
	{
		return false;
	}
	return Rock[Y * RockWidth + X] != 0;
}

int32 FSimGrid::BlockAt(const FSimPos& Point, double Radius) const
{
	if (!HasGeometry())
	{
		return 0;
	}
	if (IsInsideSolid(Point, false))
	{
		return 2;
	}
	int32 Worst = IsInsideSolid(Point, true) ? 1 : 0;
	ForEdgesInBox(Point.X - Radius - 0.5, Point.Y - Radius - 0.5, Point.X + Radius + 0.5, Point.Y + Radius + 0.5,
		[this, &Point, Radius, &Worst](int32 Index)
		{
			const FEdge& Edge = Edges[Index];
			if (SimGeo::DistanceToSegment(Point, Edge.A, Edge.B) < Radius + Edge.HalfThickness)
			{
				Worst = FMath::Max(Worst, Edge.bLow ? 1 : 2);
			}
			return Worst == 2;
		});
	return Worst;
}

double FSimGrid::MoveMultiplierAt(const FSimPos& Point) const
{
	if (Patches.Num() == 0)
	{
		return 1.0;
	}
	if (!bIndexBuilt)
	{
		BuildIndex();
	}
	if (BucketsX == 0 || BucketsY == 0)
	{
		return 1.0;
	}
	double Worst = 1.0;
	const FIntPoint Bucket = BucketOf(Point);
	for (const int32 Index : PatchBuckets[Bucket.Y * BucketsX + Bucket.X])
	{
		const FSimPatch& Patch = Patches[Index];
		if (Patch.MoveMultiplier > Worst && SimGeo::PointInPolygon(Point, Patch.Points))
		{
			Worst = Patch.MoveMultiplier;
		}
	}
	return Worst;
}

bool FSimGrid::IsCircleClear(const FSimPos& Point, double Radius) const
{
	const double Slack = SimGeo::Epsilon;
	if (Point.X - Radius < -Slack || Point.Y - Radius < -Slack || Point.X + Radius > SizeX + Slack
		|| Point.Y + Radius > SizeY + Slack)
	{
		return false;
	}
	if (!HasGeometry())
	{
		return true;
	}
	if (IsInsideSolid(Point, true))
	{
		return false;
	}
	bool bHit = false;
	ForEdgesInBox(Point.X - Radius - 0.5, Point.Y - Radius - 0.5, Point.X + Radius + 0.5, Point.Y + Radius + 0.5,
		[this, &Point, Radius, &bHit](int32 Index)
		{
			const FEdge& Edge = Edges[Index];
			if (SimGeo::DistanceToSegment(Point, Edge.A, Edge.B) < Radius + Edge.HalfThickness - SimGeo::Epsilon)
			{
				bHit = true;
			}
			return bHit;
		});
	return !bHit;
}

bool FSimGrid::HasSightLine(const FSimPos& From, const FSimPos& To) const
{
	if (HasGeometry())
	{
		bool bBlocked = false;
		ForEdgesAlong(From, To, [this, &From, &To, &bBlocked](int32 Index)
		{
			const FEdge& Edge = Edges[Index];
			double Alpha = 0.0;
			if (!Edge.bLow && SimGeo::SegmentsIntersect(From, To, Edge.A, Edge.B, Alpha))
			{
				bBlocked = true;
			}
			return bBlocked;
		});
		if (bBlocked)
		{
			return false;
		}
	}
	if (!Ground.IsEmpty())
	{
		// Rising ground between two pairs of eyes.
		const double FromEye = HeightAt(From) + SimGeo::EyeHeight;
		const double ToEye = HeightAt(To) + SimGeo::EyeHeight;
		const double Length = SimGeo::Distance(From, To);
		const int32 Count = FMath::Max(1, FMath::CeilToInt(Length / SimGeo::NavStep));
		for (int32 Index = 1; Index < Count; ++Index)
		{
			const double Alpha = double(Index) / Count;
			if (HeightAt(SimGeo::Lerp(From, To, Alpha)) > FromEye + (ToEye - FromEye) * Alpha)
			{
				return false;
			}
		}
	}
	return true;
}

bool FSimGrid::HasCoverAlong(const FSimPos& From, const FSimPos& To) const
{
	if (!HasGeometry())
	{
		return false;
	}
	bool bCover = false;
	ForEdgesAlong(From, To, [this, &From, &To, &bCover](int32 Index)
	{
		const FEdge& Edge = Edges[Index];
		double Alpha = 0.0;
		if (Edge.bLow && SimGeo::SegmentsIntersect(From, To, Edge.A, Edge.B, Alpha)
			&& SimGeo::Distance(SimGeo::Lerp(From, To, Alpha), To) <= SimGeo::CoverReach)
		{
			bCover = true;
		}
		return bCover;
	});
	return bCover;
}

double FSimGrid::SegmentCost(const FSimPos& A, const FSimPos& B) const
{
	const double Length = SimGeo::Distance(A, B);
	if (Length < SimGeo::Epsilon)
	{
		return 0.0;
	}
	double Total = Length;
	if (Patches.Num() > 0)
	{
		// The patches the segment may cross; then cut it where it crosses their outlines and price each piece by the
		// ground at its middle.
		TArray<int32, TInlineAllocator<8>> Near;
		ForBucketsAlong(A, B, [this, &Near](int32 Bucket)
		{
			for (const int32 Index : PatchBuckets[Bucket])
			{
				Near.AddUnique(Index);
			}
			return false;
		});
		if (Near.Num() > 0)
		{
			TArray<double, TInlineAllocator<16>> Cuts;
			Cuts.Add(0.0);
			Cuts.Add(1.0);
			for (const int32 Index : Near)
			{
				const TArray<FSimPos>& Points = Patches[Index].Points;
				for (int32 Corner = 0; Corner < Points.Num(); ++Corner)
				{
					double Alpha = 0.0;
					if (SimGeo::SegmentsIntersect(A, B, Points[Corner], Points[(Corner + 1) % Points.Num()], Alpha))
					{
						Cuts.Add(FMath::Clamp(Alpha, 0.0, 1.0));
					}
				}
			}
			Cuts.Sort();
			Total = 0.0;
			for (int32 Index = 1; Index < Cuts.Num(); ++Index)
			{
				const double Span = Cuts[Index] - Cuts[Index - 1];
				if (Span <= 0.0)
				{
					continue;
				}
				const FSimPos Middle = SimGeo::Lerp(A, B, (Cuts[Index] + Cuts[Index - 1]) * 0.5);
				double Multiplier = 1.0;
				for (const int32 PatchIndex : Near)
				{
					const FSimPatch& Patch = Patches[PatchIndex];
					if (Patch.MoveMultiplier > Multiplier && SimGeo::PointInPolygon(Middle, Patch.Points))
					{
						Multiplier = Patch.MoveMultiplier;
					}
				}
				Total += Span * Length * Multiplier;
			}
		}
	}
	if (!Ground.IsEmpty())
	{
		// Climbing costs extra, in short pieces so a hump in the middle of a segment still counts.
		const int32 Count = FMath::Max(1, FMath::CeilToInt(Length / SimGeo::NavStep));
		double Previous = Ground.At(A);
		for (int32 Index = 1; Index <= Count; ++Index)
		{
			const double Next = Ground.At(SimGeo::Lerp(A, B, double(Index) / Count));
			Total += SimGeo::ClimbCost * FMath::Max(0.0, Next - Previous);
			Previous = Next;
		}
	}
	return Total;
}
