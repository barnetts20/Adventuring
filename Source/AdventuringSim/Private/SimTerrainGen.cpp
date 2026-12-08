// Adventuring - headless rules core.

#include "SimTerrainGen.h"

#include "SimRng.h"
#include "SimState.h"
#include "SimUnit.h"

namespace
{
	/** Random stream id for terrain, apart from combat and loot. */
	constexpr uint64 TerrainStream = 0x7e77a1;
	/** Spawn areas: this share of the map's width on each side is kept clear of clutter. */
	constexpr double SpawnBand = 0.2;
	/** Large units must be able to cross the map. */
	constexpr double RouteRadius = 0.6;

	// ---- Value noise ----

	double LatticeValue(int32 X, int32 Y, uint32 Salt)
	{
		uint32 Hash = uint32(X) * 0x8da6b343u ^ uint32(Y) * 0xd8163841u ^ Salt * 0xcb1ab31fu;
		Hash ^= Hash >> 13;
		Hash *= 0x5bd1e995u;
		Hash ^= Hash >> 15;
		return (Hash & 0xffffff) / double(0x1000000);
	}

	double SmoothNoise(double X, double Y, uint32 Salt)
	{
		const int32 X0 = FMath::FloorToInt(X);
		const int32 Y0 = FMath::FloorToInt(Y);
		const double TX = X - X0;
		const double TY = Y - Y0;
		const double SX = TX * TX * (3.0 - 2.0 * TX);
		const double SY = TY * TY * (3.0 - 2.0 * TY);
		const double Top = FMath::Lerp(LatticeValue(X0, Y0, Salt), LatticeValue(X0 + 1, Y0, Salt), SX);
		const double Bottom = FMath::Lerp(LatticeValue(X0, Y0 + 1, Salt), LatticeValue(X0 + 1, Y0 + 1, Salt), SX);
		return FMath::Lerp(Top, Bottom, SY);
	}

	/** Three octaves, 0 to 1. */
	double Fbm(double X, double Y, uint32 Salt)
	{
		double Total = 0.0;
		double Amplitude = 1.0;
		double Sum = 0.0;
		double Frequency = 1.0;
		for (int32 Octave = 0; Octave < 3; ++Octave)
		{
			Total += SmoothNoise(X * Frequency, Y * Frequency, Salt + Octave * 101) * Amplitude;
			Sum += Amplitude;
			Amplitude *= 0.5;
			Frequency *= 2.0;
		}
		return Total / Sum;
	}

	/** How many Step-wide cells cover Metres (at least 1). */
	int32 CellsAcross(double Metres, double Step)
	{
		return FMath::Max(1, FMath::CeilToInt(Metres / Step - SimGeo::Epsilon));
	}

	void MakeGround(FSimGrid& Grid, double Hills, double Scale, uint32 Salt)
	{
		Grid.Ground.Init(CellsAcross(Grid.WidthMetres(), SimGeo::TileSize) + 1, CellsAcross(Grid.HeightMetres(), SimGeo::TileSize) + 1, SimGeo::TileSize);
		if (Hills <= 0.0)
		{
			Grid.Ground = FSimHeightfield();
			return;
		}
		double Low = TNumericLimits<double>::Max();
		double High = -TNumericLimits<double>::Max();
		for (int32 Y = 0; Y < Grid.Ground.Height; ++Y)
		{
			for (int32 X = 0; X < Grid.Ground.Width; ++X)
			{
				const double Value = Fbm(X * Scale, Y * Scale, Salt);
				Grid.Ground.Sample(X, Y) = Value;
				Low = FMath::Min(Low, Value);
				High = FMath::Max(High, Value);
			}
		}
		const double Span = FMath::Max(High - Low, SimGeo::Epsilon);
		for (double& Sample : Grid.Ground.Samples)
		{
			// Rounded to the centimetre, so text and replays read cleanly.
			Sample = FMath::RoundToDouble((Sample - Low) / Span * Hills * 100.0) / 100.0;
		}
	}

	/** An irregular polygon round a centre: Count points, each at Radius times a jitter. */
	TArray<FSimPos> Blob(FSimRng& Rng, const FSimPos& Centre, double Radius, int32 Count, double Jitter)
	{
		TArray<FSimPos> Points;
		const double Start = Rng.Uniform(0.0, 360.0);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const double Angle = Start + 360.0 * Index / Count + Rng.Uniform(-0.3, 0.3) * 360.0 / Count;
			Points.Add(Centre + SimGeo::FromAngle(Angle) * (Radius * Rng.Uniform(1.0 - Jitter, 1.0 + Jitter * 0.5)));
		}
		return Points;
	}

	bool InSpawnBand(const FSimGrid& Grid, const FSimPos& Point, double Margin)
	{
		const double Band = Grid.WidthMetres() * SpawnBand;
		return Point.X < Band + Margin || Point.X > Grid.WidthMetres() - Band - Margin;
	}

	/** Clutter keeps clear of the edges, the spawn bands and other clutter (Gap metres between). */
	struct FClutter
	{
		FSimPos Centre;
		double Radius = 0.0;
	};

	bool PlaceFree(const FSimGrid& Grid, const TArray<FClutter>& Placed, const FSimPos& Centre, double Radius, double Gap)
	{
		if (Centre.X - Radius < 1.0 || Centre.Y - Radius < 1.0 || Centre.X + Radius > Grid.WidthMetres() - 1.0
			|| Centre.Y + Radius > Grid.HeightMetres() - 1.0 || InSpawnBand(Grid, Centre, Radius))
		{
			return false;
		}
		for (const FClutter& Other : Placed)
		{
			if (SimGeo::Distance(Other.Centre, Centre) < Other.Radius + Radius + Gap)
			{
				return false;
			}
		}
		return true;
	}

	FSimPos RandomPoint(FSimRng& Rng, const FSimGrid& Grid)
	{
		return FSimPos(Rng.Uniform(1.0, Grid.WidthMetres() - 1.0), Rng.Uniform(1.0, Grid.HeightMetres() - 1.0));
	}

	void AddSolid(FSimGrid& Grid, TArray<FSimPos>&& Points, FName Kind, bool bLow)
	{
		FSimSolid& Solid = Grid.Solids.AddDefaulted_GetRef();
		Solid.Points = MoveTemp(Points);
		Solid.Kind = Kind;
		Solid.bLow = bLow;
	}

	/** A stretch cut out of a wall, as fractions along it. */
	struct FSimGap
	{
		double X = 0.0;
		double Y = 0.0;
	};

	/** Walls along A to B with gaps cut out (Alpha ranges along the edge), each piece low or full. */
	void AddWallWithGaps(FSimGrid& Grid, const FSimPos& A, const FSimPos& B, TArray<FSimGap> Gaps, double Thickness, bool bLow)
	{
		Gaps.Sort([](const FSimGap& L, const FSimGap& R) { return L.X < R.X; });
		double Cursor = 0.0;
		const double Length = SimGeo::Distance(A, B);
		auto Piece = [&Grid, &A, &B, Thickness, bLow, Length](double From, double To)
		{
			if ((To - From) * Length < 0.3)
			{
				return;
			}
			FSimWall& Wall = Grid.Walls.AddDefaulted_GetRef();
			Wall.A = SimGeo::Lerp(A, B, From);
			Wall.B = SimGeo::Lerp(A, B, To);
			Wall.Thickness = Thickness;
			Wall.bLow = bLow;
		};
		for (const FSimGap& Gap : Gaps)
		{
			Piece(Cursor, Gap.X);
			Cursor = FMath::Max(Cursor, Gap.Y);
		}
		Piece(Cursor, 1.0);
	}

	// ---- Wilds ----

	void GenerateWilds(const FSimTerrainParams& Params, FSimRng& Rng, uint32 Salt, FSimGrid& Grid)
	{
		MakeGround(Grid, Params.Hills, 0.14, Salt);

		// Brush and mud: irregular patches round the places a second noise runs high, bigger where it runs higher. The
		// noise is read every 1.5 m and the outlines come from it too, so the generator's dice are left alone.
		struct FMudPeak
		{
			double Value = 0.0;
			int32 X = 0;
			int32 Y = 0;
		};
		TArray<FMudPeak> Peaks;
		const int32 Across = CellsAcross(Grid.WidthMetres(), SimGeo::TileSize);
		const int32 Down = CellsAcross(Grid.HeightMetres(), SimGeo::TileSize);
		for (int32 Y = 0; Y < Down; ++Y)
		{
			for (int32 X = 0; X < Across; ++X)
			{
				const double Value = Fbm(X * 0.22, Y * 0.22, Salt + 7);
				if (Value > 0.66)
				{
					Peaks.Add({ Value, X, Y });
				}
			}
		}
		Peaks.Sort([](const FMudPeak& A, const FMudPeak& B)
		{
			return A.Value != B.Value ? A.Value > B.Value : (A.Y != B.Y ? A.Y < B.Y : A.X < B.X);
		});
		TArray<FSimPos> MudCentres;
		for (const FMudPeak& Peak : Peaks)
		{
			const FSimPos Centre = FSimGrid::MapPoint(Peak.X, Peak.Y);
			if (MudCentres.ContainsByPredicate([&Centre](const FSimPos& Other) { return SimGeo::Distance(Centre, Other) < 2.6; }))
			{
				continue;
			}
			MudCentres.Add(Centre);
			const double Radius = FMath::Clamp(1.1 + (Peak.Value - 0.66) * 14.0, 1.1, 3.0);
			constexpr int32 Sides = 10;
			FSimPatch& Patch = Grid.Patches.AddDefaulted_GetRef();
			for (int32 Side = 0; Side < Sides; ++Side)
			{
				const double Reach = Radius * (0.75 + 0.5 * LatticeValue(Peak.X * 31 + Side, Peak.Y, Salt + 11));
				Patch.Points.Add(Centre + SimGeo::FromAngle(360.0 * Side / Sides) * Reach);
			}
		}
		Grid.MarkGeometryChanged();

		TArray<FClutter> Placed;
		const double Area = Grid.WidthMetres() * Grid.HeightMetres();
		const int32 Boulders = FMath::RoundToInt(Area / 70.0 * Params.Clutter);
		for (int32 Index = 0, Tries = 0; Index < Boulders && Tries < Boulders * 30; ++Tries)
		{
			const double Radius = Rng.Uniform(0.6, 1.8);
			const FSimPos Centre = RandomPoint(Rng, Grid);
			if (PlaceFree(Grid, Placed, Centre, Radius, 1.4))
			{
				Placed.Add({ Centre, Radius });
				AddSolid(Grid, Blob(Rng, Centre, Radius, Rng.RangeInclusive(6, 9), 0.3), TEXT("rock"), false);
				++Index;
			}
		}
		const int32 Trees = FMath::RoundToInt(Area / 45.0 * Params.Clutter);
		for (int32 Index = 0, Tries = 0; Index < Trees && Tries < Trees * 30; ++Tries)
		{
			const double Radius = Rng.Uniform(0.3, 0.45);
			const FSimPos Centre = RandomPoint(Rng, Grid);
			if (PlaceFree(Grid, Placed, Centre, Radius, 1.2))
			{
				Placed.Add({ Centre, Radius });
				AddSolid(Grid, Blob(Rng, Centre, Radius, 8, 0.05), TEXT("tree"), false);
				++Index;
			}
		}

		// Old field walls: low, crooked, broken.
		const int32 FieldWalls = FMath::Max(1, FMath::RoundToInt(Area / 300.0 * Params.Clutter));
		for (int32 Index = 0; Index < FieldWalls; ++Index)
		{
			FSimPos At(Rng.Uniform(Grid.WidthMetres() * 0.3, Grid.WidthMetres() * 0.7), Rng.Uniform(2.0, Grid.HeightMetres() - 2.0));
			double Heading = Rng.Uniform(0.0, 360.0);
			const int32 Pieces = Rng.RangeInclusive(3, 5);
			for (int32 Piece = 0; Piece < Pieces; ++Piece)
			{
				const FSimPos Next = At + SimGeo::FromAngle(Heading) * Rng.Uniform(2.0, 3.5);
				const bool bInside = Next.X > 1.0 && Next.Y > 1.0 && Next.X < Grid.WidthMetres() - 1.0 && Next.Y < Grid.HeightMetres() - 1.0;
				if (!bInside || InSpawnBand(Grid, Next, 0.5))
				{
					break;
				}
				if (Rng.NextUnit() > 0.25)
				{
					FSimWall& Wall = Grid.Walls.AddDefaulted_GetRef();
					Wall.A = At;
					Wall.B = Next;
					Wall.Thickness = 0.4;
					Wall.bLow = true;
				}
				At = Next;
				Heading += Rng.Uniform(-40.0, 40.0);
			}
		}
	}

	// ---- Ruin ----

	void GenerateRuin(const FSimTerrainParams& Params, FSimRng& Rng, uint32 Salt, FSimGrid& Grid)
	{
		MakeGround(Grid, Params.Hills * 0.4, 0.1, Salt);

		TArray<FClutter> Placed;
		const double Area = Grid.WidthMetres() * Grid.HeightMetres();
		const int32 Buildings = FMath::Max(1, FMath::RoundToInt(Area / 170.0 * Params.Clutter));
		for (int32 Index = 0, Tries = 0; Index < Buildings && Tries < Buildings * 40; ++Tries)
		{
			const double HalfW = Rng.Uniform(2.2, 4.0);
			const double HalfH = Rng.Uniform(1.8, 3.0);
			const double Bound = FMath::Sqrt(HalfW * HalfW + HalfH * HalfH);
			const FSimPos Centre = RandomPoint(Rng, Grid);
			if (!PlaceFree(Grid, Placed, Centre, Bound, 1.5))
			{
				continue;
			}
			Placed.Add({ Centre, Bound });
			++Index;

			// Outline in the building's own frame, then turned to any angle. Some lose a corner (an L).
			const FSimPos AxisX = SimGeo::FromAngle(Rng.Uniform(0.0, 180.0));
			const FSimPos AxisY(-AxisX.Y, AxisX.X);
			auto Local = [&Centre, &AxisX, &AxisY](double X, double Y) { return Centre + AxisX * X + AxisY * Y; };
			TArray<FSimPos> Outline;
			if (Rng.NextUnit() < 0.4)
			{
				const double NotchX = HalfW * Rng.Uniform(0.0, 0.5);
				const double NotchY = HalfH * Rng.Uniform(-0.2, 0.3);
				Outline = { Local(-HalfW, -HalfH), Local(HalfW, -HalfH), Local(HalfW, NotchY), Local(NotchX, NotchY), Local(NotchX, HalfH), Local(-HalfW, HalfH) };
			}
			else
			{
				Outline = { Local(-HalfW, -HalfH), Local(HalfW, -HalfH), Local(HalfW, HalfH), Local(-HalfW, HalfH) };
			}

			// One or two doors, and breaches where the walls fell; some stretches are only rubble now.
			const int32 Sides = Outline.Num();
			const int32 Door = Rng.RangeInclusive(0, Sides - 1);
			const int32 SecondDoor = Rng.NextUnit() < 0.5 ? (Door + Sides / 2) % Sides : INDEX_NONE;
			for (int32 Side = 0; Side < Sides; ++Side)
			{
				const FSimPos& A = Outline[Side];
				const FSimPos& B = Outline[(Side + 1) % Sides];
				const double Length = SimGeo::Distance(A, B);
				TArray<FSimGap> Gaps;
				if ((Side == Door || Side == SecondDoor) && Length > 2.2)
				{
					const double Width = 1.4 / Length;
					const double Start = Rng.Uniform(0.15, 0.85 - Width);
					Gaps.Add({ Start, Start + Width });
				}
				else if (Rng.NextUnit() < 0.35 && Length > 2.5)
				{
					const double Width = Rng.Uniform(1.0, 2.2) / Length;
					const double Start = Rng.Uniform(0.1, FMath::Max(0.1, 0.9 - Width));
					Gaps.Add({ Start, Start + Width });
				}
				const bool bRubble = Rng.NextUnit() < 0.2;
				AddWallWithGaps(Grid, A, B, Gaps, bRubble ? 0.45 : 0.3, bRubble);
			}

			// A partition with a doorway in the bigger ones.
			if (HalfW > 3.0 && Outline.Num() == 4)
			{
				const double Split = Rng.Uniform(-0.3, 0.3) * HalfW;
				TArray<FSimGap> Gaps;
				const double Length = 2.0 * HalfH;
				const double Start = Rng.Uniform(0.2, 0.8 - 1.2 / Length);
				Gaps.Add({ Start, Start + 1.2 / Length });
				AddWallWithGaps(Grid, Local(Split, -HalfH), Local(Split, HalfH), Gaps, 0.2, false);
			}
		}

		// Rubble heaps (low) and standing pillars.
		const int32 Rubble = FMath::RoundToInt(Area / 90.0 * Params.Clutter);
		for (int32 Index = 0, Tries = 0; Index < Rubble && Tries < Rubble * 30; ++Tries)
		{
			const double Radius = Rng.Uniform(0.4, 0.9);
			const FSimPos Centre = RandomPoint(Rng, Grid);
			if (PlaceFree(Grid, Placed, Centre, Radius, 1.2))
			{
				Placed.Add({ Centre, Radius });
				const bool bPillar = Rng.NextUnit() < 0.3;
				AddSolid(Grid, bPillar ? Blob(Rng, Centre, 0.35, 4, 0.0) : Blob(Rng, Centre, Radius, 7, 0.35),
					bPillar ? FName(TEXT("pillar")) : FName(TEXT("rubble")), !bPillar);
				++Index;
			}
		}
		const int32 Trees = FMath::RoundToInt(Area / 160.0 * Params.Clutter);
		for (int32 Index = 0, Tries = 0; Index < Trees && Tries < Trees * 30; ++Tries)
		{
			const double Radius = Rng.Uniform(0.3, 0.45);
			const FSimPos Centre = RandomPoint(Rng, Grid);
			if (PlaceFree(Grid, Placed, Centre, Radius, 1.2))
			{
				Placed.Add({ Centre, Radius });
				AddSolid(Grid, Blob(Rng, Centre, Radius, 8, 0.05), TEXT("tree"), false);
				++Index;
			}
		}
	}

	// ---- Cave ----

	void CarveDisc(TArray<uint8>& Cells, int32 CellsW, int32 CellsH, double CX, double CY, double Radius)
	{
		for (int32 Y = FMath::FloorToInt(CY - Radius); Y <= FMath::CeilToInt(CY + Radius); ++Y)
		{
			for (int32 X = FMath::FloorToInt(CX - Radius); X <= FMath::CeilToInt(CX + Radius); ++X)
			{
				if (X >= 2 && Y >= 2 && X < CellsW - 2 && Y < CellsH - 2 && FMath::Square(X + 0.5 - CX) + FMath::Square(Y + 0.5 - CY) <= Radius * Radius)
				{
					Cells[Y * CellsW + X] = 0;
				}
			}
		}
	}

	void GenerateCave(const FSimTerrainParams& Params, FSimRng& Rng, uint32 Salt, FSimGrid& Grid)
	{
		MakeGround(Grid, Params.Hills * 0.5, 0.18, Salt);
		const int32 W = CellsAcross(Grid.WidthMetres(), SimGeo::NavStep);
		const int32 H = CellsAcross(Grid.HeightMetres(), SimGeo::NavStep);
		const double Cell = SimGeo::NavStep;
		TArray<uint8> Cells;
		Cells.Init(1, W * H);
		const double Fill = FMath::Clamp(0.44 + 0.04 * (Params.Clutter - 1.0), 0.3, 0.55);
		for (int32 Y = 2; Y < H - 2; ++Y)
		{
			for (int32 X = 2; X < W - 2; ++X)
			{
				Cells[Y * W + X] = Rng.NextUnit() < Fill ? 1 : 0;
			}
		}

		// The passage: a wandering walk from the west spawn to the east one, and a chamber at each end.
		const FSimPos West = SimTerrainGen::WestAnchor(Grid);
		const FSimPos East = SimTerrainGen::EastAnchor(Grid);
		TArray<FSimPos> Walk;
		{
			FSimPos At(West.X / Cell, West.Y / Cell);
			const FSimPos Goal(East.X / Cell, East.Y / Cell);
			double Heading = 0.0;
			for (int32 Step = 0; Step < W * 8 && SimGeo::Distance(At, Goal) > 1.0; ++Step)
			{
				const double ToGoal = SimGeo::AngleOf(Goal - At);
				double Turn = FMath::Fmod(ToGoal - Heading + 540.0, 360.0) - 180.0;
				Heading += Turn * 0.25 + Rng.Uniform(-35.0, 35.0);
				At = At + SimGeo::FromAngle(Heading);
				At.X = FMath::Clamp(At.X, 4.0, W - 5.0);
				At.Y = FMath::Clamp(At.Y, 4.0, H - 5.0);
				Walk.Add(At);
			}
			Walk.Add(Goal);
		}
		const double ChamberCells = FMath::Min(Grid.HeightMetres() * 0.3, 4.0) / Cell;
		auto Carve = [&](double Radius)
		{
			for (const FSimPos& Point : Walk)
			{
				CarveDisc(Cells, W, H, Point.X, Point.Y, Radius);
			}
			CarveDisc(Cells, W, H, West.X / Cell, West.Y / Cell, ChamberCells);
			CarveDisc(Cells, W, H, East.X / Cell, East.Y / Cell, ChamberCells);
		};
		Carve(3.0);

		// Grow it into rock: a cell turns to rock with 5 or more rock neighbours, opens with 3 or fewer.
		for (int32 Pass = 0; Pass < 4; ++Pass)
		{
			TArray<uint8> Next = Cells;
			for (int32 Y = 1; Y < H - 1; ++Y)
			{
				for (int32 X = 1; X < W - 1; ++X)
				{
					int32 Around = 0;
					for (int32 DY = -1; DY <= 1; ++DY)
					{
						for (int32 DX = -1; DX <= 1; ++DX)
						{
							Around += (DX != 0 || DY != 0) ? Cells[(Y + DY) * W + X + DX] : 0;
						}
					}
					if (X < 2 || Y < 2 || X >= W - 2 || Y >= H - 2)
					{
						continue;
					}
					Next[Y * W + X] = Around >= 5 ? 1 : (Around <= 3 ? 0 : Cells[Y * W + X]);
				}
			}
			Cells = MoveTemp(Next);
		}
		Carve(1.7);

		// Only the open space joined to the west chamber stays open; sealed pockets fill in.
		{
			TArray<uint8> Seen;
			Seen.Init(0, W * H);
			TArray<int32> Open;
			const int32 Start = FMath::FloorToInt(West.Y / Cell) * W + FMath::FloorToInt(West.X / Cell);
			if (Cells.IsValidIndex(Start) && Cells[Start] == 0)
			{
				Open.Add(Start);
				Seen[Start] = 1;
			}
			while (Open.Num() > 0)
			{
				const int32 Index = Open.Pop(EAllowShrinking::No);
				const int32 X = Index % W;
				const int32 Y = Index / W;
				const int32 Next[4] = { Index - 1, Index + 1, Index - W, Index + W };
				const bool bValid[4] = { X > 0, X < W - 1, Y > 0, Y < H - 1 };
				for (int32 Dir = 0; Dir < 4; ++Dir)
				{
					if (bValid[Dir] && !Seen[Next[Dir]] && Cells[Next[Dir]] == 0)
					{
						Seen[Next[Dir]] = 1;
						Open.Add(Next[Dir]);
					}
				}
			}
			for (int32 Index = 0; Index < W * H; ++Index)
			{
				if (!Seen[Index])
				{
					Cells[Index] = 1;
				}
			}
		}

		Grid.Rock = Cells;
		Grid.RockWidth = W;
		Grid.RockHeight = H;

		// The outline: marching squares over cell centres (outside the map counts as rock), so walls follow the rock
		// at 45 degrees where it turns instead of in steps.
		auto RockAt = [&Cells, W, H](int32 X, int32 Y) { return X < 0 || Y < 0 || X >= W || Y >= H || Cells[Y * W + X] != 0; };
		auto Centre = [Cell](double X, double Y) { return FSimPos((X + 0.5) * Cell, (Y + 0.5) * Cell); };
		for (int32 Y = -1; Y < H; ++Y)
		{
			for (int32 X = -1; X < W; ++X)
			{
				// Corners: 0 top-left, 1 top-right, 2 bottom-right, 3 bottom-left.
				const int32 Case = (RockAt(X, Y) ? 1 : 0) | (RockAt(X + 1, Y) ? 2 : 0) | (RockAt(X + 1, Y + 1) ? 4 : 0) | (RockAt(X, Y + 1) ? 8 : 0);
				if (Case == 0 || Case == 15)
				{
					continue;
				}
				const FSimPos Top = Centre(X + 0.5, Y);
				const FSimPos Right = Centre(X + 1, Y + 0.5);
				const FSimPos Bottom = Centre(X + 0.5, Y + 1);
				const FSimPos Left = Centre(X, Y + 0.5);
				auto Edge = [&Grid](const FSimPos& A, const FSimPos& B)
				{
					FSimWall& Wall = Grid.Walls.AddDefaulted_GetRef();
					Wall.A = A;
					Wall.B = B;
					Wall.Thickness = 0.0;
				};
				switch (Case)
				{
				case 1: case 14: Edge(Left, Top); break;
				case 2: case 13: Edge(Top, Right); break;
				case 4: case 11: Edge(Right, Bottom); break;
				case 8: case 7: Edge(Bottom, Left); break;
				case 3: case 12: Edge(Left, Right); break;
				case 6: case 9: Edge(Top, Bottom); break;
				case 5: Edge(Left, Bottom); Edge(Top, Right); break;
				case 10: Edge(Left, Top); Edge(Right, Bottom); break;
				default: break;
				}
			}
		}

		// Join straight runs, so a long flat wall is one segment.
		TArray<FSimWall> Merged;
		for (const FSimWall& Wall : Grid.Walls)
		{
			if (Merged.Num() > 0)
			{
				FSimWall& Last = Merged.Last();
				const FSimPos DirLast = (Last.B - Last.A).Normal();
				const FSimPos Dir = (Wall.B - Wall.A).Normal();
				if (Last.B == Wall.A && FMath::Abs(DirLast.Cross(Dir)) < 1.0e-6 && DirLast.Dot(Dir) > 0.0)
				{
					Last.B = Wall.B;
					continue;
				}
			}
			Merged.Add(Wall);
		}
		Grid.Walls = MoveTemp(Merged);
	}

	void ClearSpawnAreas(FSimGrid& Grid)
	{
		// Difficult ground is fine to stand on; walls, solids and rock in the spawn chambers are not.
		const FSimPos Anchors[2] = { SimTerrainGen::WestAnchor(Grid), SimTerrainGen::EastAnchor(Grid) };
		const double Keep = FMath::Min(Grid.HeightMetres() * 0.3, 4.0);
		Grid.Solids.RemoveAll([&Anchors, Keep](const FSimSolid& Solid)
		{
			for (const FSimPos& Point : Solid.Points)
			{
				if (SimGeo::Distance(Point, Anchors[0]) < Keep || SimGeo::Distance(Point, Anchors[1]) < Keep)
				{
					return true;
				}
			}
			return false;
		});
		Grid.Walls.RemoveAll([&Anchors, Keep](const FSimWall& Wall)
		{
			return Wall.Thickness > 0.0
				&& (SimGeo::DistanceToSegment(Anchors[0], Wall.A, Wall.B) < Keep || SimGeo::DistanceToSegment(Anchors[1], Wall.A, Wall.B) < Keep);
		});
		Grid.MarkGeometryChanged();
	}

	/** Takes clutter off the straight line between the spawns, nearest the middle first, until the sides join. */
	bool EnsureRoute(FSimGrid& Grid)
	{
		const FSimPos West = SimTerrainGen::WestAnchor(Grid);
		const FSimPos East = SimTerrainGen::EastAnchor(Grid);
		for (int32 Attempt = 0; Attempt < 64; ++Attempt)
		{
			if (SimTerrainGen::AreConnected(Grid, West, East, RouteRadius))
			{
				return true;
			}
			const FSimPos Middle = SimGeo::Lerp(West, East, 0.5);
			double Best = TNumericLimits<double>::Max();
			int32 BestSolid = INDEX_NONE;
			int32 BestWall = INDEX_NONE;
			for (int32 Index = 0; Index < Grid.Solids.Num(); ++Index)
			{
				const FSimSolid& Solid = Grid.Solids[Index];
				FSimPos Sum(0.0, 0.0);
				for (const FSimPos& Point : Solid.Points)
				{
					Sum = Sum + Point;
				}
				const FSimPos Centre = Sum / double(FMath::Max(1, Solid.Points.Num()));
				const double Score = SimGeo::DistanceToSegment(Centre, West, East) * 4.0 + SimGeo::Distance(Centre, Middle);
				if (Score < Best)
				{
					Best = Score;
					BestSolid = Index;
					BestWall = INDEX_NONE;
				}
			}
			for (int32 Index = 0; Index < Grid.Walls.Num(); ++Index)
			{
				const FSimWall& Wall = Grid.Walls[Index];
				if (Wall.Thickness <= 0.0)
				{
					continue; // cave outline: the carved passage is what joins a cave
				}
				const FSimPos Centre = SimGeo::Lerp(Wall.A, Wall.B, 0.5);
				const double Score = SimGeo::DistanceToSegment(Centre, West, East) * 4.0 + SimGeo::Distance(Centre, Middle);
				if (Score < Best)
				{
					Best = Score;
					BestWall = Index;
					BestSolid = INDEX_NONE;
				}
			}
			if (BestSolid != INDEX_NONE)
			{
				Grid.Solids.RemoveAt(BestSolid);
			}
			else if (BestWall != INDEX_NONE)
			{
				Grid.Walls.RemoveAt(BestWall);
			}
			else
			{
				return false;
			}
			Grid.MarkGeometryChanged();
		}
		return SimTerrainGen::AreConnected(Grid, West, East, RouteRadius);
	}

	/** Lattice points in a side's spawn area, best first: nearest the middle of the map, then nearest the side's centre line. */
	void SpawnCandidates(const FSimGrid& Grid, bool bWest, TArray<FSimPos>& Out)
	{
		const double Band = Grid.WidthMetres() * SpawnBand;
		const double MidY = Grid.HeightMetres() * 0.5;
		for (double Y = 0.75; Y < Grid.HeightMetres(); Y += SimGeo::NavStep)
		{
			for (double X = 0.75; X < Grid.WidthMetres(); X += SimGeo::NavStep)
			{
				if (bWest ? X <= Band : X >= Grid.WidthMetres() - Band)
				{
					Out.Add(FSimPos(X, Y));
				}
			}
		}
		Out.Sort([bWest, MidY](const FSimPos& A, const FSimPos& B)
		{
			const double ScoreA = FMath::Abs(A.Y - MidY) * 0.55 + (bWest ? -A.X : A.X);
			const double ScoreB = FMath::Abs(B.Y - MidY) * 0.55 + (bWest ? -B.X : B.X);
			if (!FMath::IsNearlyEqual(ScoreA, ScoreB, 1.0e-9))
			{
				return ScoreA < ScoreB;
			}
			return A.Y != B.Y ? A.Y < B.Y : A.X < B.X;
		});
	}
}

namespace SimTerrainGen
{
	bool ParseKind(const FString& Text, ESimTerrainKind& OutKind)
	{
		const FString Trimmed = Text.TrimStartAndEnd();
		if (Trimmed.Equals(TEXT("wilds"), ESearchCase::IgnoreCase)) { OutKind = ESimTerrainKind::Wilds; return true; }
		if (Trimmed.Equals(TEXT("cave"), ESearchCase::IgnoreCase)) { OutKind = ESimTerrainKind::Cave; return true; }
		if (Trimmed.Equals(TEXT("ruin"), ESearchCase::IgnoreCase)) { OutKind = ESimTerrainKind::Ruin; return true; }
		return false;
	}

	const TCHAR* KindName(ESimTerrainKind Kind)
	{
		switch (Kind)
		{
		case ESimTerrainKind::Cave: return TEXT("cave");
		case ESimTerrainKind::Ruin: return TEXT("ruin");
		case ESimTerrainKind::Wilds:
		default: return TEXT("wilds");
		}
	}

	FSimPos WestAnchor(const FSimGrid& Grid)
	{
		return FSimPos(Grid.WidthMetres() * SpawnBand * 0.5, Grid.HeightMetres() * 0.5);
	}

	FSimPos EastAnchor(const FSimGrid& Grid)
	{
		return FSimPos(Grid.WidthMetres() * (1.0 - SpawnBand * 0.5), Grid.HeightMetres() * 0.5);
	}

	bool AreConnected(const FSimGrid& Grid, const FSimPos& A, const FSimPos& B, double Radius)
	{
		const int32 W = CellsAcross(Grid.WidthMetres(), SimGeo::NavStep);
		const int32 H = CellsAcross(Grid.HeightMetres(), SimGeo::NavStep);
		auto Node = [](const FSimPos& Point) { return FIntPoint(FMath::FloorToInt(Point.X / SimGeo::NavStep), FMath::FloorToInt(Point.Y / SimGeo::NavStep)); };
		auto CentreOf = [](int32 X, int32 Y) { return FSimPos((X + 0.5) * SimGeo::NavStep, (Y + 0.5) * SimGeo::NavStep); };
		const FIntPoint Start = Node(A);
		const FIntPoint Goal = Node(B);
		if (Start.X < 0 || Start.Y < 0 || Start.X >= W || Start.Y >= H || Goal.X < 0 || Goal.Y < 0 || Goal.X >= W || Goal.Y >= H)
		{
			return false;
		}
		TArray<uint8> State; // 0 unknown, 1 clear, 2 blocked, 3 reached
		State.Init(0, W * H);
		auto Clear = [&](int32 X, int32 Y)
		{
			uint8& Value = State[Y * W + X];
			if (Value == 0)
			{
				Value = Grid.IsCircleClear(CentreOf(X, Y), Radius) ? 1 : 2;
			}
			return Value != 2;
		};
		if (!Clear(Start.X, Start.Y) || !Clear(Goal.X, Goal.Y))
		{
			return false;
		}
		TArray<FIntPoint> Open;
		Open.Add(Start);
		State[Start.Y * W + Start.X] = 3;
		while (Open.Num() > 0)
		{
			const FIntPoint Here = Open.Pop(EAllowShrinking::No);
			if (Here == Goal)
			{
				return true;
			}
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					const int32 X = Here.X + DX;
					const int32 Y = Here.Y + DY;
					if ((DX == 0 && DY == 0) || X < 0 || Y < 0 || X >= W || Y >= H || State[Y * W + X] == 3)
					{
						continue;
					}
					// Diagonals need both straight neighbours clear, as in pathfinding.
					if (!Clear(X, Y) || (DX != 0 && DY != 0 && (!Clear(Here.X + DX, Here.Y) || !Clear(Here.X, Here.Y + DY))))
					{
						continue;
					}
					// Thin walls between two clear nodes.
					if (!Grid.IsCircleClear(SimGeo::Lerp(CentreOf(Here.X, Here.Y), CentreOf(X, Y), 0.5), Radius))
					{
						continue;
					}
					State[Y * W + X] = 3;
					Open.Add(FIntPoint(X, Y));
				}
			}
		}
		return false;
	}

	bool Generate(const FSimTerrainParams& Params, uint64 Seed, FSimGrid& OutGrid, FString& OutError)
	{
		if (Params.Width < 15.0 - SimGeo::Epsilon || Params.Height < 9.0 - SimGeo::Epsilon)
		{
			OutError = FString::Printf(TEXT("terrain %.1f x %.1f m is too small (at least 15 x 9 m)"), Params.Width, Params.Height);
			return false;
		}
		// A few seeds in turn, in case one can't be joined up (a cave whose passage sealed).
		for (uint64 Attempt = 0; Attempt < 6; ++Attempt)
		{
			FSimRng Rng(Seed + Attempt * 7919, TerrainStream);
			const uint32 Salt = Rng.NextUInt32();
			FSimGrid Grid;
			Grid.Init(Params.Width, Params.Height);
			switch (Params.Kind)
			{
			case ESimTerrainKind::Cave: GenerateCave(Params, Rng, Salt, Grid); break;
			case ESimTerrainKind::Ruin: GenerateRuin(Params, Rng, Salt, Grid); break;
			case ESimTerrainKind::Wilds:
			default: GenerateWilds(Params, Rng, Salt, Grid); break;
			}
			ClearSpawnAreas(Grid);
			if (EnsureRoute(Grid))
			{
				OutGrid = MoveTemp(Grid);
				OutGrid.MarkGeometryChanged();
				return true;
			}
		}
		OutError = FString::Printf(TEXT("couldn't join the two sides of a %s map (seed %llu)"), KindName(Params.Kind), Seed);
		return false;
	}

	bool ApplyToFight(FSimState& OutState, const FSimTerrainParams& Params, uint64 Seed, FString& OutError)
	{
		// Work on a copy, so a failure leaves the fight as it was.
		FSimState State = OutState;
		FSimGrid Grid;
		if (!Generate(Params, Seed, Grid, OutError))
		{
			return false;
		}

		// Front to back on each side: whoever stood nearest the other side's centre goes nearest the middle.
		FSimPos PartyCentre(0.0, 0.0);
		FSimPos OtherCentre(0.0, 0.0);
		int32 PartyCount = 0;
		int32 OtherCount = 0;
		for (const FSimUnit& Unit : State.Units)
		{
			if (!Unit.IsAlive())
			{
				continue;
			}
			if (Unit.Team == ESimTeam::Party)
			{
				PartyCentre = PartyCentre + Unit.Position;
				++PartyCount;
			}
			else
			{
				OtherCentre = OtherCentre + Unit.Position;
				++OtherCount;
			}
		}
		PartyCentre = PartyCount > 0 ? PartyCentre / double(PartyCount) : PartyCentre;
		OtherCentre = OtherCount > 0 ? OtherCentre / double(OtherCount) : OtherCentre;

		TArray<int32> Order[2];
		for (int32 Index = 0; Index < State.Units.Num(); ++Index)
		{
			if (State.Units[Index].IsAlive())
			{
				Order[State.Units[Index].Team == ESimTeam::Party ? 0 : 1].Add(Index);
			}
		}
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const FSimPos Toward = Side == 0 ? OtherCentre : PartyCentre;
			Order[Side].StableSort([&State, &Toward](int32 A, int32 B)
			{
				return SimGeo::Distance(State.Units[A].Position, Toward) < SimGeo::Distance(State.Units[B].Position, Toward);
			});
		}

		State.Grid = MoveTemp(Grid);
		const FSimPos Anchors[2] = { WestAnchor(State.Grid), EastAnchor(State.Grid) };
		TArray<FSimPos> Placed;
		TArray<double> PlacedRadii;
		for (int32 Side = 0; Side < 2; ++Side)
		{
			TArray<FSimPos> Candidates;
			SpawnCandidates(State.Grid, Side == 0, Candidates);
			for (const int32 UnitIndex : Order[Side])
			{
				FSimUnit& Unit = State.Units[UnitIndex];
				bool bDone = false;
				for (const FSimPos& Candidate : Candidates)
				{
					if (!State.Grid.IsCircleClear(Candidate, Unit.Radius + 0.1))
					{
						continue;
					}
					bool bCrowded = false;
					for (int32 Other = 0; Other < Placed.Num() && !bCrowded; ++Other)
					{
						// Room to move between them.
						bCrowded = SimGeo::Gap(Candidate, Unit.Radius, Placed[Other], PlacedRadii[Other]) < 0.7;
					}
					if (bCrowded || !AreConnected(State.Grid, Candidate, Anchors[Side], FMath::Min(Unit.Radius, RouteRadius)))
					{
						continue;
					}
					Unit.Position = Candidate;
					Placed.Add(Candidate);
					PlacedRadii.Add(Unit.Radius);
					bDone = true;
					break;
				}
				if (!bDone)
				{
					OutError = FString::Printf(TEXT("no room for %s on the %s map"), *Unit.Name, KindName(Params.Kind));
					return false;
				}
			}
		}
		// Downed units (attrition) are off the board until revived; put them by their side's anchor if there's room.
		for (FSimUnit& Unit : State.Units)
		{
			if (!Unit.IsAlive())
			{
				Unit.Position = Unit.Team == ESimTeam::Party ? Anchors[0] : Anchors[1];
			}
		}
		State.TerrainChanges.Reset();
		OutState = MoveTemp(State);
		return true;
	}
}
