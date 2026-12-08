// Adventuring - headless rules core.

#include "SimZoneLayout.h"
#include "Algo/Reverse.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SimArea.h"
#include "SimRng.h"
#include "SimWorld.h"

namespace
{
	using FZoneJsonArray = TArray<TSharedPtr<FJsonValue>>;

	/** The layout's own random stream off the area seed. */
	constexpr uint64 ZoneLayoutStream = 31;

	const FIntPoint ZoneDirs4[4] = { FIntPoint(1, 0), FIntPoint(0, 1), FIntPoint(-1, 0), FIntPoint(0, -1) };
	const FIntPoint ZoneDirs8[8] = { FIntPoint(1, 0), FIntPoint(0, 1), FIntPoint(-1, 0), FIntPoint(0, -1),
		FIntPoint(1, 1), FIntPoint(-1, 1), FIntPoint(-1, -1), FIntPoint(1, -1) };

	/** A surface cell as a level cell, and back. */
	FIntVector ZoneV(const FIntPoint& P, int32 Level = 0)
	{
		return FIntVector(P.X, P.Y, Level);
	}

	FIntPoint ZoneP(const FIntVector& P)
	{
		return FIntPoint(P.X, P.Y);
	}

	FString ZoneString(const FJsonObject& Obj, const TCHAR* Field)
	{
		FString Out;
		Obj.TryGetStringField(Field, Out);
		return Out;
	}

	int32 ZoneInt(const FJsonObject& Obj, const TCHAR* Field, int32 Default)
	{
		int32 Out = Default;
		Obj.TryGetNumberField(Field, Out);
		return Out;
	}

	bool ZoneBool(const FJsonObject& Obj, const TCHAR* Field, bool bDefault)
	{
		bool bOut = bDefault;
		Obj.TryGetBoolField(Field, bOut);
		return bOut;
	}

	TSharedPtr<FJsonObject> ZoneAsObject(const TSharedPtr<FJsonValue>& Value)
	{
		const TSharedPtr<FJsonObject>* Out = nullptr;
		return Value.IsValid() && Value->TryGetObject(Out) && Out ? *Out : TSharedPtr<FJsonObject>();
	}

	TSharedPtr<FJsonObject> ZoneObject(const FJsonObject& Obj, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Out = nullptr;
		return Obj.TryGetObjectField(Field, Out) && Out ? *Out : TSharedPtr<FJsonObject>();
	}

	TArray<FString> ZoneStrings(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FString> Out;
		const FZoneJsonArray* Values = nullptr;
		if (Obj.TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				FString Text;
				if (Value.IsValid() && Value->TryGetString(Text))
				{
					Out.Add(Text);
				}
			}
		}
		return Out;
	}

	TArray<FName> ZoneNames(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FName> Out;
		for (const FString& Text : ZoneStrings(Obj, Field))
		{
			Out.Add(FName(*Text));
		}
		return Out;
	}

	/** buildings.json "streets" settings into a kind or a quarter (the same fields): those given, the rest as they were. */
	template <typename TDef>
	void ZoneParseStreets(const FJsonObject& Streets, TDef& Def)
	{
		Def.Block = FMath::Clamp(ZoneInt(Streets, TEXT("block"), Def.Block), 8, 64);
		Def.Lanes = FMath::Clamp(ZoneInt(Streets, TEXT("lanes"), Def.Lanes), 0, 4);
		Def.Branch = FMath::Clamp(ZoneInt(Streets, TEXT("branch"), Def.Branch), 0, 100);
		Streets.TryGetNumberField(TEXT("bend"), Def.Bend);
		Def.Bend = FMath::Clamp(Def.Bend, 0.0, 45.0);
		const FZoneJsonArray* Pair = nullptr;
		if (Streets.TryGetArrayField(TEXT("gap"), Pair) && Pair->Num() == 2 && (*Pair)[0].IsValid() && (*Pair)[1].IsValid())
		{
			Def.Gap.X = FMath::Clamp(FMath::RoundToInt((*Pair)[0]->AsNumber()), 0, 8);
			Def.Gap.Y = FMath::Clamp(FMath::RoundToInt((*Pair)[1]->AsNumber()), Def.Gap.X, 8);
		}
		if (Streets.TryGetArrayField(TEXT("setback"), Pair) && Pair->Num() == 2 && (*Pair)[0].IsValid() && (*Pair)[1].IsValid())
		{
			Def.SetbackMin = FMath::Clamp((*Pair)[0]->AsNumber(), 0.0, 6.0);
			Def.SetbackMax = FMath::Clamp((*Pair)[1]->AsNumber(), Def.SetbackMin, 6.0);
		}
	}

	/** Blueprint cell (bx, by) of a Width x Height blueprint turned Rotation quarter turns clockwise. Works for points just outside too. */
	FIntPoint ZoneRotate(int32 X, int32 Y, int32 Rotation, int32 Width, int32 Height)
	{
		switch (Rotation & 3)
		{
		case 1:
			return FIntPoint(Height - 1 - Y, X);
		case 2:
			return FIntPoint(Width - 1 - X, Height - 1 - Y);
		case 3:
			return FIntPoint(Y, Width - 1 - X);
		default:
			return FIntPoint(X, Y);
		}
	}

	/** The way the blueprint's bottom (its front) faces after Rotation. */
	FIntPoint ZoneFrontDir(int32 Rotation)
	{
		switch (Rotation & 3)
		{
		case 1:
			return FIntPoint(-1, 0);
		case 2:
			return FIntPoint(0, -1);
		case 3:
			return FIntPoint(1, 0);
		default:
			return FIntPoint(0, 1);
		}
	}

	/**
	 * Parses one floor's rows into Out (Cells, Width, Height, Front). Level 0 is the ground: outside cells are ground or
	 * paving, inside the walls is roofed floor. Other levels are all under a roof (or under the earth): '.' is floor,
	 * ' ' is not part of that floor.
	 */
	bool ZoneParseBlueprint(const TArray<FString>& Rows, const TMap<int32, int32>& PropSymbols, bool bPaved, int32 Level, const FString& Where,
		FSimBlueprint& Out, TArray<FString>& OutErrors)
	{
		Out = FSimBlueprint();
		if (Rows.Num() == 0 || Rows[0].Len() == 0)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: an empty blueprint"), *Where));
			return false;
		}
		Out.Width = Rows[0].Len();
		Out.Height = Rows.Num();
		Out.Cells.SetNum(Out.Width * Out.Height);
		bool bOk = true;
		for (int32 Y = 0; Y < Out.Height; ++Y)
		{
			if (Rows[Y].Len() != Out.Width)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: row %d is %d wide, not %d"), *Where, Y, Rows[Y].Len(), Out.Width));
				return false;
			}
			for (int32 X = 0; X < Out.Width; ++X)
			{
				const TCHAR Char = Rows[Y][X];
				FSimBlueprintCell& Cell = Out.Cells[Y * Out.Width + X];
				Cell.bInLot = Char != TEXT(' ');
				if (Char >= TEXT('1') && Char <= TEXT('9'))
				{
					Cell.Spot = Char - TEXT('0');
					continue;
				}
				if (const int32* Prop = PropSymbols.Find(static_cast<int32>(Char)))
				{
					Cell.Prop = *Prop;
					continue;
				}
				switch (Char)
				{
				case TEXT(' '):
				case TEXT('.'):
				case TEXT(','):
					break;
				case TEXT('#'):
					Cell.Cell = ESimZoneCell::Wall;
					break;
				case TEXT('_'):
					Cell.Cell = ESimZoneCell::Road;
					break;
				case TEXT('D'):
				case TEXT('d'):
					Cell.Cell = ESimZoneCell::Door;
					Cell.bFront = Char == TEXT('D') && Y == Out.Height - 1;
					break;
				case TEXT('E'):
					Cell.bFront = Y == Out.Height - 1;
					break;
				case TEXT('='):
					Cell.Cell = ESimZoneCell::Fence;
					break;
				case TEXT('~'):
					Cell.Cell = ESimZoneCell::Water;
					break;
				case TEXT('T'):
					Cell.Cell = ESimZoneCell::Tree;
					break;
				case TEXT('R'):
					Cell.Cell = ESimZoneCell::Rock;
					break;
				case TEXT('*'):
					Cell.Cell = ESimZoneCell::Rubble;
					break;
				case TEXT('>'):
					Cell.Cell = ESimZoneCell::Stairs;
					break;
				case TEXT('S'):
					Cell.bSecret = true;
					break;
				case TEXT('^'):
				case TEXT('V'):
					Cell.Cell = Char == TEXT('^') ? ESimZoneCell::StairsUp : ESimZoneCell::StairsDown;
					Cell.bLink = Char == TEXT('^');
					Cell.Link = ESimZoneLinkKind::Stairs;
					Cell.bUp = true;
					break;
				case TEXT('H'):
					Cell.Cell = ESimZoneCell::Ladder;
					Cell.bLink = true;
					Cell.Link = ESimZoneLinkKind::Ladder;
					Cell.bUp = true;
					break;
				case TEXT('%'):
					Cell.Cell = ESimZoneCell::Hatch;
					Cell.bLink = true;
					Cell.Link = ESimZoneLinkKind::Trapdoor;
					break;
				case TEXT('U'):
					Cell.Cell = ESimZoneCell::Hole;
					Cell.bLink = true;
					Cell.Link = ESimZoneLinkKind::Sinkhole;
					break;
				case TEXT('$'):
					Cell.Cell = ESimZoneCell::SecretDoor;
					Cell.bLink = true;
					Cell.Link = ESimZoneLinkKind::SecretDoor;
					break;
				default:
					OutErrors.Add(FString::Printf(TEXT("%s: unknown blueprint character '%c'"), *Where, Char));
					bOk = false;
					break;
				}
			}
		}
		// Outside is everything the edge reaches without crossing a wall or door; the rest is under the roof.
		TArray<bool> Outside;
		Outside.Init(false, Out.Cells.Num());
		TArray<FIntPoint> Open;
		const auto Blocks = [&Out](int32 X, int32 Y)
		{
			const ESimZoneCell Kind = Out.At(X, Y).Cell;
			return Kind == ESimZoneCell::Wall || Kind == ESimZoneCell::Door || Kind == ESimZoneCell::SecretDoor;
		};
		for (int32 Y = 0; Y < Out.Height; ++Y)
		{
			for (int32 X = 0; X < Out.Width; ++X)
			{
				const bool bEdge = X == 0 || Y == 0 || X == Out.Width - 1 || Y == Out.Height - 1;
				if (bEdge && !Blocks(X, Y))
				{
					Outside[Y * Out.Width + X] = true;
					Open.Add(FIntPoint(X, Y));
				}
			}
		}
		while (Open.Num() > 0)
		{
			const FIntPoint P = Open.Pop();
			for (const FIntPoint& Dir : ZoneDirs4)
			{
				const FIntPoint N = P + Dir;
				if (N.X >= 0 && N.Y >= 0 && N.X < Out.Width && N.Y < Out.Height && !Outside[N.Y * Out.Width + N.X] && !Blocks(N.X, N.Y))
				{
					Outside[N.Y * Out.Width + N.X] = true;
					Open.Add(N);
				}
			}
		}
		for (int32 Index = 0; Index < Out.Cells.Num(); ++Index)
		{
			FSimBlueprintCell& Cell = Out.Cells[Index];
			const bool bWallish = Cell.Cell == ESimZoneCell::Wall || Cell.Cell == ESimZoneCell::Door || Cell.Cell == ESimZoneCell::SecretDoor;
			if (Level != 0)
			{
				// Off the ground everything that is there is indoors (or underground).
				Cell.bInterior = Cell.bInLot && !bWallish;
				Cell.Cell = Cell.bInLot ? (Cell.Cell == ESimZoneCell::Ground ? ESimZoneCell::Floor : Cell.Cell) : ESimZoneCell::Void;
				Cell.bFront = false;
				continue;
			}
			Cell.bInterior = !Outside[Index] && !bWallish;
			if (Cell.Cell == ESimZoneCell::Ground)
			{
				Cell.Cell = Cell.bInterior ? ESimZoneCell::Floor : (bPaved ? ESimZoneCell::Road : ESimZoneCell::Ground);
			}
			if (Cell.bFront && Out.Front.X == INDEX_NONE)
			{
				Out.Front = FIntPoint(Index % Out.Width, Index / Out.Width);
			}
		}
		return bOk;
	}

	bool ZoneParseAnchor(const FString& Text, ESimLotAnchor& Out)
	{
		if (Text.IsEmpty() || Text == TEXT("road"))
		{
			Out = ESimLotAnchor::Road;
		}
		else if (Text == TEXT("open"))
		{
			Out = ESimLotAnchor::Open;
		}
		else if (Text == TEXT("entry"))
		{
			Out = ESimLotAnchor::Entry;
		}
		else if (Text == TEXT("center"))
		{
			Out = ESimLotAnchor::Center;
		}
		else
		{
			return false;
		}
		return true;
	}

	bool ZoneParseFiller(const FString& Text, ESimZoneCell& Out)
	{
		if (Text == TEXT("T"))
		{
			Out = ESimZoneCell::Tree;
		}
		else if (Text == TEXT("R"))
		{
			Out = ESimZoneCell::Rock;
		}
		else if (Text == TEXT("#"))
		{
			Out = ESimZoneCell::Wall;
		}
		else if (Text == TEXT("="))
		{
			Out = ESimZoneCell::Fence;
		}
		else
		{
			return false;
		}
		return true;
	}

	bool ZoneIsOpen(ESimZoneCell Cell)
	{
		switch (Cell)
		{
		case ESimZoneCell::Ground:
		case ESimZoneCell::Road:
		case ESimZoneCell::Path:
		case ESimZoneCell::Floor:
		case ESimZoneCell::Door:
		case ESimZoneCell::Rubble:
		case ESimZoneCell::Stairs:
		case ESimZoneCell::StairsUp:
		case ESimZoneCell::StairsDown:
		case ESimZoneCell::Ladder:
		case ESimZoneCell::Hatch:
		case ESimZoneCell::Hole:
			return true;
		default:
			return false;
		}
	}

	/** Reads a list of row strings. */
	TArray<FString> ZoneRows(const TSharedPtr<FJsonValue>& Value)
	{
		TArray<FString> Rows;
		const FZoneJsonArray* RowValues = nullptr;
		if (Value.IsValid() && Value->TryGetArray(RowValues))
		{
			for (const TSharedPtr<FJsonValue>& Row : *RowValues)
			{
				FString Text;
				if (Row.IsValid() && Row->TryGetString(Text))
				{
					Rows.Add(Text);
				}
			}
		}
		return Rows;
	}

	/** A blueprint's cell at a level (0 the ground rows), or null if it has no such floor. */
	const FSimBlueprintCell* ZonePrintCell(const FSimBlueprint& Print, int32 Level, int32 X, int32 Y)
	{
		if (X < 0 || Y < 0 || X >= Print.Width || Y >= Print.Height)
		{
			return nullptr;
		}
		if (Level == 0)
		{
			return &Print.At(X, Y);
		}
		for (const FSimBlueprintFloor& Floor : Print.Floors)
		{
			if (Floor.Level == Level)
			{
				return &Floor.Cells[Y * Print.Width + X];
			}
		}
		return nullptr;
	}

	/**
	 * Checks a blueprint's floors fit together: each floor is the ground's size and sits under or over cells of the lot,
	 * stairs up meet stairs down on the floor above, ladders meet a ladder above or below, and trap doors and sinkholes
	 * open over floor on the level below.
	 */
	bool ZoneCheckFloors(const FSimBlueprint& Print, const FString& Where, TArray<FString>& OutErrors)
	{
		const int32 Start = OutErrors.Num();
		const auto CellOn = [&Print](int32 Level, int32 X, int32 Y) { return ZonePrintCell(Print, Level, X, Y); };
		const auto Open = [](const FSimBlueprintCell* Cell)
		{
			return Cell && Cell->bInLot && Cell->Cell != ESimZoneCell::Wall && Cell->Cell != ESimZoneCell::Void && Cell->Cell != ESimZoneCell::Water
				&& Cell->Cell != ESimZoneCell::Rock && Cell->Cell != ESimZoneCell::Tree && Cell->Prop == INDEX_NONE;
		};
		TArray<int32> Levels;
		Levels.Add(0);
		for (const FSimBlueprintFloor& Floor : Print.Floors)
		{
			Levels.Add(Floor.Level);
		}
		for (const int32 Level : Levels)
		{
			for (int32 Y = 0; Y < Print.Height; ++Y)
			{
				for (int32 X = 0; X < Print.Width; ++X)
				{
					const FSimBlueprintCell* Cell = CellOn(Level, X, Y);
					if (!Cell || !Cell->bInLot)
					{
						continue;
					}
					if (Level != 0 && !Print.At(X, Y).bInLot)
					{
						OutErrors.Add(FString::Printf(TEXT("%s level %d: cell %d,%d is outside the lot's ground"), *Where, Level, X, Y));
					}
					const bool bUpEnd = Cell->Cell == ESimZoneCell::StairsUp || (Cell->Cell == ESimZoneCell::Ladder && CellOn(Level + 1, X, Y)
						&& CellOn(Level + 1, X, Y)->Cell == ESimZoneCell::Ladder);
					if (Cell->Cell == ESimZoneCell::StairsUp)
					{
						const FSimBlueprintCell* Above = CellOn(Level + 1, X, Y);
						if (!Above || Above->Cell != ESimZoneCell::StairsDown)
						{
							OutErrors.Add(FString::Printf(TEXT("%s level %d: stairs up '^' at %d,%d need stairs down 'V' above them"), *Where, Level, X, Y));
						}
					}
					if (Cell->Cell == ESimZoneCell::StairsDown)
					{
						const FSimBlueprintCell* Below = CellOn(Level - 1, X, Y);
						if (!Below || Below->Cell != ESimZoneCell::StairsUp)
						{
							OutErrors.Add(FString::Printf(TEXT("%s level %d: stairs down 'V' at %d,%d need stairs up '^' below them"), *Where, Level, X, Y));
						}
					}
					if (Cell->Cell == ESimZoneCell::Ladder && !bUpEnd)
					{
						const FSimBlueprintCell* Below = CellOn(Level - 1, X, Y);
						const bool bUnderHatch = CellOn(Level + 1, X, Y) && CellOn(Level + 1, X, Y)->Cell == ESimZoneCell::Hatch;
						if (!bUnderHatch && (!Below || Below->Cell != ESimZoneCell::Ladder))
						{
							OutErrors.Add(FString::Printf(TEXT("%s level %d: the ladder 'H' at %d,%d meets no ladder or trap door"), *Where, Level, X, Y));
						}
					}
					if (Cell->Cell == ESimZoneCell::Hatch || Cell->Cell == ESimZoneCell::Hole)
					{
						const FSimBlueprintCell* Below = CellOn(Level - 1, X, Y);
						if (!Open(Below))
						{
							OutErrors.Add(FString::Printf(TEXT("%s level %d: the %s at %d,%d needs open floor below it"), *Where, Level,
								Cell->Cell == ESimZoneCell::Hatch ? TEXT("trap door '%'") : TEXT("sinkhole 'U'"), X, Y));
						}
					}
				}
			}
		}
		return OutErrors.Num() == Start;
	}

	/** A min-heap of (cost, cell index) for the path searches. */
	struct FZoneHeap
	{
		TArray<TPair<int32, int32>> Items;

		void Push(int32 Cost, int32 Index)
		{
			Items.Add(TPair<int32, int32>(Cost, Index));
			int32 Child = Items.Num() - 1;
			while (Child > 0)
			{
				const int32 Parent = (Child - 1) / 2;
				if (Items[Parent].Key <= Items[Child].Key)
				{
					break;
				}
				Items.Swap(Parent, Child);
				Child = Parent;
			}
		}

		TPair<int32, int32> Pop()
		{
			const TPair<int32, int32> Top = Items[0];
			Items[0] = Items.Last();
			Items.Pop();
			int32 Parent = 0;
			for (;;)
			{
				const int32 Left = Parent * 2 + 1;
				const int32 Right = Left + 1;
				int32 Smallest = Parent;
				Smallest = Left < Items.Num() && Items[Left].Key < Items[Smallest].Key ? Left : Smallest;
				Smallest = Right < Items.Num() && Items[Right].Key < Items[Smallest].Key ? Right : Smallest;
				if (Smallest == Parent)
				{
					break;
				}
				Items.Swap(Parent, Smallest);
				Parent = Smallest;
			}
			return Top;
		}
	};

	/** Is P walkable for a walker who knows every hidden link (bAllLinks) or only the found ones? */
	bool ZoneWalkable(const FSimZoneLayout& Layout, const FIntVector& P, bool bAllLinks)
	{
		if (!Layout.InBounds(P))
		{
			return false;
		}
		if (bAllLinks && Layout.At(P) == ESimZoneCell::SecretDoor)
		{
			return true;
		}
		return Layout.IsWalkable(P);
	}

	/** Can a walker take the link at P to N? */
	bool ZoneLinkStep(const FSimZoneLayout& Layout, const FIntVector& P, const FIntVector& N, bool bAllLinks)
	{
		const int32 LinkIndex = Layout.LinkAtCell(P);
		if (LinkIndex == INDEX_NONE)
		{
			return false;
		}
		const FSimZoneLink& Link = Layout.Links[LinkIndex];
		return Link.A != Link.B && Link.OtherEnd(P) == N && (bAllLinks || Link.IsUsable()) && ZoneWalkable(Layout, N, bAllLinks);
	}

	/** Can a walker step from P to N: 8-way on one level (no cutting a blocked corner), or along a link? */
	bool ZoneCanStep(const FSimZoneLayout& Layout, const FIntVector& P, const FIntVector& N, bool bAllLinks)
	{
		// A change of level, or a threshold's step across the seam between a turned building and the ground.
		if (N.Z != P.Z || FMath::Abs(N.X - P.X) > 1 || FMath::Abs(N.Y - P.Y) > 1)
		{
			return ZoneLinkStep(Layout, P, N, bAllLinks);
		}
		if (!ZoneWalkable(Layout, N, bAllLinks))
		{
			return false;
		}
		if (N.X != P.X && N.Y != P.Y)
		{
			return ZoneWalkable(Layout, FIntVector(N.X, P.Y, P.Z), bAllLinks) && ZoneWalkable(Layout, FIntVector(P.X, N.Y, P.Z), bAllLinks);
		}
		return true;
	}

	/**
	 * The cells a walker can step to from P, with the cost of each step (10 a cell, 14 a diagonal, rubble double, links by
	 * their cost). Stepping onto a sinkhole the walker knows of drops it: that step lands at the sinkhole's far end.
	 */
	void ZoneNeighbours(const FSimZoneLayout& Layout, const FIntVector& P, bool bAllLinks, TArray<TPair<FIntVector, int32>>& Out)
	{
		Out.Reset();
		for (const FIntPoint& Dir : ZoneDirs8)
		{
			const FIntVector N(P.X + Dir.X, P.Y + Dir.Y, P.Z);
			if (!ZoneCanStep(Layout, P, N, bAllLinks))
			{
				continue;
			}
			const int32 Step = (Dir.X != 0 && Dir.Y != 0 ? 14 : 10) * Layout.StepCost(N);
			const int32 Drop = Layout.LinkAtCell(N);
			if (Drop != INDEX_NONE && Layout.Links[Drop].Kind == ESimZoneLinkKind::Sinkhole && Layout.Links[Drop].A == N
				&& (bAllLinks || Layout.Links[Drop].bFound))
			{
				// Known to drop: the walker ends up below (the planner only uses that on purpose).
				if (ZoneWalkable(Layout, Layout.Links[Drop].B, bAllLinks))
				{
					Out.Add(TPair<FIntVector, int32>(Layout.Links[Drop].B, Step + 10 * Layout.Links[Drop].Cost()));
				}
				continue;
			}
			Out.Add(TPair<FIntVector, int32>(N, Step));
		}
		const int32 LinkIndex = Layout.LinkAtCell(P);
		if (LinkIndex != INDEX_NONE)
		{
			const FSimZoneLink& Link = Layout.Links[LinkIndex];
			const FIntVector Other = Link.OtherEnd(P);
			if (Link.Kind != ESimZoneLinkKind::Sinkhole && Link.A != Link.B && Other != FIntVector::NoneValue && ZoneLinkStep(Layout, P, Other, bAllLinks))
			{
				Out.Add(TPair<FIntVector, int32>(Other, 10 * Link.Cost()));
			}
		}
	}

	/** Cells (by index) a walker can get to from Start. */
	TArray<bool> ZoneReach(const FSimZoneLayout& Layout, const FIntVector& Start, bool bAllLinks)
	{
		TArray<bool> Seen;
		Seen.Init(false, Layout.Cells.Num());
		if (!Layout.InBounds(Start))
		{
			return Seen;
		}
		TArray<FIntVector> Open;
		TArray<TPair<FIntVector, int32>> Next;
		Open.Add(Start);
		Seen[Layout.ToIndex(Start)] = true;
		while (Open.Num() > 0)
		{
			const FIntVector P = Open.Pop();
			ZoneNeighbours(Layout, P, bAllLinks, Next);
			for (const TPair<FIntVector, int32>& Step : Next)
			{
				const int32 Index = Layout.ToIndex(Step.Key);
				if (!Seen[Index])
				{
					Seen[Index] = true;
					Open.Add(Step.Key);
				}
			}
		}
		return Seen;
	}

	/** V turned by Angle (radians, +X towards +Y). */
	FSimPos ZoneTurn(const FSimPos& V, double Angle)
	{
		const double Cos = FMath::Cos(Angle);
		const double Sin = FMath::Sin(Angle);
		return FSimPos(V.X * Cos - V.Y * Sin, V.X * Sin + V.Y * Cos);
	}

	/** The distance from P to the segment A-B. */
	double ZoneSegmentDistance(const FSimPos& P, const FSimPos& A, const FSimPos& B)
	{
		const FSimPos AB = B - A;
		const double Length = AB.SizeSquared();
		const double T = Length > 1.0e-12 ? FMath::Clamp((P - A).Dot(AB) / Length, 0.0, 1.0) : 0.0;
		return (P - (A + AB * T)).Size();
	}

	/** A footprint on the ground: a rectangle round Centre, HalfX by HalfY metres along its own axes. */
	struct FZoneRect
	{
		FSimPos Centre;
		FSimPos AxisX = FSimPos(1.0, 0.0);
		FSimPos AxisY = FSimPos(0.0, 1.0);
		double HalfX = 0.0;
		double HalfY = 0.0;

		/** Turned by Angle (radians): AxisX is the plan's +X turned, AxisY its +Y. */
		static FZoneRect Make(const FSimPos& InCentre, double Angle, double InHalfX, double InHalfY)
		{
			FZoneRect Rect;
			Rect.Centre = InCentre;
			Rect.AxisX = FSimPos(FMath::Cos(Angle), FMath::Sin(Angle));
			Rect.AxisY = FSimPos(-Rect.AxisX.Y, Rect.AxisX.X);
			Rect.HalfX = InHalfX;
			Rect.HalfY = InHalfY;
			return Rect;
		}

		double Angle() const { return FMath::Atan2(AxisX.Y, AxisX.X); }

		/** Is P inside, the rectangle grown by Margin on every side? */
		bool Contains(const FSimPos& P, double Margin) const
		{
			const FSimPos D = P - Centre;
			return FMath::Abs(D.Dot(AxisX)) <= HalfX + Margin && FMath::Abs(D.Dot(AxisY)) <= HalfY + Margin;
		}

		/** Do the two overlap, this one grown by Pad (shrunk if negative)? Separating axes. */
		bool Overlaps(const FZoneRect& Other, double Pad) const
		{
			const FSimPos D = Other.Centre - Centre;
			const double HX = FMath::Max(0.0, HalfX + Pad);
			const double HY = FMath::Max(0.0, HalfY + Pad);
			for (const FSimPos& Axis : { AxisX, AxisY, Other.AxisX, Other.AxisY })
			{
				const double Mine = HX * FMath::Abs(AxisX.Dot(Axis)) + HY * FMath::Abs(AxisY.Dot(Axis));
				const double Theirs = Other.HalfX * FMath::Abs(Other.AxisX.Dot(Axis)) + Other.HalfY * FMath::Abs(Other.AxisY.Dot(Axis));
				if (FMath::Abs(D.Dot(Axis)) >= Mine + Theirs)
				{
					return false;
				}
			}
			return true;
		}

		/** The box round it on the ground, grown by Margin. */
		void Bounds(double Margin, FSimPos& OutMin, FSimPos& OutMax) const
		{
			const double ExtentX = FMath::Abs(AxisX.X) * HalfX + FMath::Abs(AxisY.X) * HalfY + Margin;
			const double ExtentY = FMath::Abs(AxisX.Y) * HalfX + FMath::Abs(AxisY.Y) * HalfY + Margin;
			OutMin = FSimPos(Centre.X - ExtentX, Centre.Y - ExtentY);
			OutMax = FSimPos(Centre.X + ExtentX, Centre.Y + ExtentY);
		}
	};

	/**
	 * One street of a settlement: a line on the ground (a point every StreetStep metres), paved HalfWidth either side. Main
	 * roads are generation 0, side streets 1, lanes 2 and on. The square's rim is a loop that is only frontage (the
	 * square itself is paved whole).
	 */
	struct FZoneStreet
	{
		TArray<FSimPos> Points;
		double HalfWidth = 0.0;
		int32 Generation = 0;
		bool bRim = false;
		/** A rim's square's middle (its outside is frontage). */
		FSimPos RimCentre;

		/** Where it runs at a point: the way along it there (unit). */
		FSimPos Tangent(int32 Index) const
		{
			const int32 Count = Points.Num();
			const int32 From = bRim ? (Index - 2 + Count) % Count : FMath::Max(0, Index - 2);
			const int32 To = bRim ? (Index + 2) % Count : FMath::Min(Count - 1, Index + 2);
			return (Points[To] - Points[From]).Normal();
		}
	};

	/** Metres between the points of a street. */
	constexpr double StreetStep = 0.75;

	/** A square: paved round its middle out to a rim that wobbles. */
	struct FZonePlaza
	{
		FSimPos Centre;
		double Radius = 0.0;
		double Wobble[4] = {};

		/** How far the rim is from the middle towards an angle. */
		double RimAt(double Angle) const
		{
			return Radius * (1.0 + Wobble[0] * FMath::Sin(2.0 * Angle + Wobble[1]) + Wobble[2] * FMath::Sin(3.0 * Angle + Wobble[3]));
		}

		bool Contains(const FSimPos& P, double Margin) const
		{
			const FSimPos D = P - Centre;
			return D.Size() < RimAt(FMath::Atan2(D.Y, D.X)) + Margin;
		}
	};

	/** Points every StreetStep metres along a curve through the given points (Catmull-Rom), from the first to the last. */
	TArray<FSimPos> ZoneSmoothLine(const TArray<FSimPos>& Through)
	{
		TArray<FSimPos> Dense;
		for (int32 Index = 0; Index + 1 < Through.Num(); ++Index)
		{
			const FSimPos& P0 = Through[FMath::Max(0, Index - 1)];
			const FSimPos& P1 = Through[Index];
			const FSimPos& P2 = Through[Index + 1];
			const FSimPos& P3 = Through[FMath::Min(Through.Num() - 1, Index + 2)];
			const int32 Steps = FMath::Max(2, FMath::CeilToInt(SimGeo::Distance(P1, P2) / (StreetStep * 0.25)));
			for (int32 Step = 0; Step < Steps; ++Step)
			{
				const double T = static_cast<double>(Step) / Steps;
				const double T2 = T * T;
				const double T3 = T2 * T;
				Dense.Add((P1 * 2.0 + (P2 - P0) * T + (P0 * 2.0 - P1 * 5.0 + P2 * 4.0 - P3) * T2 + (P1 * 3.0 - P0 - P2 * 3.0 + P3) * T3) * 0.5);
			}
		}
		Dense.Add(Through.Last());
		// Even spacing.
		TArray<FSimPos> Out;
		Out.Add(Dense[0]);
		double Carry = 0.0;
		for (int32 Index = 1; Index < Dense.Num(); ++Index)
		{
			FSimPos From = Dense[Index - 1];
			double Span = SimGeo::Distance(From, Dense[Index]);
			while (Carry + Span >= StreetStep)
			{
				const double Need = StreetStep - Carry;
				From = From + (Dense[Index] - From).Normal() * Need;
				Span -= Need;
				Carry = 0.0;
				Out.Add(From);
			}
			Carry += Span;
		}
		if (SimGeo::Distance(Out.Last(), Through.Last()) > StreetStep * 0.3)
		{
			Out.Add(Through.Last());
		}
		return Out;
	}

	/** Builds one layout. */
	struct FZoneBuilder
	{
		const FSimBuildingRules& Rules;
		const FSimLayoutKindDef& KindDef;
		FSimZoneLayout& Layout;
		FSimRng& Rng;
		TArray<FString>& Errors;
		FIntPoint Middle = FIntPoint::ZeroValue;
		/** Per lot: its 'S' cells, where a hidden way goes. */
		TMap<int32, TArray<FIntVector>> SecretCells;
		/** Per entry: the way into the map from it. */
		TArray<FIntPoint> Inward;
		/** Settlements: the main roads and avenues as corner points (sewers run under them). */
		TArray<TArray<FIntPoint>> RoadLines;
		/** Cells across the ground (the plan beyond is the atlas of turned buildings). */
		int32 OW = 0;

		FZoneBuilder(const FSimBuildingRules& InRules, const FSimLayoutKindDef& InKind, FSimZoneLayout& InLayout, FSimRng& InRng, TArray<FString>& InErrors)
			: Rules(InRules)
			, KindDef(InKind)
			, Layout(InLayout)
			, Rng(InRng)
			, Errors(InErrors)
			, OW(InLayout.GroundWidth())
		{
		}

		ESimZoneCell RoadCell() const { return KindDef.bSettlement ? ESimZoneCell::Road : ESimZoneCell::Path; }

		/** Cells on the surface (the first slab of the layout's arrays). */
		int32 SurfaceCells() const { return Layout.Width * Layout.Height; }

		/** On (or past) the ground's edge, Inset cells deep; the atlas counts as past it. */
		bool IsEdge(const FIntPoint& P, int32 Inset) const
		{
			return P.X < Inset || P.Y < Inset || P.X >= OW - Inset || P.Y >= Layout.Height - Inset;
		}

		// ---- Entries ----

		/** Perimeter position (clockwise from the top-left corner) to an edge cell, and back. */
		int32 Perimeter() const { return 2 * (OW - 1) + 2 * (Layout.Height - 1); }

		FIntPoint EdgeCell(int32 T, FIntPoint& OutInward) const
		{
			const int32 W = OW - 1;
			const int32 H = Layout.Height - 1;
			T = ((T % Perimeter()) + Perimeter()) % Perimeter();
			if (T < W)
			{
				OutInward = FIntPoint(0, 1);
				return FIntPoint(T, 0);
			}
			if (T < W + H)
			{
				OutInward = FIntPoint(-1, 0);
				return FIntPoint(W, T - W);
			}
			if (T < 2 * W + H)
			{
				OutInward = FIntPoint(0, -1);
				return FIntPoint(W - (T - W - H), H);
			}
			OutInward = FIntPoint(1, 0);
			return FIntPoint(0, H - (T - 2 * W - H));
		}

		int32 EdgeT(double DirX, double DirY) const
		{
			const double CX = (OW - 1) * 0.5;
			const double CY = (Layout.Height - 1) * 0.5;
			const double SX = FMath::Abs(DirX) > 1e-6 ? CX / FMath::Abs(DirX) : 1e12;
			const double SY = FMath::Abs(DirY) > 1e-6 ? CY / FMath::Abs(DirY) : 1e12;
			const double Scale = FMath::Min(SX, SY);
			const int32 X = FMath::Clamp(FMath::RoundToInt(CX + DirX * Scale), 0, OW - 1);
			const int32 Y = FMath::Clamp(FMath::RoundToInt(CY + DirY * Scale), 0, Layout.Height - 1);
			const int32 W = OW - 1;
			const int32 H = Layout.Height - 1;
			if (Y == 0)
			{
				return X;
			}
			if (X == W)
			{
				return W + Y;
			}
			if (Y == H)
			{
				return W + H + (W - X);
			}
			return 2 * W + H + (H - Y);
		}

		void MakeEntries(const FSimWorld& World, const FSimArea& Area)
		{
			struct FWay
			{
				int32 Route = INDEX_NONE;
				int32 To = INDEX_NONE;
				int32 T = 0;
				int32 Danger = 0;
				/** A secret zone's way back to the zone that hides it. */
				bool bBack = false;
			};
			TArray<FWay> Ways;
			const FSimWorldZone* Here = World.Zones.IsValidIndex(Area.Zone) ? &World.Zones[Area.Zone] : nullptr;
			if (Here)
			{
				for (const int32 RouteIndex : World.RoutesOf(Area.Zone))
				{
					const FSimWorldRoute& Route = World.Routes[RouteIndex];
					const int32 Other = Route.A == Area.Zone ? Route.B : Route.A;
					const FSimWorldZone& There = World.Zones[Other];
					if (There.bSecret && There.Host == Area.Zone)
					{
						continue;
					}
					FWay Way;
					Way.Route = RouteIndex;
					Way.To = Other;
					Way.Danger = There.Danger;
					// A secret zone's way back and a city's gates are walked through, not travelled.
					Way.bBack = (Here->bSecret && Here->Host == Other) || Route.Kind == ESimRouteKind::Gate;
					Way.T = EdgeT(There.Position.X - Here->Position.X, There.Position.Y - Here->Position.Y);
					Ways.Add(Way);
				}
			}
			if (Ways.Num() == 0)
			{
				FWay Way;
				Way.T = EdgeT(0.0, 1.0);
				Ways.Add(Way);
			}
			// Keep the roads apart and off the corners.
			const int32 Total = Perimeter();
			const int32 W = OW - 1;
			const int32 H = Layout.Height - 1;
			const int32 Corners[4] = { 0, W, W + H, 2 * W + H };
			const int32 CornerGap = FMath::Min(6, FMath::Min(W, H) / 4);
			const int32 Gap = FMath::Max(4, FMath::Min(10, Total / (Ways.Num() * 2)));
			Ways.Sort([](const FWay& A, const FWay& B) { return A.T < B.T; });
			for (int32 Pass = 0; Pass < 8; ++Pass)
			{
				for (int32 Index = 0; Index + 1 < Ways.Num(); ++Index)
				{
					const int32 Short = Gap - (Ways[Index + 1].T - Ways[Index].T);
					if (Short > 0)
					{
						Ways[Index].T -= (Short + 1) / 2;
						Ways[Index + 1].T += (Short + 1) / 2;
					}
				}
				for (FWay& Way : Ways)
				{
					Way.T = ((Way.T % Total) + Total) % Total;
					for (const int32 Corner : Corners)
					{
						const int32 Off = Way.T - Corner;
						if (FMath::Abs(Off) < CornerGap)
						{
							Way.T = Corner + (Off >= 0 ? CornerGap : -CornerGap);
						}
					}
					Way.T = ((Way.T % Total) + Total) % Total;
					if (Total - Way.T < CornerGap)
					{
						Way.T = Total - CornerGap;
					}
				}
				Ways.Sort([](const FWay& A, const FWay& B) { return A.T < B.T; });
			}
			int32 Main = 0;
			for (int32 Index = 1; Index < Ways.Num(); ++Index)
			{
				const bool bSafer = Ways[Index].Danger < Ways[Main].Danger || (Ways[Index].Danger == Ways[Main].Danger && Ways[Index].Route < Ways[Main].Route);
				Main = bSafer ? Index : Main;
			}
			const int32 RoadWidth = KindDef.bSettlement ? FMath::Clamp(KindDef.RoadWidth, 1, 3) : 1;
			for (int32 Index = 0; Index < Ways.Num(); ++Index)
			{
				FSimZoneEntry Entry;
				Entry.Route = Ways[Index].Route;
				Entry.To = Ways[Index].To;
				Entry.bMain = Index == Main;
				Entry.bTransition = Ways[Index].bBack;
				FIntPoint In;
				const FIntPoint Edge = EdgeCell(Ways[Index].T, In);
				Entry.Cell = ZoneV(Edge);
				const FIntPoint Along(In.Y, In.X);
				for (int32 Offset = -(RoadWidth - 1) / 2; Offset <= RoadWidth / 2; ++Offset)
				{
					const FIntPoint P = Edge + Along * Offset;
					if (Layout.InBounds(P))
					{
						Entry.Cells.Add(ZoneV(P));
						Layout.Cells[Layout.ToIndex(P)] = RoadCell();
					}
				}
				Layout.Entries.Add(Entry);
				Inward.Add(In);
			}
		}

		int32 MainEntry() const
		{
			for (int32 Index = 0; Index < Layout.Entries.Num(); ++Index)
			{
				if (Layout.Entries[Index].bMain)
				{
					return Index;
				}
			}
			return 0;
		}

		// ---- Carving ----

		/**
		 * Cheapest 4-way way from Start to the network over open ground (no lots), with Noise making trails wander. The
		 * network is the cells marked in Network, or any road or path cell if it is null. Turns the ground it crosses to
		 * road and marks it in Network. False if nothing could be reached.
		 */
		bool CarveToNetwork(const FIntPoint& Start, const TArray<int32>& Noise, TArray<bool>* Network, const FZoneRect* Avoid = nullptr)
		{
			const auto IsNetwork = [this, Network](const FIntPoint& P)
			{
				if (Network)
				{
					return (*Network)[Layout.ToIndex(P)];
				}
				const ESimZoneCell Cell = Layout.At(P);
				return Cell == ESimZoneCell::Road || Cell == ESimZoneCell::Path;
			};
			if (!Layout.InBounds(Start))
			{
				return false;
			}
			if (IsNetwork(Start))
			{
				return true;
			}
			TArray<int32> Cost;
			TArray<int32> From;
			Cost.Init(MAX_int32, SurfaceCells());
			From.Init(INDEX_NONE, SurfaceCells());
			FZoneHeap Heap;
			Cost[Layout.ToIndex(Start)] = 0;
			Heap.Push(0, Layout.ToIndex(Start));
			int32 Found = INDEX_NONE;
			while (Heap.Items.Num() > 0)
			{
				const TPair<int32, int32> Top = Heap.Pop();
				if (Top.Key > Cost[Top.Value])
				{
					continue;
				}
				const FIntPoint P(Top.Value % Layout.Width, Top.Value / Layout.Width);
				if (IsNetwork(P))
				{
					Found = Top.Value;
					break;
				}
				for (const FIntPoint& Dir : ZoneDirs4)
				{
					const FIntPoint N = P + Dir;
					if (!Layout.InBounds(N) || (IsEdge(N, 1) && !IsNetwork(N)))
					{
						continue;
					}
					const int32 NIndex = Layout.ToIndex(N);
					const bool bGround = Layout.At(N) == ESimZoneCell::Ground && Layout.LotAt[NIndex] == INDEX_NONE && !(Avoid && Avoid->Contains(FSimPos(N), 0.3));
					if (!bGround && !IsNetwork(N))
					{
						continue;
					}
					const int32 Step = IsNetwork(N) ? 1 : 10 + (Noise.IsValidIndex(NIndex) ? Noise[NIndex] : 0);
					if (Top.Key + Step < Cost[NIndex])
					{
						Cost[NIndex] = Top.Key + Step;
						From[NIndex] = Top.Value;
						Heap.Push(Cost[NIndex], NIndex);
					}
				}
			}
			if (Found == INDEX_NONE)
			{
				return false;
			}
			for (int32 Index = Found; Index != INDEX_NONE; Index = From[Index])
			{
				if (Layout.Cells[Index] == ESimZoneCell::Ground && Layout.LotAt[Index] == INDEX_NONE)
				{
					Layout.Cells[Index] = RoadCell();
				}
				if (Network)
				{
					(*Network)[Index] = true;
				}
			}
			return true;
		}

		// ---- Lots ----

		/** Can blueprint Variant of Template go down at Origin turned Rotation? Margin cells around it must be free of other lots. */
		bool Fits(const FSimBlueprint& Print, int32 Rotation, const FIntPoint& Origin, int32 Margin, int32 Inset) const
		{
			for (int32 Y = 0; Y < Print.Height; ++Y)
			{
				for (int32 X = 0; X < Print.Width; ++X)
				{
					if (!Print.At(X, Y).bInLot)
					{
						continue;
					}
					const FIntPoint P = Origin + ZoneRotate(X, Y, Rotation, Print.Width, Print.Height);
					if (!Layout.InBounds(P) || IsEdge(P, Inset))
					{
						return false;
					}
					const int32 Index = Layout.ToIndex(P);
					if (Layout.Cells[Index] != ESimZoneCell::Ground || Layout.LotAt[Index] != INDEX_NONE)
					{
						return false;
					}
					for (int32 DY = -Margin; DY <= Margin; ++DY)
					{
						for (int32 DX = -Margin; DX <= Margin; ++DX)
						{
							const FIntPoint Q = P + FIntPoint(DX, DY);
							if (Layout.InBounds(Q) && Layout.LotAt[Layout.ToIndex(Q)] != INDEX_NONE)
							{
								return false;
							}
						}
					}
				}
			}
			return true;
		}

		/** Adds a link and marks its ends. */
		void AddLink(const FSimZoneLink& Link)
		{
			const int32 Index = Layout.Links.Add(Link);
			Layout.LinkAt.Add(Layout.ToIndex(Link.A), Index);
			if (Link.B != Link.A)
			{
				Layout.LinkAt.Add(Layout.ToIndex(Link.B), Index);
			}
		}

		/** A hidden link's DC from the rules. */
		int32 HiddenDC(ESimZoneLinkKind Kind) const
		{
			switch (Kind)
			{
			case ESimZoneLinkKind::Trapdoor: return Rules.TrapdoorDC;
			case ESimZoneLinkKind::SecretDoor: return Rules.SecretDoorDC;
			case ESimZoneLinkKind::Sinkhole: return Rules.SinkholeDC;
			default: return 0;
			}
		}

		/** Puts one floor of a blueprint down at Level. */
		void StampFloor(const FSimBuildingTemplate& Template, const FSimBlueprint& Print, const TArray<FSimBlueprintCell>& Cells, int32 Level, int32 Rotation,
			const FIntPoint& Origin, int32 LotIndex)
		{
			for (int32 Y = 0; Y < Print.Height; ++Y)
			{
				for (int32 X = 0; X < Print.Width; ++X)
				{
					const FSimBlueprintCell& Cell = Cells[Y * Print.Width + X];
					const FIntPoint P2 = Origin + ZoneRotate(X, Y, Rotation, Print.Width, Print.Height);
					if (!Cell.bInLot || !Layout.InBounds(P2))
					{
						continue;
					}
					const FIntVector P = ZoneV(P2, Level);
					const int32 Index = Layout.ToIndex(P);
					FSimZoneLot& Lot = Layout.Lots[LotIndex];
					Layout.Cells[Index] = Cell.Cell == ESimZoneCell::Road ? RoadCell() : Cell.Cell;
					Layout.LotAt[Index] = LotIndex;
					Lot.Cells.Add(P);
					bool bUnderRoof = Cell.bInterior;
					const bool bWallish = Cell.Cell == ESimZoneCell::Wall || Cell.Cell == ESimZoneCell::Door || Cell.Cell == ESimZoneCell::SecretDoor;
					if (!bUnderRoof && bWallish)
					{
						for (const FIntPoint& Dir : ZoneDirs8)
						{
							const int32 NX = X + Dir.X;
							const int32 NY = Y + Dir.Y;
							bUnderRoof = bUnderRoof || (NX >= 0 && NY >= 0 && NX < Print.Width && NY < Print.Height && Cells[NY * Print.Width + NX].bInterior);
						}
					}
					if (bUnderRoof)
					{
						Lot.Interior.Add(P);
					}
					if (Cell.Cell == ESimZoneCell::Stairs)
					{
						Lot.Stairs = P;
					}
					if (Cell.bSecret)
					{
						SecretCells.FindOrAdd(LotIndex).Add(P);
					}
					if (Cell.Prop != INDEX_NONE && Rules.Props.IsValidIndex(Cell.Prop))
					{
						const FSimZonePropDef& Def = Rules.Props[Cell.Prop];
						FSimZoneProp& Prop = Layout.Props.AddDefaulted_GetRef();
						Prop.Id = Def.Id;
						Prop.Cell = P;
						Prop.Lot = LotIndex;
						Prop.bBlocks = Def.bBlocks;
						Prop.bCover = Def.bCover;
						Prop.Rotation = Lot.Rotation;
						Layout.PropAt[Index] = Layout.Props.Num() - 1;
					}
					if (Cell.Spot > 0)
					{
						FSimZoneSpot& Spot = Layout.Spots.AddDefaulted_GetRef();
						Spot.Cell = P;
						Spot.Lot = LotIndex;
						if (const TArray<FName>* Tags = Template.Spots.Find(Cell.Spot))
						{
							Spot.Tags = *Tags;
						}
					}
					if (Cell.bLink)
					{
						FSimZoneLink Link;
						Link.Kind = Cell.Link;
						Link.Lot = LotIndex;
						Link.A = P;
						Link.B = P;
						switch (Cell.Link)
						{
						case ESimZoneLinkKind::Stairs:
							Link.B = P + FIntVector(0, 0, 1);
							break;
						case ESimZoneLinkKind::Ladder:
						{
							// A ladder climbs to the ladder above it; the top one (or one under a trap door) starts no link.
							const FSimBlueprintCell* Above = ZonePrintCell(Print, Level + 1, X, Y);
							if (!Above || Above->Cell != ESimZoneCell::Ladder)
							{
								continue;
							}
							Link.B = P + FIntVector(0, 0, 1);
							break;
						}
						case ESimZoneLinkKind::Trapdoor:
						case ESimZoneLinkKind::Sinkhole:
							Link.B = P - FIntVector(0, 0, 1);
							break;
						default:
							break;
						}
						Link.bOneWay = Cell.Link == ESimZoneLinkKind::Sinkhole;
						Link.bHidden = Cell.Link == ESimZoneLinkKind::Trapdoor || Cell.Link == ESimZoneLinkKind::Sinkhole || Cell.Link == ESimZoneLinkKind::SecretDoor;
						Link.bFound = !Link.bHidden;
						Link.DC = HiddenDC(Cell.Link);
						if (Layout.InBounds(Link.B))
						{
							AddLink(Link);
						}
					}
				}
			}
		}

		/** Puts a blueprint down, every floor of it (overwriting what is there except ' ' cells), and returns the new lot's index. */
		int32 Stamp(const FSimBuildingTemplate& Template, int32 Variant, int32 Rotation, const FIntPoint& Origin, int32 Location)
		{
			const FSimBlueprint& Print = Template.Variants[Variant];
			const int32 LotIndex = Layout.Lots.Num();
			FSimZoneLot& Lot = Layout.Lots.AddDefaulted_GetRef();
			Lot.Location = Location;
			Lot.Template = Template.Id;
			Lot.Variant = Variant;
			Lot.Rotation = Rotation & 3;
			Lot.Min = Origin;
			Lot.Size = (Rotation & 1) ? FIntPoint(Print.Height, Print.Width) : FIntPoint(Print.Width, Print.Height);
			Lot.LowestLevel = Print.LowestLevel();
			Lot.HighestLevel = Print.HighestLevel();
			if (Print.Front.X != INDEX_NONE)
			{
				Lot.Front = ZoneV(Origin + ZoneRotate(Print.Front.X, Print.Front.Y, Rotation, Print.Width, Print.Height));
				Lot.FrontOutside = ZoneV(Origin + ZoneRotate(Print.Front.X, Print.Front.Y + 1, Rotation, Print.Width, Print.Height));
			}
			for (const FSimBlueprintFloor& Floor : Print.Floors)
			{
				Layout.AddLevel(Floor.Level);
			}
			StampFloor(Template, Print, Print.Cells, 0, Rotation, Origin, LotIndex);
			for (const FSimBlueprintFloor& Floor : Print.Floors)
			{
				StampFloor(Template, Print, Floor.Cells, Floor.Level, Rotation, Origin, LotIndex);
			}
			return LotIndex;
		}

		/** Places an open blueprint (the wilds) well away from the other lots and the entries. */
		int32 PlaceApart(const FSimBuildingTemplate& Template, int32 Location)
		{
			const int32 Variant = Rng.RangeInclusive(0, Template.Variants.Num() - 1);
			const FSimBlueprint& Print = Template.Variants[Variant];
			int32 BestScore = -1;
			int32 BestRotation = 0;
			FIntPoint BestOrigin = FIntPoint::ZeroValue;
			const auto Score = [this](const FIntPoint& Center)
			{
				int32 Nearest = MAX_int32;
				for (const FSimZoneLot& Other : Layout.Lots)
				{
					const FIntPoint OtherCenter = Other.Min + Other.Size / 2;
					Nearest = FMath::Min(Nearest, FMath::Abs(Center.X - OtherCenter.X) + FMath::Abs(Center.Y - OtherCenter.Y));
				}
				for (const FSimZoneEntry& Entry : Layout.Entries)
				{
					Nearest = FMath::Min(Nearest, FMath::Abs(Center.X - Entry.Cell.X) + FMath::Abs(Center.Y - Entry.Cell.Y));
				}
				return Nearest;
			};
			for (int32 Try = 0; Try < 400; ++Try)
			{
				const int32 Rotation = Rng.RangeInclusive(0, 3);
				const FIntPoint Size = (Rotation & 1) ? FIntPoint(Print.Height, Print.Width) : FIntPoint(Print.Width, Print.Height);
				if (Layout.Width - Size.X - 3 < 3 || Layout.Height - Size.Y - 3 < 3)
				{
					break;
				}
				const FIntPoint Origin(Rng.RangeInclusive(3, Layout.Width - Size.X - 3), Rng.RangeInclusive(3, Layout.Height - Size.Y - 3));
				const FIntPoint Out = Origin + ZoneRotate(Print.Front.X, Print.Front.Y + 1, Rotation, Print.Width, Print.Height);
				if (!Layout.InBounds(Out) || IsEdge(Out, 2) || Layout.At(Out) != ESimZoneCell::Ground || !Fits(Print, Rotation, Origin, 2, 3))
				{
					continue;
				}
				const int32 Value = FMath::Min(Score(Origin + Size / 2), 24) * 8 + Rng.RangeInclusive(0, 6);
				if (Value > BestScore)
				{
					BestScore = Value;
					BestRotation = Rotation;
					BestOrigin = Origin;
				}
			}
			if (BestScore < 0)
			{
				return INDEX_NONE;
			}
			return Stamp(Template, Variant, BestRotation, BestOrigin, Location);
		}

		/** The exit place, on the map edge at the main entry, turned to face out. */
		void PlaceExit(const FSimBuildingTemplate& Template, int32 Location)
		{
			const int32 Main = MainEntry();
			const FSimZoneEntry& Entry = Layout.Entries[Main];
			const FIntPoint Out(-Inward[Main].X, -Inward[Main].Y);
			int32 Rotation = 0;
			for (int32 Turn = 0; Turn < 4; ++Turn)
			{
				Rotation = ZoneFrontDir(Turn) == Out ? Turn : Rotation;
			}
			const int32 Variant = Rng.RangeInclusive(0, Template.Variants.Num() - 1);
			const FSimBlueprint& Print = Template.Variants[Variant];
			const FIntPoint Origin = ZoneP(Entry.Cell) - ZoneRotate((Print.Width - 1) / 2, Print.Height - 1, Rotation, Print.Width, Print.Height);
			Stamp(Template, Variant, Rotation, Origin, Location);
		}

		// ---- Styles ----

		// ---- Settlements: the street graph (Sam, 2026-12-01: "a robust town and city generator") ----
		//
		// Everything is laid out on the ground in metres: main roads curve in from the ways out to a square, side streets
		// and lanes branch off them and run until they meet another street, a building, the wall or the edge. A building
		// is a turned rectangle facing its street; its blueprint is stamped square in the atlas (plan X from OW + 2 on) and
		// laid onto the ground as a piece of the warp. The ground cells under it become Covered; thresholds join it up.

		/** The main square's middle; the squares (the main one first, then the quarters' own). */
		FSimPos Centre;
		TArray<FZonePlaza> Plazas;
		/**
		 * The quarters (as Layout.Quarters) and what each is; Whole is the settlement's own settings, for one without
		 * quarters.
		 */
		TArray<const FSimQuarterDef*> QuarterDefs;
		FSimQuarterDef Whole;
		/** The ring wall: its middle and half sizes (metres) and the wobble of its rim. */
		FSimPos RingCentre;
		FSimPos RingHalf;
		TArray<double> RingWobble;
		TArray<FZoneStreet> Streets;
		/** Street points by ground bucket (StreetBucket metres): (street, point). */
		TArray<TArray<FIntPoint>> StreetBuckets;
		int32 StreetBucketsX = 0;
		/** Every lot's footprint on the ground, the lot it is, and the footprints by ground bucket. */
		TArray<FZoneRect> Rects;
		TArray<int32> RectLots;
		TArray<TArray<int32>> RectBuckets;
		int32 RectBucketsX = 0;
		/** The ground just in front of each door, kept clear of other buildings, and by ground bucket (as the footprints). */
		TArray<FSimPos> Doorsteps;
		TArray<TArray<int32>> DoorBuckets;
		/** Which footprints a search has looked at already (by search number), so one met in two buckets is seen once. */
		TArray<int32> RectSeen;
		int32 RectVisit = 0;
		/** The atlas: where the next piece goes (a column at a time) and the widest piece in this column. */
		FIntPoint AtlasAt = FIntPoint::ZeroValue;
		int32 AtlasColumn = 0;
		/** Per ground cell, the lot covering it (INDEX_NONE). */
		TArray<int32> CoverLot;

		static constexpr double StreetBucket = 6.0;
		static constexpr double RectBucket = 12.0;

		double GroundMetresX() const { return OW * SimGeo::TileSize; }
		double GroundMetresY() const { return Layout.Height * SimGeo::TileSize; }

		/** The ground cell under a point (may be off the ground). */
		static FIntPoint GroundCell(const FSimPos& P) { return P.ToCell(); }
		bool OnGround(const FIntPoint& P) const { return P.X >= 0 && P.Y >= 0 && P.X < OW && P.Y < Layout.Height; }
		/** A ground cell's index in the ground-sized arrays (CoverLot). */
		int32 GroundIndex(const FIntPoint& P) const { return P.Y * OW + P.X; }

		// -- Plaza and ring --

		/** How far the main square's rim is from its middle towards a point. */
		double PlazaRimAt(double Angle) const
		{
			return Plazas[0].RimAt(Angle);
		}

		/** On any square (within Margin metres of its rim). */
		bool InPlaza(const FSimPos& P, double Margin) const
		{
			for (const FZonePlaza& Plaza : Plazas)
			{
				if (Plaza.Contains(P, Margin))
				{
					return true;
				}
			}
			return false;
		}

		/** What the quarter a point lies in is like (the whole settlement's settings where there are no quarters). */
		const FSimQuarterDef& QuarterDefAt(const FSimPos& P) const
		{
			const int32 Quarter = Layout.QuarterOf(P);
			return QuarterDefs.IsValidIndex(Quarter) ? *QuarterDefs[Quarter] : Whole;
		}

		/** How far the ring wall is from its middle at an angle: a rounded box (a superellipse) that wobbles. */
		double RingAt(double Angle) const
		{
			const double Exponent = 4.0;
			const double Cos = FMath::Abs(FMath::Cos(Angle)) / RingHalf.X;
			const double Sin = FMath::Abs(FMath::Sin(Angle)) / RingHalf.Y;
			const double Round = FMath::Pow(FMath::Pow(Cos, Exponent) + FMath::Pow(Sin, Exponent), -1.0 / Exponent);
			return Round * (RingWobble[0] + RingWobble[1] * FMath::Sin(3.0 * Angle + RingWobble[2]) + RingWobble[3] * FMath::Sin(5.0 * Angle + RingWobble[4]));
		}

		/** Inside the ring wall by at least Margin metres (always, with no wall). */
		bool InsideRing(const FSimPos& P, double Margin) const
		{
			if (!KindDef.bRing)
			{
				return true;
			}
			const FSimPos D = P - RingCentre;
			return D.Size() + Margin < RingAt(FMath::Atan2(D.Y, D.X));
		}

		/** Where streets and buildings may go: on the ground clear of its edge, inside the wall, by Margin metres. */
		bool InTown(const FSimPos& P, double Margin) const
		{
			const double Edge = SimGeo::TileSize * 2.0 + Margin;
			return P.X >= Edge && P.Y >= Edge && P.X <= GroundMetresX() - Edge && P.Y <= GroundMetresY() - Edge && InsideRing(P, Margin);
		}

		// -- Street index --

		void IndexStreet(int32 StreetIndex)
		{
			const FZoneStreet& Street = Streets[StreetIndex];
			for (int32 Index = 0; Index < Street.Points.Num(); ++Index)
			{
				const FSimPos& P = Street.Points[Index];
				const int32 BX = FMath::Clamp(FMath::FloorToInt(P.X / StreetBucket), 0, StreetBucketsX - 1);
				const int32 BY = FMath::Clamp(FMath::FloorToInt(P.Y / StreetBucket), 0, StreetBuckets.Num() / StreetBucketsX - 1);
				StreetBuckets[BY * StreetBucketsX + BX].Add(FIntPoint(StreetIndex, Index));
			}
		}

		/**
		 * The nearest street point to P within Reach of the street's edge (distance less the street's half width), skipping
		 * street Skip. False if none.
		 */
		bool NearStreet(const FSimPos& P, double Reach, int32 Skip, FIntPoint& OutHit) const
		{
			const int32 Rows = StreetBuckets.Num() / StreetBucketsX;
			const double Far = Reach + 3.0;
			const int32 X0 = FMath::Clamp(FMath::FloorToInt((P.X - Far) / StreetBucket), 0, StreetBucketsX - 1);
			const int32 X1 = FMath::Clamp(FMath::FloorToInt((P.X + Far) / StreetBucket), 0, StreetBucketsX - 1);
			const int32 Y0 = FMath::Clamp(FMath::FloorToInt((P.Y - Far) / StreetBucket), 0, Rows - 1);
			const int32 Y1 = FMath::Clamp(FMath::FloorToInt((P.Y + Far) / StreetBucket), 0, Rows - 1);
			double Best = Reach;
			bool bFound = false;
			for (int32 BY = Y0; BY <= Y1; ++BY)
			{
				for (int32 BX = X0; BX <= X1; ++BX)
				{
					for (const FIntPoint& Hit : StreetBuckets[BY * StreetBucketsX + BX])
					{
						if (Hit.X == Skip)
						{
							continue;
						}
						const FZoneStreet& Street = Streets[Hit.X];
						const double Gap = SimGeo::Distance(P, Street.Points[Hit.Y]) - Street.HalfWidth;
						if (Gap < Best)
						{
							Best = Gap;
							OutHit = Hit;
							bFound = true;
						}
					}
				}
			}
			return bFound;
		}

		// -- Lot footprints --

		void AddRect(const FZoneRect& Rect, int32 LotIndex)
		{
			const int32 Index = Rects.Add(Rect);
			RectLots.Add(LotIndex);
			RectSeen.Add(0);
			FSimPos Min;
			FSimPos Max;
			Rect.Bounds(0.0, Min, Max);
			const int32 Rows = RectBuckets.Num() / RectBucketsX;
			for (int32 BY = FMath::Clamp(FMath::FloorToInt(Min.Y / RectBucket), 0, Rows - 1); BY <= FMath::Clamp(FMath::FloorToInt(Max.Y / RectBucket), 0, Rows - 1); ++BY)
			{
				for (int32 BX = FMath::Clamp(FMath::FloorToInt(Min.X / RectBucket), 0, RectBucketsX - 1); BX <= FMath::Clamp(FMath::FloorToInt(Max.X / RectBucket), 0, RectBucketsX - 1); ++BX)
				{
					RectBuckets[BY * RectBucketsX + BX].Add(Index);
				}
			}
		}

		/** Each footprint whose bucket meets the box Min-Max, once. */
		template <typename TVisit>
		bool AnyRectNear(const FSimPos& Min, const FSimPos& Max, const TVisit& Visit)
		{
			++RectVisit;
			const int32 Rows = RectBuckets.Num() / RectBucketsX;
			for (int32 BY = FMath::Clamp(FMath::FloorToInt(Min.Y / RectBucket), 0, Rows - 1); BY <= FMath::Clamp(FMath::FloorToInt(Max.Y / RectBucket), 0, Rows - 1); ++BY)
			{
				for (int32 BX = FMath::Clamp(FMath::FloorToInt(Min.X / RectBucket), 0, RectBucketsX - 1); BX <= FMath::Clamp(FMath::FloorToInt(Max.X / RectBucket), 0, RectBucketsX - 1); ++BX)
				{
					for (const int32 Index : RectBuckets[BY * RectBucketsX + BX])
					{
						if (RectSeen[Index] != RectVisit)
						{
							RectSeen[Index] = RectVisit;
							if (Visit(Index))
							{
								return true;
							}
						}
					}
				}
			}
			return false;
		}

		int32 RectBucketOf(const FSimPos& P) const
		{
			const int32 Rows = RectBuckets.Num() / RectBucketsX;
			return FMath::Clamp(FMath::FloorToInt(P.Y / RectBucket), 0, Rows - 1) * RectBucketsX + FMath::Clamp(FMath::FloorToInt(P.X / RectBucket), 0, RectBucketsX - 1);
		}

		void AddDoorstep(const FSimPos& P)
		{
			DoorBuckets[RectBucketOf(P)].Add(Doorsteps.Add(P));
		}

		/** Is any door step inside the footprint grown by Margin? */
		bool CoversDoorstep(const FZoneRect& Rect, double Margin) const
		{
			FSimPos Min;
			FSimPos Max;
			Rect.Bounds(Margin, Min, Max);
			const int32 Rows = RectBuckets.Num() / RectBucketsX;
			for (int32 BY = FMath::Clamp(FMath::FloorToInt(Min.Y / RectBucket), 0, Rows - 1); BY <= FMath::Clamp(FMath::FloorToInt(Max.Y / RectBucket), 0, Rows - 1); ++BY)
			{
				for (int32 BX = FMath::Clamp(FMath::FloorToInt(Min.X / RectBucket), 0, RectBucketsX - 1); BX <= FMath::Clamp(FMath::FloorToInt(Max.X / RectBucket), 0, RectBucketsX - 1); ++BX)
				{
					for (const int32 Index : DoorBuckets[BY * RectBucketsX + BX])
					{
						if (Rect.Contains(Doorsteps[Index], Margin))
						{
							return true;
						}
					}
				}
			}
			return false;
		}

		/** Is P inside a lot's footprint grown by Margin? */
		bool HitsLot(const FSimPos& P, double Margin)
		{
			const FSimPos Reach(Margin, Margin);
			return AnyRectNear(P - Reach, P + Reach, [this, &P, Margin](int32 Index) { return Rects[Index].Contains(P, Margin); });
		}

		// -- The atlas --

		/** Makes the plan Width cells across (the ground's own part stays as it is; new atlas cells are void), keeping everything. */
		void ResizePlan(int32 NewWidth)
		{
			const int32 OldWidth = Layout.Width;
			if (NewWidth == OldWidth)
			{
				return;
			}
			const int32 Slabs = Layout.Levels.Num();
			const int32 Keep = FMath::Min(OldWidth, NewWidth);
			TArray<ESimZoneCell> NewCells;
			TArray<int32> NewLotAt;
			TArray<int32> NewPropAt;
			NewCells.Init(ESimZoneCell::Void, NewWidth * Layout.Height * Slabs);
			NewLotAt.Init(INDEX_NONE, NewCells.Num());
			NewPropAt.Init(INDEX_NONE, NewCells.Num());
			for (int32 Slab = 0; Slab < Slabs; ++Slab)
			{
				for (int32 Y = 0; Y < Layout.Height; ++Y)
				{
					for (int32 X = 0; X < Keep; ++X)
					{
						const int32 From = (Slab * Layout.Height + Y) * OldWidth + X;
						const int32 To = (Slab * Layout.Height + Y) * NewWidth + X;
						NewCells[To] = Layout.Cells[From];
						NewLotAt[To] = Layout.LotAt[From];
						NewPropAt[To] = Layout.PropAt[From];
					}
				}
			}
			Layout.Cells = MoveTemp(NewCells);
			Layout.LotAt = MoveTemp(NewLotAt);
			Layout.PropAt = MoveTemp(NewPropAt);
			Layout.Width = NewWidth;
			Layout.LinkAt.Reset();
			for (int32 Index = 0; Index < Layout.Links.Num(); ++Index)
			{
				Layout.LinkAt.Add(Layout.ToIndex(Layout.Links[Index].A), Index);
				if (Layout.Links[Index].B != Layout.Links[Index].A)
				{
					Layout.LinkAt.Add(Layout.ToIndex(Layout.Links[Index].B), Index);
				}
			}
			Layout.Warp.IndexPieces(Layout.Width, Layout.Height);
		}

		/** Room in the atlas for a Width x Height blueprint (two cells clear of every other piece), or NoneValue. */
		FIntPoint AtlasRoom(int32 PrintWidth, int32 PrintHeight)
		{
			if (PrintHeight + 2 > Layout.Height)
			{
				return FIntPoint::NoneValue;
			}
			if (AtlasAt.Y + PrintHeight > Layout.Height - 1)
			{
				AtlasAt = FIntPoint(AtlasAt.X + AtlasColumn + 2, 1);
				AtlasColumn = 0;
			}
			const int32 Needed = AtlasAt.X + PrintWidth + 2;
			if (Needed > Layout.Width)
			{
				ResizePlan(FMath::Max(Needed, Layout.Width + OW / 2 + 16));
			}
			const FIntPoint Origin = AtlasAt;
			AtlasAt.Y += PrintHeight + 2;
			AtlasColumn = FMath::Max(AtlasColumn, PrintWidth);
			return Origin;
		}

		/** Does a piece's cell (on the ground floor) cover a ground point, its square grown by Margin metres? */
		bool PieceCovers(const FSimZonePiece& Piece, const FSimPos& World, double Margin) const
		{
			const double Tile = SimGeo::TileSize;
			const FSimPos Plan = Piece.ToPlan(World);
			const FIntPoint Cell = Plan.ToCell();
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					const FIntVector C(Cell.X + DX, Cell.Y + DY, 0);
					if (C.X < Piece.Min.X || C.Y < Piece.Min.Y || C.X >= Piece.Min.X + Piece.Size.X || C.Y >= Piece.Min.Y + Piece.Size.Y
						|| Layout.At(C) == ESimZoneCell::Void)
					{
						continue;
					}
					if (Plan.X >= C.X * Tile - Margin && Plan.X <= (C.X + 1) * Tile + Margin && Plan.Y >= C.Y * Tile - Margin && Plan.Y <= (C.Y + 1) * Tile + Margin)
					{
						return true;
					}
				}
			}
			return false;
		}

		/**
		 * Lays a blueprint onto the ground as a turned piece: stamped square in the atlas, the piece's middle at the
		 * footprint's, the ground under it Covered (open ground only, or everything but the ways out when bForce: the gate
		 * over its road and wall). Returns the lot, or INDEX_NONE if the atlas had no room.
		 */
		int32 LayPiece(const FSimBuildingTemplate& Template, int32 Variant, const FZoneRect& Rect, int32 Location, bool bForce)
		{
			const FSimBlueprint& Print = Template.Variants[Variant];
			const FIntPoint Origin = AtlasRoom(Print.Width, Print.Height);
			if (Origin == FIntPoint::NoneValue)
			{
				return INDEX_NONE;
			}
			const int32 LotIndex = Stamp(Template, Variant, 0, Origin, Location);
			FSimZonePiece Piece;
			Piece.Lot = LotIndex;
			Piece.Min = Origin;
			Piece.Size = FIntPoint(Print.Width, Print.Height);
			Piece.WorldCentre = Rect.Centre;
			Piece.Angle = Rect.Angle();
			FSimZoneLot& Lot = Layout.Lots[LotIndex];
			Lot.Piece = Layout.Warp.AddPiece(Piece);
			Lot.FrontOutside = FIntVector::NoneValue;
			AddRect(Rect, LotIndex);
			// The ground under it.
			FSimPos Min;
			FSimPos Max;
			Rect.Bounds(1.0, Min, Max);
			const FIntPoint From = GroundCell(Min);
			const FIntPoint To = GroundCell(Max);
			for (int32 Y = FMath::Max(0, From.Y); Y <= FMath::Min(Layout.Height - 1, To.Y); ++Y)
			{
				for (int32 X = FMath::Max(0, From.X); X <= FMath::Min(OW - 1, To.X); ++X)
				{
					const FIntPoint P(X, Y);
					const int32 Index = Layout.ToIndex(P);
					const ESimZoneCell Kind = Layout.Cells[Index];
					const bool bOpen = Kind == ESimZoneCell::Ground || (bForce && Kind != ESimZoneCell::Covered && Layout.EntryAt(ZoneV(P)) == INDEX_NONE);
					if (bOpen && Layout.LotAt[Index] == INDEX_NONE && PieceCovers(Layout.Warp.Pieces[Lot.Piece], FSimPos(P), 0.3))
					{
						Layout.Cells[Index] = ESimZoneCell::Covered;
						CoverLot[GroundIndex(P)] = LotIndex;
					}
				}
			}
			return LotIndex;
		}

		/**
		 * A footprint for a blueprint along a street: its front edge's middle beside street point Index, on side Side (+1 the
		 * street's left, -1 its right; a rim's outside), Setback metres back from the paving, front to the street. Also where
		 * its front door's step is.
		 */
		FZoneRect FrontRect(const FZoneStreet& Street, int32 Index, int32 Side, const FSimBlueprint& Print, double Setback, FSimPos& OutDoorstep) const
		{
			const double Tile = SimGeo::TileSize;
			const FSimPos P = Street.Points[Index];
			const FSimPos Along = Street.Tangent(Index);
			FSimPos Normal = FSimPos(-Along.Y, Along.X) * static_cast<double>(Side);
			if (Street.bRim && (P - Street.RimCentre).Dot(Normal) < 0.0)
			{
				Normal = -Normal;
			}
			// Its +Y (the front) faces back at the street: +Y turned is -Normal.
			const double Angle = FMath::Atan2(Normal.X, -Normal.Y);
			const double HalfX = Print.Width * Tile * 0.5;
			const double HalfY = Print.Height * Tile * 0.5;
			const double FrontEdge = Street.HalfWidth + Tile * 0.5 + Setback;
			FZoneRect Rect = FZoneRect::Make(P + Normal * (FrontEdge + HalfY), Angle, HalfX, HalfY);
			const double DoorX = Print.Front.X != INDEX_NONE ? (Print.Front.X + 0.5) * Tile - HalfX : 0.0;
			OutDoorstep = Rect.Centre + Rect.AxisX * DoorX + Rect.AxisY * (HalfY + Tile * 0.5);
			return Rect;
		}

		/**
		 * Can a footprint go down: on the ground and in the town, over open ground only, clear of every other footprint by
		 * Pad metres (negative lets them touch), its door step clear and walkable, nobody else's door step under it?
		 */
		bool FitsRect(const FZoneRect& Rect, const FSimPos& Doorstep, double Pad)
		{
			const double Tile = SimGeo::TileSize;
			const FSimPos Corners[4] = { Rect.Centre + Rect.AxisX * Rect.HalfX + Rect.AxisY * Rect.HalfY, Rect.Centre - Rect.AxisX * Rect.HalfX + Rect.AxisY * Rect.HalfY,
				Rect.Centre - Rect.AxisX * Rect.HalfX - Rect.AxisY * Rect.HalfY, Rect.Centre + Rect.AxisX * Rect.HalfX - Rect.AxisY * Rect.HalfY };
			for (int32 Index = 0; Index < 4; ++Index)
			{
				if (!InTown(Corners[Index], -0.5) || !InTown((Corners[Index] + Corners[(Index + 1) % 4]) * 0.5, -0.5))
				{
					return false;
				}
			}
			FSimPos Min;
			FSimPos Max;
			Rect.Bounds(0.5, Min, Max);
			const FIntPoint From = GroundCell(Min);
			const FIntPoint To = GroundCell(Max);
			for (int32 Y = From.Y; Y <= To.Y; ++Y)
			{
				for (int32 X = From.X; X <= To.X; ++X)
				{
					const FIntPoint P(X, Y);
					if (!Rect.Contains(FSimPos(P), 0.3))
					{
						continue;
					}
					if (!OnGround(P))
					{
						return false;
					}
					const int32 Index = Layout.ToIndex(P);
					if (Layout.Cells[Index] != ESimZoneCell::Ground || Layout.LotAt[Index] != INDEX_NONE)
					{
						return false;
					}
				}
			}
			// The door step: on walkable ground, not under anyone.
			const FIntPoint Step = GroundCell(Doorstep);
			bool bStep = false;
			for (const FIntPoint& Dir : { FIntPoint(0, 0), FIntPoint(1, 0), FIntPoint(0, 1), FIntPoint(-1, 0), FIntPoint(0, -1) })
			{
				const FIntPoint P = Step + Dir;
				bStep = bStep || (OnGround(P) && !Rect.Contains(FSimPos(P), 0.3) && Layout.IsWalkable(ZoneV(P)) && Layout.LotAt[Layout.ToIndex(P)] == INDEX_NONE &&
					SimGeo::Distance(FSimPos(P), Doorstep) < 1.6);
			}
			if (!bStep)
			{
				return false;
			}
			Rect.Bounds(FMath::Max(0.0, Pad) + 1.5, Min, Max);
			const bool bBlocked = AnyRectNear(Min, Max, [this, &Rect, &Doorstep, Pad](int32 Index)
			{
				return Rect.Overlaps(Rects[Index], Pad) || Rects[Index].Contains(Doorstep, 1.0);
			});
			if (bBlocked)
			{
				return false;
			}
			return !CoversDoorstep(Rect, 1.0);
		}

		/** Puts a blueprint along a street if it fits there; the lot, or INDEX_NONE. */
		int32 TryFront(const FSimBuildingTemplate& Template, int32 Variant, int32 StreetIndex, int32 Index, int32 Side, int32 Location, double Pad)
		{
			const FSimBlueprint& Print = Template.Variants[Variant];
			if (Print.Front.X == INDEX_NONE)
			{
				return INDEX_NONE;
			}
			// The places stand right on their street; houses vary, as their quarter does.
			const FSimQuarterDef& Quarter = QuarterDefAt(Streets[StreetIndex].Points[Index]);
			const double Setback = Location != INDEX_NONE ? KindDef.SetbackMin
				: (Quarter.SetbackMax <= Quarter.SetbackMin ? Quarter.SetbackMin : Rng.Uniform(Quarter.SetbackMin, Quarter.SetbackMax));
			FSimPos Doorstep;
			const FZoneRect Rect = FrontRect(Streets[StreetIndex], Index, Side, Print, Setback, Doorstep);
			if (!FitsRect(Rect, Doorstep, Pad))
			{
				return INDEX_NONE;
			}
			const int32 LotIndex = LayPiece(Template, Variant, Rect, Location, false);
			if (LotIndex != INDEX_NONE)
			{
				AddDoorstep(Doorstep);
			}
			return LotIndex;
		}

		/**
		 * A place along the streets of generation MaxGeneration or less: nearest Near (with a little chance), or anywhere if
		 * null; only in quarter Quarter, unless that is INDEX_NONE.
		 */
		int32 PlaceAlong(const FSimBuildingTemplate& Template, int32 Location, const FSimPos* Near, int32 MaxGeneration, int32 Quarter = INDEX_NONE)
		{
			struct FSpot
			{
				double Score = 0.0;
				int32 Street = 0;
				int32 Index = 0;
				int32 Side = 1;
			};
			TArray<FSpot> Spots;
			for (int32 StreetIndex = 0; StreetIndex < Streets.Num(); ++StreetIndex)
			{
				const FZoneStreet& Street = Streets[StreetIndex];
				if (Street.Generation > MaxGeneration)
				{
					continue;
				}
				for (int32 Index = 2; Index + 2 < Street.Points.Num(); Index += 2)
				{
					if (Quarter != INDEX_NONE && Layout.QuarterOf(Street.Points[Index]) != Quarter)
					{
						continue;
					}
					for (int32 Side = -1; Side <= 1; Side += 2)
					{
						if (Street.bRim && Side < 0)
						{
							continue;
						}
						FSpot Spot;
						Spot.Street = StreetIndex;
						Spot.Index = Index;
						Spot.Side = Side;
						Spot.Score = Near ? SimGeo::Distance(Street.Points[Index], *Near) * 4.0 + Rng.Uniform(0.0, 18.0) : Rng.Uniform(0.0, 1000.0);
						Spots.Add(Spot);
					}
				}
			}
			Spots.Sort([](const FSpot& A, const FSpot& B) { return A.Score < B.Score; });
			TArray<int32> Variants;
			for (int32 Index = 0; Index < Template.Variants.Num(); ++Index)
			{
				Variants.Insert(Index, Rng.RangeInclusive(0, Variants.Num()));
			}
			const double Pad = 0.25;
			const int32 Tries = FMath::Min(Spots.Num(), Near ? 6000 : 400);
			for (int32 Try = 0; Try < Tries; ++Try)
			{
				for (const int32 Variant : Variants)
				{
					const int32 LotIndex = TryFront(Template, Variant, Spots[Try].Street, Spots[Try].Index, Spots[Try].Side, Location, Pad);
					if (LotIndex != INDEX_NONE)
					{
						return LotIndex;
					}
				}
			}
			return INDEX_NONE;
		}

		/**
		 * A filler house somewhere along the streets: every spot (both sides, every couple of metres) in a random order, each
		 * trying a house its quarter builds, till one fits.
		 */
		int32 PlaceAnywhere()
		{
			TArray<FIntVector> Spots;
			for (int32 StreetIndex = 0; StreetIndex < Streets.Num(); ++StreetIndex)
			{
				const FZoneStreet& Street = Streets[StreetIndex];
				for (int32 Index = 2; Index + 2 < Street.Points.Num(); Index += 2)
				{
					for (int32 Side = -1; Side <= 1; Side += 2)
					{
						if (!(Street.bRim && Side < 0))
						{
							Spots.Add(FIntVector(StreetIndex, Index, Side));
						}
					}
				}
			}
			for (int32 Index = Spots.Num() - 1; Index > 0; --Index)
			{
				Spots.Swap(Index, Rng.RangeInclusive(0, Index));
			}
			for (const FIntVector& Spot : Spots)
			{
				const FSimQuarterDef& Quarter = QuarterDefAt(Streets[Spot.X].Points[Spot.Y]);
				const FSimBuildingTemplate* Template = Quarter.Fill.Num() > 0 ? Rules.FindTemplate(Quarter.Fill[Rng.RangeInclusive(0, Quarter.Fill.Num() - 1)]) : nullptr;
				if (!Template)
				{
					continue;
				}
				const double Pad = Quarter.Gap.X * SimGeo::TileSize - 0.25;
				const int32 First = Rng.RangeInclusive(0, Template->Variants.Num() - 1);
				for (int32 Turn = 0; Turn < Template->Variants.Num(); ++Turn)
				{
					const int32 LotIndex = TryFront(*Template, (First + Turn) % Template->Variants.Num(), Spot.X, Spot.Y, Spot.Z, INDEX_NONE, Pad);
					if (LotIndex != INDEX_NONE)
					{
						return LotIndex;
					}
				}
			}
			return INDEX_NONE;
		}

		/**
		 * The last resort for a place (or a filler house, Location none): on open ground nearest the middle (a house anywhere),
		 * turned any way, with a lane carved from its door step to the nearest street.
		 */
		int32 PlaceApartWithLane(const FSimBuildingTemplate& Template, int32 Location)
		{
			const double Tile = SimGeo::TileSize;
			const int32 Variant = Rng.RangeInclusive(0, Template.Variants.Num() - 1);
			const FSimBlueprint& Print = Template.Variants[Variant];
			if (Print.Front.X == INDEX_NONE)
			{
				return INDEX_NONE;
			}
			struct FChoice
			{
				double Score = 0.0;
				FZoneRect Rect;
				FSimPos Step;
			};
			TArray<FChoice> Choices;
			// Every spot of the ground a cell apart, each of four ways round (slightly turned, so it isn't a grid).
			const double Room = FMath::Min(Print.Width, Print.Height) * Tile * 0.5;
			const double Skew = Rng.Uniform(-0.2, 0.2);
			for (int32 Try = 0; Try < 4 * OW * Layout.Height; ++Try)
			{
				const FSimPos At(Room + (Try / 4 % OW) * Tile, Room + (Try / 4 / OW) * Tile);
				if (At.X > GroundMetresX() - Room || At.Y > GroundMetresY() - Room)
				{
					continue;
				}
				const double Angle = (Try % 4) * UE_DOUBLE_PI * 0.5 + Skew;
				FChoice Choice;
				Choice.Rect = FZoneRect::Make(At, Angle, Print.Width * Tile * 0.5, Print.Height * Tile * 0.5);
				Choice.Step = Choice.Rect.Centre + Choice.Rect.AxisX * ((Print.Front.X + 0.5) * Tile - Choice.Rect.HalfX) + Choice.Rect.AxisY * (Choice.Rect.HalfY + Tile * 0.5);
				Choice.Score = Location != INDEX_NONE ? SimGeo::Distance(At, Centre) : Rng.Uniform(0.0, 1.0);
				if (FitsRect(Choice.Rect, Choice.Step, Tile - 0.25))
				{
					Choices.Add(Choice);
				}
			}
			Choices.Sort([](const FChoice& A, const FChoice& B) { return A.Score < B.Score; });
			// The nearest one a lane can be carved to (round the building, not through it).
			for (const FChoice& Choice : Choices)
			{
				// The lane starts on open ground at the door step, clear of the building.
				const FIntPoint StepCell = GroundCell(Choice.Step);
				if (!OnGround(StepCell) || !Layout.IsWalkable(ZoneV(StepCell)) || Layout.LotAt[Layout.ToIndex(StepCell)] != INDEX_NONE ||
					Choice.Rect.Contains(FSimPos(StepCell), 0.3))
				{
					continue;
				}
				if (!CarveToNetwork(StepCell, TArray<int32>(), nullptr, &Choice.Rect))
				{
					continue;
				}
				const int32 LotIndex = LayPiece(Template, Variant, Choice.Rect, Location, false);
				if (LotIndex != INDEX_NONE)
				{
					AddDoorstep(Choice.Step);
				}
				return LotIndex;
			}
			return INDEX_NONE;
		}

		// -- Streets --

		/** Paves a street: every ground cell whose middle is within its half width (open ground and ways in only). */
		void PaveStreet(const FZoneStreet& Street)
		{
			for (int32 Index = 0; Index + 1 < Street.Points.Num(); ++Index)
			{
				const FSimPos& A = Street.Points[Index];
				const FSimPos& B = Street.Points[Index + 1];
				const FIntPoint From = GroundCell(FSimPos(FMath::Min(A.X, B.X) - Street.HalfWidth, FMath::Min(A.Y, B.Y) - Street.HalfWidth));
				const FIntPoint To = GroundCell(FSimPos(FMath::Max(A.X, B.X) + Street.HalfWidth, FMath::Max(A.Y, B.Y) + Street.HalfWidth));
				for (int32 Y = FMath::Max(0, From.Y); Y <= FMath::Min(Layout.Height - 1, To.Y); ++Y)
				{
					for (int32 X = FMath::Max(0, From.X); X <= FMath::Min(OW - 1, To.X); ++X)
					{
						const int32 Cell = Layout.ToIndex(FIntPoint(X, Y));
						if (Layout.Cells[Cell] == ESimZoneCell::Ground && Layout.LotAt[Cell] == INDEX_NONE && ZoneSegmentDistance(FSimPos(FIntPoint(X, Y)), A, B) <= Street.HalfWidth)
						{
							Layout.Cells[Cell] = ESimZoneCell::Road;
						}
					}
				}
			}
		}

		/** Paving half width (metres) for a street of a generation. */
		double StreetHalfWidth(int32 Generation) const
		{
			const int32 Cells = Generation == 0 ? FMath::Clamp(KindDef.RoadWidth, 1, 3) : (Generation == 1 ? FMath::Max(1, KindDef.RoadWidth - 1) : 1);
			return (Cells * 0.5 + 0.22) * SimGeo::TileSize;
		}

		int32 AddStreet(FZoneStreet&& Street)
		{
			const int32 Index = Streets.Add(MoveTemp(Street));
			IndexStreet(Index);
			return Index;
		}

		/**
		 * Grows a street from Start heading Dir off street Parent: it wanders a little and runs until it meets another street
		 * (and joins it), a building, the wall or the edge, or reaches MaxLength. False (nothing added) if it came out too
		 * short.
		 */
		bool GrowStreet(const FSimPos& Start, const FSimPos& Dir, int32 Generation, int32 Parent, double MaxLength, double HalfWidth = -1.0)
		{
			FZoneStreet Street;
			Street.Generation = Generation;
			Street.HalfWidth = HalfWidth > 0.0 ? HalfWidth : StreetHalfWidth(Generation);
			Street.Points.Add(Start);
			double Heading = FMath::Atan2(Dir.Y, Dir.X);
			double Drift = 0.0;
			// (It winds and runs on as the quarter it starts in does.)
			const FSimQuarterDef& Quarter = QuarterDefAt(Start);
			const double MaxBend = Quarter.Bend * UE_DOUBLE_PI / 180.0 / 10.0;
			const double ClearOfParent = (Streets.IsValidIndex(Parent) ? Streets[Parent].HalfWidth : 0.0) + Street.HalfWidth + 3.0;
			double Travelled = 0.0;
			bool bJoined = false;
			while (Travelled < MaxLength)
			{
				Drift = FMath::Clamp(Drift + Rng.Uniform(-1.0, 1.0) * MaxBend * 0.4, -MaxBend, MaxBend);
				Heading += Drift * StreetStep;
				const FSimPos Next = Street.Points.Last() + FSimPos(FMath::Cos(Heading), FMath::Sin(Heading)) * StreetStep;
				Travelled += StreetStep;
				if (!InTown(Next, Street.HalfWidth + SimGeo::TileSize) || HitsLot(Next, Street.HalfWidth + 1.0))
				{
					break;
				}
				// Another street ahead: run into it and stop.
				FIntPoint Hit;
				if (NearStreet(Next, Street.HalfWidth + 1.5, Travelled < ClearOfParent ? Parent : INDEX_NONE, Hit))
				{
					Street.Points.Add(Streets[Hit.X].Points[Hit.Y]);
					bJoined = true;
					break;
				}
				Street.Points.Add(Next);
			}
			const double Length = (Street.Points.Num() - 1) * StreetStep;
			const double Shortest = bJoined ? FMath::Max(6.0, ClearOfParent + 2.0) : FMath::Max(12.0, Quarter.Block * SimGeo::TileSize * 0.6);
			if (Length < Shortest)
			{
				return false;
			}
			PaveStreet(Street);
			AddStreet(MoveTemp(Street));
			return true;
		}

		/**
		 * Branches of a generation's streets: along each side of each street, a side street roughly square to it wherever one
		 * will grow, then the next at least Block cells on (Branch percent of the chances taken). The streets in a random
		 * order, so no one street takes all the ground. bAnyParent: off every older street (a last round of lanes for
		 * houses that found no frontage).
		 */
		void Branch(int32 Generation, bool bAnyParent = false)
		{
			const double Tile = SimGeo::TileSize;
			TArray<int32> Parents;
			for (int32 StreetIndex = 0; StreetIndex < Streets.Num(); ++StreetIndex)
			{
				if (Streets[StreetIndex].Generation == Generation - 1 || (bAnyParent && Streets[StreetIndex].Generation < Generation))
				{
					Parents.Insert(StreetIndex, Rng.RangeInclusive(0, Parents.Num()));
				}
			}
			for (const int32 StreetIndex : Parents)
			{
				const int32 Count = Streets[StreetIndex].Points.Num();
				const double Length = (Count - 1) * StreetStep;
				const bool bRim = Streets[StreetIndex].bRim;
				for (int32 Side = -1; Side <= 1; Side += 2)
				{
					if (bRim && Side < 0)
					{
						continue;
					}
					double At = Whole.Block * Tile * Rng.Uniform(0.2, 0.6);
					while (At < Length - 6.0)
					{
						const int32 Index = FMath::Clamp(FMath::RoundToInt(At / StreetStep), 0, Count - 1);
						const FSimPos P = Streets[StreetIndex].Points[Index];
						// As often, as far apart and as many rounds deep as the quarter here builds them.
						const FSimQuarterDef& Quarter = QuarterDefAt(P);
						const double Spacing = Quarter.Block * Tile;
						const double MaxLength = Generation >= 2 ? Spacing * 2.5 : 1.0e9;
						if (At < 6.0 || (!bRim && InPlaza(P, 4.0)) || (!bAnyParent && Generation > Quarter.Lanes))
						{
							At += 3.0;
							continue;
						}
						if (Rng.RangeInclusive(1, 100) > Quarter.Branch)
						{
							At += Spacing * Rng.Uniform(0.8, 1.2);
							continue;
						}
						const FSimPos Along = Streets[StreetIndex].Tangent(Index);
						FSimPos Out = FSimPos(-Along.Y, Along.X) * static_cast<double>(Side);
						if (bRim && (P - Streets[StreetIndex].RimCentre).Dot(Out) < 0.0)
						{
							Out = -Out;
						}
						const FSimPos Dir = ZoneTurn(Out, Rng.Uniform(-25.0, 25.0) * UE_DOUBLE_PI / 180.0);
						At += GrowStreet(P, Dir, Generation, StreetIndex, MaxLength) ? Spacing * Rng.Uniform(0.8, 1.2) : 3.0;
					}
				}
			}
		}

		/** The main roads: from each way in, straight in a little, then curving to the plaza; one that meets another joins it. */
		void MainRoads()
		{
			const double Tile = SimGeo::TileSize;
			for (int32 EntryIndex = 0; EntryIndex < Layout.Entries.Num(); ++EntryIndex)
			{
				const FSimZoneEntry& Entry = Layout.Entries[EntryIndex];
				FSimPos Edge(0.0, 0.0);
				for (const FIntVector& Cell : Entry.Cells)
				{
					Edge += FSimPos(FIntPoint(Cell.X, Cell.Y));
				}
				Edge = Edge / FMath::Max(1, Entry.Cells.Num());
				const FSimPos In(Inward[EntryIndex].X, Inward[EntryIndex].Y);
				const FSimPos Gate = Edge + In * Rng.Uniform(8.0, 12.0);
				TArray<FSimPos> Through = { Edge - In * Tile, Edge, Gate };
				const double Span = SimGeo::Distance(Gate, Centre);
				const int32 Bends = FMath::Clamp(FMath::RoundToInt(Span / 30.0), 1, 10);
				const FSimPos Across = FSimPos(-(Centre - Gate).Y, (Centre - Gate).X).Normal();
				for (int32 Bend = 1; Bend < Bends; ++Bend)
				{
					const double T = static_cast<double>(Bend) / Bends;
					const double Swing = FMath::Min(12.0, Span / Bends * 0.3) * Rng.Uniform(-1.0, 1.0);
					FSimPos P = Gate + (Centre - Gate) * T + Across * Swing;
					P.X = FMath::Clamp(P.X, Tile * 4.0, GroundMetresX() - Tile * 4.0);
					P.Y = FMath::Clamp(P.Y, Tile * 4.0, GroundMetresY() - Tile * 4.0);
					Through.Add(P);
				}
				Through.Add(Centre);
				FZoneStreet Road;
				Road.Generation = 0;
				Road.HalfWidth = StreetHalfWidth(0);
				const TArray<FSimPos> Line = ZoneSmoothLine(Through);
				for (int32 Index = 0; Index < Line.Num(); ++Index)
				{
					Road.Points.Add(Line[Index]);
					FIntPoint Hit;
					const double Travelled = Index * StreetStep;
					if (Travelled > 16.0 && !InPlaza(Line[Index], 2.0) && NearStreet(Line[Index], Road.HalfWidth + 0.5, INDEX_NONE, Hit) && !Streets[Hit.X].bRim)
					{
						// Met an earlier main road: join it there.
						Road.Points.Add(Streets[Hit.X].Points[Hit.Y]);
						break;
					}
				}
				PaveStreet(Road);
				RoadLines.Add(ToCells(Road, 2));
				AddStreet(MoveTemp(Road));
			}
		}

		/** A street's ground cells, one after another, from Skip cells in (sewers run under them). */
		TArray<FIntPoint> ToCells(const FZoneStreet& Street, int32 Skip) const
		{
			TArray<FIntPoint> Cells;
			for (const FSimPos& P : Street.Points)
			{
				const FIntPoint Cell = GroundCell(P);
				if (!OnGround(Cell) || (Cells.Num() > 0 && Cells.Last() == Cell))
				{
					continue;
				}
				// Four-way joined (a tunnel can't be walked corner to corner).
				if (Cells.Num() > 0 && Cells.Last().X != Cell.X && Cells.Last().Y != Cell.Y)
				{
					const FIntPoint A(Cell.X, Cells.Last().Y);
					const FIntPoint B(Cells.Last().X, Cell.Y);
					Cells.Add(SimGeo::Distance(FSimPos(A), P) < SimGeo::Distance(FSimPos(B), P) ? A : B);
				}
				Cells.Add(Cell);
			}
			if (Cells.Num() > Skip)
			{
				Cells.RemoveAt(0, Skip);
			}
			return Cells;
		}

		/** The ring wall's cells (a fence or a wall), broken where the roads go through. */
		void BuildRing()
		{
			const double Step = 0.3;
			const double Around = 2.0 * UE_DOUBLE_PI * FMath::Max(RingHalf.X, RingHalf.Y);
			const int32 Samples = FMath::Max(64, FMath::CeilToInt(Around / Step));
			FIntPoint Last = FIntPoint::NoneValue;
			auto Put = [this](const FIntPoint& Cell)
			{
				if (!OnGround(Cell))
				{
					return;
				}
				const int32 Index = Layout.ToIndex(Cell);
				if (Layout.Cells[Index] == ESimZoneCell::Ground && Layout.LotAt[Index] == INDEX_NONE)
				{
					Layout.Cells[Index] = KindDef.Ring;
				}
			};
			for (int32 Sample = 0; Sample <= Samples; ++Sample)
			{
				const double Angle = 2.0 * UE_DOUBLE_PI * Sample / Samples;
				const FSimPos P = RingCentre + FSimPos(FMath::Cos(Angle), FMath::Sin(Angle)) * RingAt(Angle);
				const FIntPoint Cell = GroundCell(P);
				if (Cell == Last)
				{
					continue;
				}
				// Four-way joined, so the wall has no diagonal chinks.
				if (Last != FIntPoint::NoneValue && Last.X != Cell.X && Last.Y != Cell.Y)
				{
					const FIntPoint A(Cell.X, Last.Y);
					const FIntPoint B(Last.X, Cell.Y);
					Put(SimGeo::Distance(FSimPos(A), P) < SimGeo::Distance(FSimPos(B), P) ? A : B);
				}
				Put(Cell);
				Last = Cell;
			}
		}

		/** The gate (the exit place) where the main road crosses the ring wall, turned to face out along the road. */
		bool PlaceGate(const FSimBuildingTemplate& Template)
		{
			const int32 Main = MainEntry();
			if (!Streets.IsValidIndex(Main))
			{
				return false;
			}
			const FZoneStreet& Road = Streets[Main];
			for (int32 Index = 2; Index + 2 < Road.Points.Num(); ++Index)
			{
				if (!InsideRing(Road.Points[Index], 0.0))
				{
					continue;
				}
				const FSimPos Out = -Road.Tangent(Index);
				const int32 Variant = Rng.RangeInclusive(0, Template.Variants.Num() - 1);
				const FSimBlueprint& Print = Template.Variants[Variant];
				// Its +Y (the side that faces out of the map) along the road outwards.
				const double Angle = FMath::Atan2(-Out.X, Out.Y);
				const FZoneRect Rect = FZoneRect::Make(Road.Points[Index], Angle, Print.Width * SimGeo::TileSize * 0.5, Print.Height * SimGeo::TileSize * 0.5);
				return LayPiece(Template, Variant, Rect, 0, true) != INDEX_NONE;
			}
			return false;
		}

		// -- Quarters --

		/**
		 * Splits the settlement into quarters: seeds spread over the town (more on a bigger map, about one per QuarterSize
		 * across), each ground cell to its nearest seed by a wobbly distance so the borders wander. Each is a kind of quarter:
		 * first one of each kind that some place of the area belongs in, then by weight (a district whose name has one of a
		 * kind's words takes mostly that kind), seldom the same kind as its nearest neighbour.
		 */
		void MakeQuarters(const FSimArea& Area)
		{
			// The whole settlement's own settings: for points outside every quarter, and settlements without them.
			Whole.Block = KindDef.Block;
			Whole.Lanes = KindDef.Lanes;
			Whole.Branch = KindDef.Branch;
			Whole.Bend = KindDef.Bend;
			Whole.Gap = KindDef.Gap;
			Whole.SetbackMin = KindDef.SetbackMin;
			Whole.SetbackMax = KindDef.SetbackMax;
			Whole.Fill = KindDef.Fill;
			Whole.Rows = KindDef.Rows;
			Whole.RowPercent = KindDef.RowPercent;
			Layout.Quarters.Reset();
			Layout.QuarterAt.Reset();
			QuarterDefs.Reset();
			if (KindDef.Quarters.Num() == 0)
			{
				return;
			}
			const double Size = KindDef.QuarterSize;
			const double Land = KindDef.bRing ? UE_DOUBLE_PI * RingHalf.X * RingHalf.Y * 0.9 : (GroundMetresX() - 6.0) * (GroundMetresY() - 6.0);
			const int32 Count = FMath::Clamp(FMath::RoundToInt(Land / (Size * Size)), 2, 24);
			// Seeds: each the best of a few tries, farthest from the others and from the main square.
			TArray<FSimPos> Seeds;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				FSimPos Best = Centre;
				double BestGap = -1.0;
				for (int32 Try = 0; Try < 24; ++Try)
				{
					const FSimPos P(Rng.Uniform(0.0, GroundMetresX()), Rng.Uniform(0.0, GroundMetresY()));
					if (!InTown(P, 3.0))
					{
						continue;
					}
					double Gap = SimGeo::Distance(P, Centre) * 1.5;
					for (const FSimPos& Seed : Seeds)
					{
						Gap = FMath::Min(Gap, SimGeo::Distance(P, Seed));
					}
					if (Gap > BestGap)
					{
						BestGap = Gap;
						Best = P;
					}
				}
				Seeds.Add(Best);
			}
			// Their kinds: what the places need, then by weight.
			TArray<double> Weights;
			for (const FSimQuarterDef& Def : KindDef.Quarters)
			{
				double Weight = Def.Weight;
				for (const FString& Word : Def.Districts)
				{
					if (Area.Name.Contains(Word))
					{
						Weight *= 6.0;
						break;
					}
				}
				Weights.Add(Weight);
			}
			TArray<int32> Kinds;
			Kinds.Init(INDEX_NONE, Count);
			TArray<int32> Needed;
			for (int32 DefIndex = 0; DefIndex < KindDef.Quarters.Num(); ++DefIndex)
			{
				const bool bNeeded = Area.Locations.ContainsByPredicate([this, DefIndex](const FSimAreaLocation& Place)
				{
					return Place.Index != 0 && KindDef.Quarters[DefIndex].Places.Contains(Place.Id);
				});
				if (bNeeded)
				{
					Needed.Insert(DefIndex, Rng.RangeInclusive(0, Needed.Num()));
				}
			}
			TArray<int32> SeedOrder;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				SeedOrder.Insert(Index, Rng.RangeInclusive(0, SeedOrder.Num()));
			}
			for (int32 Index = 0; Index < Needed.Num() && Index < Count; ++Index)
			{
				Kinds[SeedOrder[Index]] = Needed[Index];
			}
			double Total = 0.0;
			for (const double Weight : Weights)
			{
				Total += Weight;
			}
			for (const int32 Seed : SeedOrder)
			{
				if (Kinds[Seed] != INDEX_NONE)
				{
					continue;
				}
				// The nearest seed with a kind already: try not to repeat it.
				int32 Neighbour = INDEX_NONE;
				for (int32 Other = 0; Other < Count; ++Other)
				{
					if (Other != Seed && Kinds[Other] != INDEX_NONE && (Neighbour == INDEX_NONE || SimGeo::Distance(Seeds[Seed], Seeds[Other]) < SimGeo::Distance(Seeds[Seed], Seeds[Neighbour])))
					{
						Neighbour = Other;
					}
				}
				for (int32 Try = 0; Try < 3 && (Kinds[Seed] == INDEX_NONE || (Neighbour != INDEX_NONE && Kinds[Seed] == Kinds[Neighbour])); ++Try)
				{
					double Roll = Rng.Uniform(0.0, FMath::Max(Total, 0.001));
					Kinds[Seed] = 0;
					for (int32 DefIndex = 0; DefIndex < Weights.Num(); ++DefIndex)
					{
						Roll -= Weights[DefIndex];
						if (Roll <= 0.0)
						{
							Kinds[Seed] = DefIndex;
							break;
						}
					}
				}
			}
			// Their names: each kind's in turn, then again as Old, New, Upper... (a big city has many of one kind).
			TArray<int32> Used;
			Used.Init(0, KindDef.Quarters.Num());
			TArray<TArray<int32>> NameOrders;
			for (const FSimQuarterDef& Def : KindDef.Quarters)
			{
				TArray<int32> Names;
				for (int32 Index = 0; Index < Def.Names.Num(); ++Index)
				{
					Names.Insert(Index, Rng.RangeInclusive(0, Names.Num()));
				}
				NameOrders.Add(Names);
			}
			static const TCHAR* const Again[] = { TEXT("Old"), TEXT("New"), TEXT("Upper"), TEXT("Lower"), TEXT("Little"), TEXT("Great"), TEXT("Far"), TEXT("Near") };
			for (int32 Index = 0; Index < Count; ++Index)
			{
				const FSimQuarterDef& Def = KindDef.Quarters[Kinds[Index]];
				const int32 Nth = Used[Kinds[Index]]++;
				FString Name = Def.Names[NameOrders[Kinds[Index]][Nth % Def.Names.Num()]];
				const int32 Round = Nth / Def.Names.Num();
				if (Round > 0)
				{
					// "the Warrens" again: "the Old Warrens"; "Highgate": "Old Highgate".
					const TCHAR* const Word = Again[(Round - 1) % UE_ARRAY_COUNT(Again)];
					Name = Name.StartsWith(TEXT("the ")) ? FString::Printf(TEXT("the %s %s"), Word, *Name.Mid(4)) : FString::Printf(TEXT("%s %s"), Word, *Name);
				}
				FSimZoneQuarter Quarter;
				Quarter.Kind = Def.Quarter;
				Quarter.Name = Name;
				Quarter.Centre = Seeds[Index];
				Layout.Quarters.Add(Quarter);
				QuarterDefs.Add(&Def);
			}
			// Each ground cell to its nearest seed, the distance wobbled by long waves so the borders wander.
			const double Wave = 2.0 * UE_DOUBLE_PI / (Size * 0.9);
			const double Phases[3] = { Rng.Uniform(0.0, 6.3), Rng.Uniform(0.0, 6.3), Rng.Uniform(0.0, 6.3) };
			Layout.QuarterAt.Init(INDEX_NONE, OW * Layout.Height);
			for (int32 Y = 0; Y < Layout.Height; ++Y)
			{
				for (int32 X = 0; X < OW; ++X)
				{
					const FSimPos P(FIntPoint(X, Y));
					int32 Best = INDEX_NONE;
					double BestDistance = 0.0;
					for (int32 Index = 0; Index < Count; ++Index)
					{
						const FSimPos D = P - Seeds[Index];
						const double Wobble = Size * 0.1 * (FMath::Sin(P.X * Wave + Phases[0] + Index) + FMath::Sin(P.Y * Wave * 1.3 + Phases[1] - Index)
							+ FMath::Sin((P.X + P.Y) * Wave * 0.7 + Phases[2] + Index * 2.0));
						const double Distance = D.Size() + Wobble;
						if (Best == INDEX_NONE || Distance < BestDistance)
						{
							Best = Index;
							BestDistance = Distance;
						}
					}
					Layout.QuarterAt[GroundIndex(FIntPoint(X, Y))] = Best;
				}
			}
		}

		/**
		 * Every quarter reached by a street of its own: its square (round its middle where it has room, clear of the main
		 * square, inside the town; paved later with the main one) or else its high street through its middle, joined to the
		 * nearest main road. Frontage like the main roads, and side streets grow off it, so no quarter is left empty.
		 */
		void QuarterStreets()
		{
			const double Tile = SimGeo::TileSize;
			for (int32 Index = 0; Index < Layout.Quarters.Num(); ++Index)
			{
				FSimZoneQuarter& Quarter = Layout.Quarters[Index];
				const int32 Cells = QuarterDefs[Index]->Square;
				FZonePlaza Plaza;
				Plaza.Radius = Cells * Tile * Rng.Uniform(0.9, 1.1);
				Plaza.Wobble[0] = Rng.Uniform(0.05, 0.16);
				Plaza.Wobble[1] = Rng.Uniform(0.0, 6.3);
				Plaza.Wobble[2] = Rng.Uniform(0.0, 0.08);
				Plaza.Wobble[3] = Rng.Uniform(0.0, 6.3);
				// Its middle: the quarter's, moved in toward the main square until it is clear of the wall and the edge.
				bool bFits = false;
				for (int32 Step = 0; Step <= 8 && !bFits && Cells > 0; ++Step)
				{
					Plaza.Centre = Quarter.Centre + (Centre - Quarter.Centre) * (Step * 0.06);
					bFits = InTown(Plaza.Centre, Plaza.Radius * 1.2 + 6.0) && SimGeo::Distance(Plaza.Centre, Centre) > PlazaRimAt(0.0) * 1.2 + Plaza.Radius * 1.2 + 12.0
						&& Layout.QuarterOf(Plaza.Centre) == Index;
					for (int32 Other = 1; Other < Plazas.Num() && bFits; ++Other)
					{
						bFits = SimGeo::Distance(Plaza.Centre, Plazas[Other].Centre) > Plazas[Other].Radius * 1.2 + Plaza.Radius * 1.2 + 12.0;
					}
				}
				// No room for a square: a high street through the quarter's middle instead (if no main road passes near it).
				const FSimPos Hub = bFits ? Plaza.Centre : Quarter.Centre;
				// To the nearest point of a main road (not right at its gate end).
				FIntPoint Target = FIntPoint::NoneValue;
				double Nearest = 0.0;
				for (int32 StreetIndex = 0; StreetIndex < Streets.Num(); ++StreetIndex)
				{
					const FZoneStreet& Street = Streets[StreetIndex];
					if (Street.Generation != 0 || Street.bRim)
					{
						continue;
					}
					for (int32 Point = 0; Point < Street.Points.Num(); Point += 2)
					{
						const double Distance = SimGeo::Distance(Street.Points[Point], Hub);
						if (InTown(Street.Points[Point], 4.0) && (Target == FIntPoint::NoneValue || Distance < Nearest))
						{
							Target = FIntPoint(StreetIndex, Point);
							Nearest = Distance;
						}
					}
				}
				if (Target == FIntPoint::NoneValue || (!bFits && Nearest < KindDef.QuarterSize * 0.3))
				{
					continue;
				}
				FZoneStreet Street;
				Street.Generation = 0;
				Street.HalfWidth = StreetHalfWidth(1);
				const FSimPos To = Streets[Target.X].Points[Target.Y];
				const FSimPos Across = FSimPos(-(To - Hub).Y, (To - Hub).X).Normal();
				const FSimPos Bend = (Hub + To) * 0.5 + Across * (FMath::Min(8.0, Nearest * 0.2) * Rng.Uniform(-1.0, 1.0));
				if (bFits)
				{
					Quarter.Centre = Plaza.Centre;
					Quarter.SquareRadius = Plaza.Radius;
					Plazas.Add(Plaza);
					if (Nearest <= Plaza.Radius + 1.0)
					{
						continue;
					}
					Street.Points = ZoneSmoothLine({ Hub, Bend, To });
				}
				else
				{
					// On through the middle and out the far side, as far as the town goes (inside the wall).
					const FSimPos Away = ZoneTurn((Hub - To).Normal(), Rng.Uniform(-20.0, 20.0) * UE_DOUBLE_PI / 180.0);
					double Run = 0.0;
					while (Run < KindDef.QuarterSize * 0.4 && InTown(Hub + Away * (Run + 3.0), Street.HalfWidth + 3.0))
					{
						Run += 3.0;
					}
					Street.Points = ZoneSmoothLine(Run > 3.0 ? TArray<FSimPos>({ To, Bend, Hub, Hub + Away * Run }) : TArray<FSimPos>({ To, Bend, Hub }));
					// (Anything of it outside the town is left off: the wall can't have a hole.)
					while (Street.Points.Num() > 1 && !InTown(Street.Points.Last(), Street.HalfWidth + 1.0))
					{
						Street.Points.Pop();
					}
				}
				if (Street.Points.Num() > 1)
				{
					PaveStreet(Street);
					AddStreet(MoveTemp(Street));
				}
			}
		}

		/** The quarter an area place belongs in (the nearest of that kind to the main square), or INDEX_NONE. */
		int32 QuarterFor(FName PlaceId) const
		{
			int32 Best = INDEX_NONE;
			for (int32 Index = 0; Index < Layout.Quarters.Num(); ++Index)
			{
				if (QuarterDefs[Index]->Places.Contains(PlaceId)
					&& (Best == INDEX_NONE || SimGeo::Distance(Layout.Quarters[Index].Centre, Centre) < SimGeo::Distance(Layout.Quarters[Best].Centre, Centre)))
				{
					Best = Index;
				}
			}
			return Best;
		}

		/** Lays out a settlement on its street graph. */
		void Settlement(const FSimArea& Area)
		{
			const double Tile = SimGeo::TileSize;
			CoverLot.Init(INDEX_NONE, OW * Layout.Height);
			StreetBucketsX = FMath::Max(1, FMath::CeilToInt(GroundMetresX() / StreetBucket));
			StreetBuckets.SetNum(StreetBucketsX * FMath::Max(1, FMath::CeilToInt(GroundMetresY() / StreetBucket)));
			RectBucketsX = FMath::Max(1, FMath::CeilToInt(GroundMetresX() / RectBucket));
			RectBuckets.SetNum(RectBucketsX * FMath::Max(1, FMath::CeilToInt(GroundMetresY() / RectBucket)));
			DoorBuckets.SetNum(RectBuckets.Num());
			AtlasAt = FIntPoint(OW + 2, 1);
			AtlasColumn = 0;
			Layout.Warp.IndexPieces(Layout.Width, Layout.Height);

			// The plaza: off the middle a little, big enough for the square's blueprint.
			Middle = FIntPoint(OW / 2 + Rng.RangeInclusive(-2, 2), Layout.Height / 2 + Rng.RangeInclusive(-2, 2));
			Centre = FSimPos(Middle);
			const FSimBuildingTemplate* SquareTemplate = nullptr;
			int32 SquarePlace = INDEX_NONE;
			for (const FSimAreaLocation& Place : Area.Locations)
			{
				const FSimBuildingTemplate* Template = Rules.TemplateFor(Place.Id);
				if (Place.Index != 0 && Template && Template->Anchor == ESimLotAnchor::Center && !SquareTemplate)
				{
					SquareTemplate = Template;
					SquarePlace = Place.Index;
				}
			}
			const int32 SquareVariant = SquareTemplate ? Rng.RangeInclusive(0, SquareTemplate->Variants.Num() - 1) : 0;
			FZonePlaza Main;
			Main.Centre = Centre;
			Main.Radius = KindDef.Plaza * Tile * Rng.Uniform(0.9, 1.1);
			if (SquareTemplate)
			{
				// (The square's corners may stand a little past the rim: it is paved itself.)
				const FSimBlueprint& Print = SquareTemplate->Variants[SquareVariant];
				Main.Radius = FMath::Max(Main.Radius, FSimPos(Print.Width * 0.5, Print.Height * 0.5).Size() * Tile * 0.8);
			}
			Main.Wobble[0] = Rng.Uniform(0.05, 0.16);
			Main.Wobble[1] = Rng.Uniform(0.0, 6.3);
			Main.Wobble[2] = Rng.Uniform(0.0, 0.08);
			Main.Wobble[3] = Rng.Uniform(0.0, 6.3);
			Plazas.Reset();
			Plazas.Add(Main);
			// The ring: a rounded box in from the edge, room for the gate outside it.
			if (KindDef.bRing)
			{
				RingCentre = FSimPos(GroundMetresX() * 0.5, GroundMetresY() * 0.5);
				RingHalf = FSimPos(GroundMetresX() * 0.5 - Tile * 3.0, GroundMetresY() * 0.5 - Tile * 3.0);
				RingWobble = { Rng.Uniform(0.955, 0.97), Rng.Uniform(0.01, 0.02), Rng.Uniform(0.0, 6.3), Rng.Uniform(0.005, 0.01), Rng.Uniform(0.0, 6.3) };
			}
			// The quarters, each with its own character.
			MakeQuarters(Area);

			// Main roads to the plaza and the quarters' own squares off them, then the squares themselves (their rims are
			// frontage), then the wall round them.
			MainRoads();
			QuarterStreets();
			for (int32 Y = 0; Y < Layout.Height; ++Y)
			{
				for (int32 X = 0; X < OW; ++X)
				{
					const FIntPoint P(X, Y);
					if (InPlaza(FSimPos(P), 0.0) && Layout.At(P) == ESimZoneCell::Ground)
					{
						Layout.Cells[Layout.ToIndex(P)] = ESimZoneCell::Road;
					}
				}
			}
			int32 RimIndex = INDEX_NONE;
			for (const FZonePlaza& Plaza : Plazas)
			{
				FZoneStreet Rim;
				Rim.bRim = true;
				Rim.Generation = 0;
				Rim.RimCentre = Plaza.Centre;
				const int32 RimPoints = FMath::Max(24, FMath::CeilToInt(2.0 * UE_DOUBLE_PI * Plaza.Radius / StreetStep));
				for (int32 Index = 0; Index < RimPoints; ++Index)
				{
					const double Angle = 2.0 * UE_DOUBLE_PI * Index / RimPoints;
					Rim.Points.Add(Plaza.Centre + FSimPos(FMath::Cos(Angle), FMath::Sin(Angle)) * Plaza.RimAt(Angle));
				}
				const int32 Added = AddStreet(MoveTemp(Rim));
				RimIndex = RimIndex == INDEX_NONE ? Added : RimIndex;
			}
			if (KindDef.bRing)
			{
				BuildRing();
			}
			// Streets out from the plaza toward the sides no road comes in from, so the town fills its ground: as wide as a
			// side street, but frontage for the places like a main road.
			for (const FIntPoint& Side : ZoneDirs4)
			{
				if (Inward.Contains(FIntPoint(-Side.X, -Side.Y)) || Rng.RangeInclusive(1, 100) > 85)
				{
					continue;
				}
				const FSimPos Dir = ZoneTurn(FSimPos(Side.X, Side.Y), Rng.Uniform(-15.0, 15.0) * UE_DOUBLE_PI / 180.0);
				const double Angle = FMath::Atan2(Dir.Y, Dir.X);
				const int32 Before = Streets.Num();
				if (GrowStreet(Centre + Dir * PlazaRimAt(Angle), Dir, 0, RimIndex, 1.0e9, StreetHalfWidth(1)))
				{
					RoadLines.Add(ToCells(Streets[Before], 0));
				}
			}

			// The exit place at the main entry (the gate in the wall), the square on the plaza.
			const FSimBuildingTemplate* ExitTemplate = Area.Locations.Num() > 0 ? Rules.TemplateFor(Area.Locations[0].Id) : nullptr;
			if (ExitTemplate && !(KindDef.bRing && PlaceGate(*ExitTemplate)))
			{
				PlaceExit(*ExitTemplate, 0);
				const FSimZoneLot& Exit = Layout.Lots.Last();
				AddRect(FZoneRect::Make(FSimPos((Exit.Min.X + Exit.Size.X * 0.5) * Tile, (Exit.Min.Y + Exit.Size.Y * 0.5) * Tile), 0.0, Exit.Size.X * Tile * 0.5,
					Exit.Size.Y * Tile * 0.5), Layout.Lots.Num() - 1);
			}
			if (SquareTemplate)
			{
				const FSimBlueprint& Print = SquareTemplate->Variants[SquareVariant];
				const int32 Square = Stamp(*SquareTemplate, SquareVariant, 0, Middle - FIntPoint(Print.Width / 2, Print.Height / 2), SquarePlace);
				const FSimZoneLot& Lot = Layout.Lots[Square];
				AddRect(FZoneRect::Make(FSimPos((Lot.Min.X + Lot.Size.X * 0.5) * Tile, (Lot.Min.Y + Lot.Size.Y * 0.5) * Tile), 0.0, Lot.Size.X * Tile * 0.5,
					Lot.Size.Y * Tile * 0.5), Square);
			}

			// The places along the main roads and round the squares (in their own quarter, if they have one; a big town spreads
			// the rest out), before the side streets take the ground; what doesn't fit there goes along the side streets after.
			const bool bSpread = FMath::Min(OW, Layout.Height) >= 96;
			TArray<int32> Later;
			// The biggest first, while there is frontage to choose from.
			TArray<int32> Order;
			TArray<int32> Footprints;
			for (const FSimAreaLocation& Place : Area.Locations)
			{
				const FSimBuildingTemplate* Template = Rules.TemplateFor(Place.Id);
				Order.Add(Order.Num());
				Footprints.Add(Template && Template->Variants.Num() > 0 ? Template->Variants[0].Width * Template->Variants[0].Height : 0);
			}
			Order.StableSort([&Footprints](int32 A, int32 B) { return Footprints[A] > Footprints[B]; });
			for (const int32 Slot : Order)
			{
				const FSimAreaLocation& Place = Area.Locations[Slot];
				const FSimBuildingTemplate* Template = Rules.TemplateFor(Place.Id);
				if (Place.Index == 0 || Place.Index == SquarePlace || !Template)
				{
					continue;
				}
				const int32 Quarter = QuarterFor(Place.Id);
				FSimPos Near = Quarter != INDEX_NONE ? Layout.Quarters[Quarter].Centre : Centre;
				if (bSpread && Quarter == INDEX_NONE)
				{
					Near += FSimPos(Rng.Uniform(-1.0, 1.0) * GroundMetresX() / 3.0, Rng.Uniform(-1.0, 1.0) * GroundMetresY() / 3.0);
				}
				if (PlaceAlong(*Template, Place.Index, &Near, 0, Quarter) == INDEX_NONE)
				{
					Later.Add(Place.Index);
				}
			}
			// Side streets off the main roads and the squares, lanes off those, and so on (as many rounds as the quarter
			// with the most).
			int32 Rounds = Whole.Lanes;
			for (const FSimQuarterDef* Def : QuarterDefs)
			{
				Rounds = FMath::Max(Rounds, Def->Lanes);
			}
			for (int32 Generation = 1; Generation <= Rounds; ++Generation)
			{
				Branch(Generation);
			}
			for (const FZoneStreet& Street : Streets)
			{
				if (Street.Generation == 1 && !Street.bRim)
				{
					RoadLines.Add(ToCells(Street, 0));
				}
			}
			for (const int32 PlaceIndex : Later)
			{
				const FSimAreaLocation& Place = Area.Locations[PlaceIndex];
				const FSimBuildingTemplate* Template = Rules.TemplateFor(Place.Id);
				const int32 Quarter = QuarterFor(Place.Id);
				const FSimPos Near = Quarter != INDEX_NONE ? Layout.Quarters[Quarter].Centre : Centre;
				if ((Quarter == INDEX_NONE || PlaceAlong(*Template, PlaceIndex, &Near, 99, Quarter) == INDEX_NONE) && PlaceAlong(*Template, PlaceIndex, &Near, 99) == INDEX_NONE
					&& PlaceApartWithLane(*Template, PlaceIndex) == INDEX_NONE)
				{
					Errors.Add(FString::Printf(TEXT("%s: no room for %s"), *Area.Name, *Place.Id.ToString()));
				}
			}

			// Rows of buildings along the streets of dense settlements and quarters, then filler houses wherever they fit,
			// each the kind its quarter builds; if some didn't fit, one more round of lanes for them.
			FillRows();
			bool bAnyFill = Whole.Fill.Num() > 0;
			for (const FSimQuarterDef* Def : QuarterDefs)
			{
				bAnyFill = bAnyFill || Def->Fill.Num() > 0;
			}
			const int32 FillCount = bAnyFill ? Rng.RangeInclusive(KindDef.FillMin, KindDef.FillMax) : 0;
			int32 Unplaced = 0;
			for (int32 Fill = 0; Fill < FillCount; ++Fill)
			{
				Unplaced += PlaceAnywhere() == INDEX_NONE ? 1 : 0;
			}
			if (Unplaced > 0)
			{
				Branch(Rounds + 1, true);
				for (int32 Fill = 0; Fill < Unplaced; ++Fill)
				{
					// (Down a lane of its own, failing all else; a house that still has no room is left out.)
					const TArray<FName>& Kinds = Whole.Fill.Num() > 0 ? Whole.Fill : KindDef.Quarters[0].Fill;
					const FSimBuildingTemplate* Template = Kinds.Num() > 0 ? Rules.FindTemplate(Kinds[Rng.RangeInclusive(0, Kinds.Num() - 1)]) : nullptr;
					if (PlaceAnywhere() == INDEX_NONE && Template)
					{
						PlaceApartWithLane(*Template, INDEX_NONE);
					}
				}
			}
			// The atlas no wider than it needs to be; then each turned building's doors and open edges to the street.
			ResizePlan(FMath::Max(OW, AtlasAt.X + AtlasColumn + 2));
			Thresholds();

			// Trees on open ground, clear of roads and lots.
			for (int32 Y = 1; Y < Layout.Height - 1; ++Y)
			{
				for (int32 X = 1; X < OW - 1; ++X)
				{
					const int32 Index = Layout.ToIndex(FIntPoint(X, Y));
					if (Layout.Cells[Index] != ESimZoneCell::Ground || Layout.LotAt[Index] != INDEX_NONE || Layout.LinkAtCell(ZoneV(FIntPoint(X, Y))) != INDEX_NONE)
					{
						continue;
					}
					bool bClear = true;
					for (const FIntPoint& Dir : ZoneDirs8)
					{
						const int32 N = Layout.ToIndex(FIntPoint(X, Y) + Dir);
						bClear = bClear && (Layout.Cells[N] == ESimZoneCell::Ground || Layout.Cells[N] == ESimZoneCell::Tree) && Layout.LotAt[N] == INDEX_NONE;
					}
					if (bClear && Rng.RangeInclusive(1, 100) <= KindDef.Trees)
					{
						Layout.Cells[Index] = ESimZoneCell::Tree;
					}
				}
			}
		}

		/**
		 * Dense settlements and quarters: row buildings along both sides of every street, one after another, each the kind
		 * the quarter at that point of the street builds (its rows, RowPercent of its frontage, Gap apart; none where it
		 * builds no rows).
		 */
		void FillRows()
		{
			const double Tile = SimGeo::TileSize;
			for (int32 StreetIndex = 0; StreetIndex < Streets.Num(); ++StreetIndex)
			{
				const int32 Count = Streets[StreetIndex].Points.Num();
				const double Length = (Count - 1) * StreetStep;
				for (int32 Side = -1; Side <= 1; Side += 2)
				{
					if (Streets[StreetIndex].bRim && Side < 0)
					{
						continue;
					}
					double Cursor = 3.0;
					while (Cursor < Length - 3.0)
					{
						const FSimQuarterDef& Quarter = QuarterDefAt(Streets[StreetIndex].Points[FMath::Clamp(FMath::RoundToInt(Cursor / StreetStep), 0, Count - 1)]);
						if (Quarter.Rows.Num() == 0 || Rng.RangeInclusive(1, 100) > Quarter.RowPercent)
						{
							Cursor += Tile * 2.0;
							continue;
						}
						const FSimBuildingTemplate* Template = Rules.FindTemplate(Quarter.Rows[Rng.RangeInclusive(0, Quarter.Rows.Num() - 1)]);
						if (!Template)
						{
							Cursor += Tile * 2.0;
							continue;
						}
						const int32 Variant = Rng.RangeInclusive(0, Template->Variants.Num() - 1);
						const double Wide = Template->Variants[Variant].Width * Tile;
						const int32 Index = FMath::RoundToInt((Cursor + Wide * 0.5) / StreetStep);
						if (Index + 1 >= Count)
						{
							break;
						}
						if (TryFront(*Template, Variant, StreetIndex, Index, Side, INDEX_NONE, Quarter.Gap.X * Tile - 0.25) != INDEX_NONE)
						{
							Cursor += Wide + Rng.RangeInclusive(Quarter.Gap.X, Quarter.Gap.Y) * Tile;
						}
						else
						{
							Cursor += StreetStep;
						}
					}
				}
			}
		}

		/**
		 * Joins every turned building to the ground beside it: each walkable cell on its edge (a door, an open lot's edge)
		 * gets a threshold to the nearest free walkable ground cell just past it. The front door's is its FrontOutside.
		 */
		void Thresholds()
		{
			// Every front door first (no side opening takes a door's step), then the rest.
			for (int32 Pass = 0; Pass < 2; ++Pass)
			{
				for (int32 LotIndex = 0; LotIndex < Layout.Lots.Num(); ++LotIndex)
				{
					if (Layout.Lots[LotIndex].Piece == INDEX_NONE)
					{
						continue;
					}
					const TArray<FIntVector> Cells = Layout.Lots[LotIndex].Cells;
					for (const FIntVector& P : Cells)
					{
						if (P.Z != 0 || (P == Layout.Lots[LotIndex].Front) != (Pass == 0) || !Layout.IsWalkable(P) || Layout.LinkAtCell(P) != INDEX_NONE)
						{
							continue;
						}
						for (const FIntPoint& Dir : ZoneDirs4)
						{
							const FIntVector N(P.X + Dir.X, P.Y + Dir.Y, 0);
							if (Layout.InBounds(N) && Layout.LotAt[Layout.ToIndex(N)] == LotIndex)
							{
								continue;
							}
							const FSimPos Past = Layout.PointOf(N);
							const FIntPoint Under = GroundCell(Past);
							FIntVector Best = FIntVector::NoneValue;
							double BestDistance = 1.6;
							for (const FIntPoint& Near : ZoneDirs8)
							{
								for (const FIntPoint& Q : { Under, Under + Near })
								{
									const FIntVector G(Q.X, Q.Y, 0);
									if (!OnGround(Q) || !Layout.IsWalkable(G) || Layout.LinkAtCell(G) != INDEX_NONE)
									{
										continue;
									}
									const double Distance = SimGeo::Distance(FSimPos(Q), Past);
									if (Distance < BestDistance)
									{
										BestDistance = Distance;
										Best = G;
									}
								}
							}
							if (Best == FIntVector::NoneValue)
							{
								continue;
							}
							FSimZoneLink Link;
							Link.Kind = ESimZoneLinkKind::Threshold;
							Link.A = P;
							Link.B = Best;
							Link.Lot = LotIndex;
							AddLink(Link);
							if (P == Layout.Lots[LotIndex].Front)
							{
								Layout.Lots[LotIndex].FrontOutside = Best;
							}
							break;
						}
					}
				}
			}
		}

		void Wilds(const FSimArea& Area)
		{
			Middle = FIntPoint(Layout.Width / 2, Layout.Height / 2);
			// Lumpy ground (rough 5x5 patches plus a little per cell), so the trails bend around it.
			const int32 PatchWidth = Layout.Width / 5 + 1;
			TArray<int32> Patches;
			Patches.SetNum(PatchWidth * (Layout.Height / 5 + 1));
			for (int32& Value : Patches)
			{
				Value = Rng.RangeInclusive(0, 40);
			}
			TArray<int32> Noise;
			Noise.SetNum(SurfaceCells());
			for (int32 Index = 0; Index < Noise.Num(); ++Index)
			{
				const int32 X = Index % Layout.Width;
				const int32 Y = Index / Layout.Width;
				Noise[Index] = Patches[(Y / 5) * PatchWidth + X / 5] + Rng.RangeInclusive(0, 6);
			}
			const FSimBuildingTemplate* ExitTemplate = Area.Locations.Num() > 0 ? Rules.TemplateFor(Area.Locations[0].Id) : nullptr;
			if (ExitTemplate)
			{
				PlaceExit(*ExitTemplate, 0);
			}
			for (const FSimAreaLocation& Place : Area.Locations)
			{
				const FSimBuildingTemplate* Template = Rules.TemplateFor(Place.Id);
				if (Place.Index == 0 || !Template)
				{
					continue;
				}
				if (PlaceApart(*Template, Place.Index) == INDEX_NONE)
				{
					Errors.Add(FString::Printf(TEXT("%s: no room for %s"), *Area.Name, *Place.Id.ToString()));
				}
			}
			// Trails: from the main way in (and the exit place's own trail), out to each lot and each other way out, nearest first.
			TArray<bool> Network;
			Network.Init(false, SurfaceCells());
			for (const FIntVector& P : Layout.Entries[MainEntry()].Cells)
			{
				Network[Layout.ToIndex(P)] = true;
			}
			const int32 ExitLot = Layout.LotOf(0);
			if (ExitLot != INDEX_NONE)
			{
				for (const FIntVector& P : Layout.Lots[ExitLot].Cells)
				{
					if (P.Z == 0)
					{
						Network[Layout.ToIndex(P)] = Layout.At(P) == ESimZoneCell::Path || Layout.At(P) == ESimZoneCell::Road;
					}
				}
			}
			TArray<FIntPoint> Targets;
			for (const FSimZoneLot& Lot : Layout.Lots)
			{
				if (Lot.Location != 0 && Lot.FrontOutside.X != INDEX_NONE)
				{
					Targets.Add(ZoneP(Lot.FrontOutside));
				}
			}
			for (const FSimZoneEntry& Entry : Layout.Entries)
			{
				if (!Entry.bMain)
				{
					Targets.Add(ZoneP(Entry.Cell));
				}
			}
			const FIntPoint Start = ZoneP(Layout.Entries[MainEntry()].Cell);
			Targets.Sort([&Start](const FIntPoint& A, const FIntPoint& B)
			{
				return FMath::Abs(A.X - Start.X) + FMath::Abs(A.Y - Start.Y) < FMath::Abs(B.X - Start.X) + FMath::Abs(B.Y - Start.Y);
			});
			for (const FIntPoint& Target : Targets)
			{
				if (!CarveToNetwork(Target, Noise, &Network))
				{
					Errors.Add(FString::Printf(TEXT("%s: no trail to %d,%d"), *Area.Name, Target.X, Target.Y));
				}
			}
			// Trees or rock everywhere else, thick at the edge, leaving a verge along the trails.
			for (int32 Index = 0; Index < SurfaceCells(); ++Index)
			{
				const FIntPoint P(Index % Layout.Width, Index / Layout.Width);
				if (Layout.Cells[Index] != ESimZoneCell::Ground || Layout.LotAt[Index] != INDEX_NONE)
				{
					continue;
				}
				if (IsEdge(P, 1))
				{
					Layout.Cells[Index] = KindDef.Filler;
					continue;
				}
				bool bVerge = false;
				for (const FIntPoint& Dir : ZoneDirs4)
				{
					const int32 N = Layout.ToIndex(P + Dir);
					bVerge = bVerge || Layout.Cells[N] == ESimZoneCell::Path || Layout.Cells[N] == ESimZoneCell::Road || Layout.LotAt[N] != INDEX_NONE;
				}
				if (!bVerge && Rng.RangeInclusive(1, 100) <= KindDef.Density)
				{
					Layout.Cells[Index] = KindDef.Filler;
				}
			}
		}

		void Scatter()
		{
			if (KindDef.Rubble <= 0)
			{
				return;
			}
			for (int32 Index = 0; Index < SurfaceCells(); ++Index)
			{
				if (Layout.Cells[Index] == ESimZoneCell::Ground && Layout.LotAt[Index] == INDEX_NONE && Rng.RangeInclusive(1, 100) <= KindDef.Rubble)
				{
					Layout.Cells[Index] = ESimZoneCell::Rubble;
				}
			}
		}

		/**
		 * Each place's hidden ways: at the blueprint's 'S' if it has one, else a quiet walkable cell of the lot (in its
		 * cellar if it has one). They are transitions: the party goes straight through into the hidden zone.
		 */
		void HiddenWays(const FSimWorld& World, const FSimArea& Area)
		{
			for (const FSimAreaLocation& Place : Area.Locations)
			{
				const int32 LotIndex = Layout.LotOf(Place.Index);
				for (const FSimAreaSecret& Secret : Place.Secrets)
				{
					if (LotIndex == INDEX_NONE)
					{
						Errors.Add(FString::Printf(TEXT("%s: the hidden way at %s has no lot"), *Area.Name, *Place.Id.ToString()));
						continue;
					}
					const FSimZoneLot& Lot = Layout.Lots[LotIndex];
					const auto Used = [this](const FIntVector& P)
					{
						return Layout.EntryAt(P) != INDEX_NONE || Layout.LinkAtCell(P) != INDEX_NONE
							|| Layout.Spots.ContainsByPredicate([&P](const FSimZoneSpot& Spot) { return Spot.Cell == P; });
					};
					FIntVector Cell = FIntVector::NoneValue;
					if (const TArray<FIntVector>* Marks = SecretCells.Find(LotIndex))
					{
						for (const FIntVector& Mark : *Marks)
						{
							Cell = Cell.X == INDEX_NONE && !Used(Mark) ? Mark : Cell;
						}
					}
					if (Cell.X == INDEX_NONE)
					{
						TArray<FIntVector> Quiet;
						int32 Deepest = 1;
						for (const FIntVector& P : Lot.Cells)
						{
							const ESimZoneCell Kind = Layout.At(P);
							if (Layout.IsWalkable(P) && (Kind == ESimZoneCell::Floor || Kind == ESimZoneCell::Ground || Kind == ESimZoneCell::Road
								|| Kind == ESimZoneCell::Path) && P != Lot.Front && !Used(P) && P.Z <= 0)
							{
								if (P.Z < Deepest)
								{
									Deepest = P.Z;
									Quiet.Reset();
								}
								if (P.Z == Deepest)
								{
									Quiet.Add(P);
								}
							}
						}
						Cell = Quiet.Num() > 0 ? Quiet[Rng.RangeInclusive(0, Quiet.Num() - 1)] : Lot.Front;
					}
					FSimZoneEntry Entry;
					Entry.Route = World.FindRoute(Area.Zone, Secret.Zone);
					Entry.To = Secret.Zone;
					Entry.Cell = Cell;
					Entry.Cells.Add(Cell);
					Entry.bHidden = true;
					Entry.bTransition = true;
					Entry.Location = Place.Index;
					const bool bIndoors = Lot.Interior.Contains(Cell);
					if (Cell.Z < 0)
					{
						Entry.Look = ESimZoneLinkKind::SecretDoor;
					}
					else if (bIndoors || KindDef.bSettlement)
					{
						Entry.Look = ESimZoneLinkKind::Trapdoor;
					}
					else
					{
						Entry.Look = Rng.RangeInclusive(0, 1) == 0 ? ESimZoneLinkKind::Sinkhole : ESimZoneLinkKind::Stairs;
					}
					Layout.Entries.Add(Entry);
				}
			}
		}

		// ---- Underground ----

		bool IsUnderFloor(const FIntVector& P) const
		{
			return Layout.InBounds(P) && Layout.LotAt[Layout.ToIndex(P)] == INDEX_NONE && ZoneIsOpen(Layout.At(P));
		}

		/**
		 * Next to a lot's cell on the same level (tunnels keep a wall between themselves and cellars), or under or beside
		 * ground a turned building covers (its cellar is in the atlas, but lies there).
		 */
		bool NearLot(const FIntVector& P) const
		{
			for (const FIntPoint& Dir : ZoneDirs8)
			{
				const FIntVector N(P.X + Dir.X, P.Y + Dir.Y, P.Z);
				if (Layout.InBounds(N) && Layout.LotAt[Layout.ToIndex(N)] != INDEX_NONE)
				{
					return true;
				}
			}
			return P.Z != 0 && CoveredNear(ZoneP(P), P.Z, INDEX_NONE);
		}

		/** Is the ground cell P, or one round it, under a turned building (other than lot Except) that has a storey on Level? */
		bool CoveredNear(const FIntPoint& P, int32 Level, int32 Except) const
		{
			if (CoverLot.Num() != OW * Layout.Height)
			{
				return false;
			}
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					const FIntPoint N(P.X + DX, P.Y + DY);
					if (N.X >= 0 && N.Y >= 0 && N.X < OW && N.Y < Layout.Height)
					{
						const int32 Lot = CoverLot[GroundIndex(N)];
						if (Lot != INDEX_NONE && Lot != Except && Layout.Lots[Lot].LowestLevel <= Level && Layout.Lots[Lot].HighestLevel >= Level)
						{
							return true;
						}
					}
				}
			}
			return false;
		}

		/** Carves underground floor (only into void). */
		void Dig(const FIntVector& P, ESimZoneCell Kind = ESimZoneCell::Floor)
		{
			if (Layout.InBounds(P) && !IsEdge(ZoneP(P), 1) && Layout.At(P) == ESimZoneCell::Void && Layout.LotAt[Layout.ToIndex(P)] == INDEX_NONE)
			{
				Layout.Cells[Layout.ToIndex(P)] = Kind;
			}
		}

		/**
		 * Cheapest 4-way tunnel on Level from Start to a cell IsGoal accepts: through void (10 a cell, plus Noise) or along
		 * existing tunnels (2), never through a lot or right beside one. Carves it. False if nothing could be reached.
		 */
		template <typename TGoal>
		bool Tunnel(int32 Level, const FIntPoint& Start, const TGoal& IsGoal, const TArray<int32>& Noise)
		{
			const int32 Surface = SurfaceCells();
			TArray<int32> Cost;
			TArray<int32> From;
			Cost.Init(MAX_int32, Surface);
			From.Init(INDEX_NONE, Surface);
			FZoneHeap Heap;
			Cost[Layout.ToIndex(Start)] = 0;
			Heap.Push(0, Layout.ToIndex(Start));
			int32 Found = INDEX_NONE;
			while (Heap.Items.Num() > 0)
			{
				const TPair<int32, int32> Top = Heap.Pop();
				if (Top.Key > Cost[Top.Value])
				{
					continue;
				}
				const FIntVector P(Top.Value % Layout.Width, Top.Value / Layout.Width, Level);
				if (Top.Value != Layout.ToIndex(Start) && IsGoal(P))
				{
					Found = Top.Value;
					break;
				}
				for (const FIntPoint& Dir : ZoneDirs4)
				{
					const FIntVector N(P.X + Dir.X, P.Y + Dir.Y, Level);
					if (!Layout.InBounds(N) || IsEdge(ZoneP(N), 2))
					{
						continue;
					}
					const int32 NIndex = Layout.ToIndex(ZoneP(N));
					const bool bGoal = IsGoal(N);
					const bool bVoid = Layout.At(N) == ESimZoneCell::Void && !NearLot(N);
					const bool bTunnel = IsUnderFloor(N);
					if (!bGoal && !bVoid && !bTunnel)
					{
						continue;
					}
					const int32 Step = bTunnel || bGoal ? 2 : 10 + (Noise.IsValidIndex(NIndex) ? Noise[NIndex] : 0);
					if (Top.Key + Step < Cost[NIndex])
					{
						Cost[NIndex] = Top.Key + Step;
						From[NIndex] = Top.Value;
						Heap.Push(Cost[NIndex], NIndex);
					}
				}
			}
			if (Found == INDEX_NONE)
			{
				return false;
			}
			for (int32 Index = Found; Index != INDEX_NONE; Index = From[Index])
			{
				Dig(FIntVector(Index % Layout.Width, Index / Layout.Width, Level));
			}
			return true;
		}

		/** Walls (or rock) round every underground floor cell that isn't a lot's. */
		void WallIn(int32 Level, ESimZoneCell Kind)
		{
			TArray<FIntVector> Walls;
			for (int32 Y = 0; Y < Layout.Height; ++Y)
			{
				for (int32 X = 0; X < OW; ++X)
				{
					const FIntVector P(X, Y, Level);
					// (Not where a turned building's cellar is: its own walls stand there.)
					if (Layout.At(P) != ESimZoneCell::Void || (Layout.At(FIntVector(X, Y, 0)) == ESimZoneCell::Covered && Layout.IsAtlas(Layout.CellOf(Layout.PointOf(P), Level))))
					{
						continue;
					}
					for (const FIntPoint& Dir : ZoneDirs8)
					{
						const FIntVector N(X + Dir.X, Y + Dir.Y, Level);
						if (IsUnderFloor(N))
						{
							Walls.Add(P);
							break;
						}
					}
				}
			}
			for (const FIntVector& P : Walls)
			{
				Layout.Cells[Layout.ToIndex(P)] = Kind;
			}
		}

		/** Labels the tunnels on Level (not the lots' cellars) by 4-way connected piece; -1 elsewhere. Returns the count. */
		int32 Pieces(int32 Level, TArray<int32>& OutPiece) const
		{
			OutPiece.Init(INDEX_NONE, SurfaceCells());
			int32 Count = 0;
			for (int32 Index = 0; Index < SurfaceCells(); ++Index)
			{
				const FIntPoint Start(Index % Layout.Width, Index / Layout.Width);
				if (OutPiece[Index] != INDEX_NONE || !IsUnderFloor(ZoneV(Start, Level)))
				{
					continue;
				}
				TArray<FIntPoint> Open;
				Open.Add(Start);
				OutPiece[Index] = Count;
				while (Open.Num() > 0)
				{
					const FIntPoint P = Open.Pop();
					for (const FIntPoint& Dir : ZoneDirs4)
					{
						const FIntPoint N = P + Dir;
						if (Layout.InBounds(N) && OutPiece[Layout.ToIndex(N)] == INDEX_NONE && IsUnderFloor(ZoneV(N, Level)))
						{
							OutPiece[Layout.ToIndex(N)] = Count;
							Open.Add(N);
						}
					}
				}
				++Count;
			}
			return Count;
		}

		/** Joins every piece of tunnel on Level to the others, so it is one network. */
		void JoinUp(int32 Level, const TArray<int32>& Noise)
		{
			for (int32 Round = 0; Round < 4096; ++Round)
			{
				TArray<int32> Piece;
				if (Pieces(Level, Piece) <= 1)
				{
					return;
				}
				// From the first cell of piece 1 to any cell of another piece.
				const int32 From = Piece.IndexOfByKey(1);
				const FIntPoint Start(From % Layout.Width, From / Layout.Width);
				const bool bJoined = Tunnel(Level, Start, [this, &Piece](const FIntVector& Q)
				{
					return IsUnderFloor(Q) && Piece[Layout.ToIndex(ZoneP(Q))] != 1;
				}, Noise);
				if (!bJoined)
				{
					// Can't be joined: fill it back in.
					for (int32 Index = 0; Index < Piece.Num(); ++Index)
					{
						if (Piece[Index] == 1)
						{
							const FIntVector P = ZoneV(FIntPoint(Index % Layout.Width, Index / Layout.Width), Level);
							if (Layout.LinkAtCell(P) == INDEX_NONE)
							{
								Layout.Cells[Layout.ToIndex(P)] = ESimZoneCell::Void;
							}
						}
					}
				}
			}
		}

		/** Lumpy noise for winding tunnels. */
		TArray<int32> UnderNoise(int32 Rough)
		{
			const int32 PatchWidth = Layout.Width / 4 + 1;
			TArray<int32> Patches;
			Patches.SetNum(PatchWidth * (Layout.Height / 4 + 1));
			for (int32& Value : Patches)
			{
				Value = Rng.RangeInclusive(0, Rough);
			}
			TArray<int32> Noise;
			Noise.SetNum(SurfaceCells());
			for (int32 Index = 0; Index < Noise.Num(); ++Index)
			{
				Noise[Index] = Patches[(Index / Layout.Width / 4) * PatchWidth + (Index % Layout.Width) / 4] + Rng.RangeInclusive(0, 3);
			}
			return Noise;
		}

		/**
		 * Quiet open surface cells beside the trails or roads (not in a lot, not a way out, not a link), where a way down
		 * can go; the ones whose cell below is still void.
		 */
		TArray<FIntPoint> WayDownCandidates(int32 Level) const
		{
			TArray<FIntPoint> Out;
			for (int32 Y = 3; Y < Layout.Height - 3; ++Y)
			{
				for (int32 X = 3; X < OW - 3; ++X)
				{
					const FIntPoint P(X, Y);
					const int32 Index = Layout.ToIndex(P);
					if (Layout.Cells[Index] != ESimZoneCell::Ground || Layout.LotAt[Index] != INDEX_NONE || Layout.LinkAtCell(ZoneV(P)) != INDEX_NONE
						|| Layout.At(ZoneV(P, Level)) != ESimZoneCell::Void || NearLot(ZoneV(P, Level)))
					{
						continue;
					}
					bool bBeside = false;
					for (const FIntPoint& Dir : ZoneDirs4)
					{
						const ESimZoneCell Near = Layout.At(P + Dir);
						bBeside = bBeside || Near == ESimZoneCell::Path || Near == ESimZoneCell::Road;
					}
					if (bBeside)
					{
						Out.Add(P);
					}
				}
			}
			return Out;
		}

		/** A surface way down (stairs, or a hidden sinkhole) at P to the tunnels on Level. False if no tunnel could reach it. */
		bool WayDown(const FIntPoint& P, int32 Level, bool bSinkhole, const TArray<int32>& Noise)
		{
			const FIntVector Top = ZoneV(P);
			const FIntVector Bottom = ZoneV(P, Level);
			Layout.Cells[Layout.ToIndex(Bottom)] = bSinkhole ? ESimZoneCell::Floor : ESimZoneCell::StairsUp;
			const bool bReached = Tunnel(Level, P, [this](const FIntVector& Q) { return IsUnderFloor(Q); }, Noise);
			if (!bReached)
			{
				Layout.Cells[Layout.ToIndex(Bottom)] = ESimZoneCell::Void;
				return false;
			}
			Layout.Cells[Layout.ToIndex(Top)] = bSinkhole ? ESimZoneCell::Hole : ESimZoneCell::StairsDown;
			FSimZoneLink Link;
			Link.Kind = bSinkhole ? ESimZoneLinkKind::Sinkhole : ESimZoneLinkKind::Stairs;
			Link.A = bSinkhole ? Top : Bottom;
			Link.B = bSinkhole ? Bottom : Top;
			Link.bOneWay = bSinkhole;
			Link.bHidden = bSinkhole;
			Link.bFound = !bSinkhole;
			Link.DC = bSinkhole ? Rules.SinkholeDC : 0;
			AddLink(Link);
			return true;
		}

		/** A cellar (a lot's floor on Level) joined to the tunnels by a door in its wall; a secret door if bHidden. */
		bool CellarDoor(int32 Level, bool bHidden, const TArray<int32>& Noise)
		{
			// A wall with the cellar's floor on one side and void on the other.
			struct FDoor
			{
				FIntVector Wall;
				FIntVector Out;
			};
			TArray<FDoor> Doors;
			for (int32 LotIndex = 0; LotIndex < Layout.Lots.Num(); ++LotIndex)
			{
				for (const FIntVector& P : Layout.Lots[LotIndex].Cells)
				{
					if (P.Z != Level || Layout.At(P) != ESimZoneCell::Wall || (!Layout.IsAtlas(P) && IsEdge(ZoneP(P), 3)))
					{
						continue;
					}
					for (const FIntPoint& Dir : ZoneDirs4)
					{
						const FIntVector In(P.X - Dir.X, P.Y - Dir.Y, Level);
						const FIntVector Out(P.X + Dir.X, P.Y + Dir.Y, Level);
						if (Layout.InBounds(In) && Layout.InBounds(Out) && Layout.LotAt[Layout.ToIndex(In)] == LotIndex && Layout.At(In) == ESimZoneCell::Floor
							&& Layout.PropAt[Layout.ToIndex(In)] == INDEX_NONE && Layout.At(Out) == ESimZoneCell::Void && Layout.LotAt[Layout.ToIndex(Out)] == INDEX_NONE)
						{
							Doors.Add({ P, Out });
							break;
						}
					}
				}
			}
			while (Doors.Num() > 0)
			{
				const int32 Pick = Rng.RangeInclusive(0, Doors.Num() - 1);
				const FDoor Door = Doors[Pick];
				Doors.RemoveAtSwap(Pick);
				const int32 LotIndex = Layout.LotAt[Layout.ToIndex(Door.Wall)];
				FIntVector Stub0 = Door.Out;
				TArray<FIntPoint> Stub;
				if (Layout.IsAtlas(Door.Wall))
				{
					// A turned building's cellar: a short stub of tunnel out from under it on the ground's own plan (straight
					// away from the wall, four-way joined) until it is clear of every building, a threshold across the seam.
					const FSimPos Beyond = Layout.PointOf(Door.Out);
					const FSimPos Away = (Beyond - Layout.PointOf(Door.Wall)).Normal();
					bool bClear = false;
					bool bBlocked = false;
					auto Usable = [this, Level, LotIndex](const FIntPoint& Cell)
					{
						return OnGround(Cell) && !IsEdge(Cell, 2) && Layout.At(ZoneV(Cell, Level)) == ESimZoneCell::Void
							&& (CoverLot[GroundIndex(Cell)] == INDEX_NONE || CoverLot[GroundIndex(Cell)] == LotIndex || Layout.Lots[CoverLot[GroundIndex(Cell)]].LowestLevel > Level);
					};
					for (double Along = 0.0; Along <= 9.0 && !bClear && !bBlocked; Along += 0.5)
					{
						const FSimPos Point = Beyond + Away * Along;
						const FIntPoint Cell = GroundCell(Point);
						if (Stub.Num() > 0 && Cell == Stub.Last())
						{
							continue;
						}
						if (Stub.Num() > 0 && Cell.X != Stub.Last().X && Cell.Y != Stub.Last().Y)
						{
							const FIntPoint A(Cell.X, Stub.Last().Y);
							const FIntPoint B(Stub.Last().X, Cell.Y);
							const FIntPoint Corner = SimGeo::Distance(FSimPos(A), Point) < SimGeo::Distance(FSimPos(B), Point) ? A : B;
							bBlocked = !Usable(Corner);
							Stub.Add(Corner);
						}
						bBlocked = bBlocked || !Usable(Cell);
						Stub.Add(Cell);
						bClear = !bBlocked && !NearLot(ZoneV(Cell, Level));
					}
					if (!bClear)
					{
						continue;
					}
					Stub0 = ZoneV(Stub[0], Level);
				}
				else
				{
					// The first cell outside the wall is dug even though it is beside the lot; the tunnel goes on from there.
					Stub.Add(ZoneP(Door.Out));
				}
				for (const FIntPoint& Cell : Stub)
				{
					Layout.Cells[Layout.ToIndex(ZoneV(Cell, Level))] = ESimZoneCell::Floor;
				}
				if (!Tunnel(Level, Stub.Last(), [this, &Stub](const FIntVector& Q) { return !Stub.Contains(ZoneP(Q)) && IsUnderFloor(Q); }, Noise))
				{
					for (const FIntPoint& Cell : Stub)
					{
						Layout.Cells[Layout.ToIndex(ZoneV(Cell, Level))] = ESimZoneCell::Void;
					}
					continue;
				}
				if (Layout.IsAtlas(Door.Wall))
				{
					Layout.Cells[Layout.ToIndex(Door.Out)] = ESimZoneCell::Floor;
					FSimZoneLink Seam;
					Seam.Kind = ESimZoneLinkKind::Threshold;
					Seam.A = Door.Out;
					Seam.B = Stub0;
					Seam.Lot = LotIndex;
					AddLink(Seam);
				}
				Layout.Cells[Layout.ToIndex(Door.Wall)] = bHidden ? ESimZoneCell::SecretDoor : ESimZoneCell::Door;
				if (bHidden)
				{
					FSimZoneLink Link;
					Link.Kind = ESimZoneLinkKind::SecretDoor;
					Link.A = Door.Wall;
					Link.B = Door.Wall;
					Link.bHidden = true;
					Link.bFound = false;
					Link.DC = Rules.SecretDoorDC;
					Link.Lot = LotIndex;
					AddLink(Link);
				}
				return true;
			}
			return false;
		}

		/** Rooms (catacombs) or blobs (caves) on Level, joined in a chain. Returns how many were dug. */
		int32 Chambers(int32 Level, int32 Count, bool bRooms, const TArray<int32>& Noise)
		{
			TArray<FIntPoint> Centers;
			const int32 Scale = FMath::Max(1, FMath::Min(OW, Layout.Height) / 40);
			for (int32 Try = 0; Try < Count * 40 && Centers.Num() < Count; ++Try)
			{
				const FIntPoint C(Rng.RangeInclusive(8, OW - 9), Rng.RangeInclusive(8, Layout.Height - 9));
				bool bApart = true;
				for (const FIntPoint& Other : Centers)
				{
					bApart = bApart && FMath::Abs(C.X - Other.X) + FMath::Abs(C.Y - Other.Y) >= 10 * Scale;
				}
				if (!bApart || Layout.At(ZoneV(C, Level)) != ESimZoneCell::Void || NearLot(ZoneV(C, Level)))
				{
					continue;
				}
				Centers.Add(C);
				const int32 RX = Rng.RangeInclusive(2, 3 + Scale);
				const int32 RY = Rng.RangeInclusive(2, 3 + Scale);
				for (int32 DY = -RY; DY <= RY; ++DY)
				{
					for (int32 DX = -RX; DX <= RX; ++DX)
					{
						const FIntVector P(C.X + DX, C.Y + DY, Level);
						const bool bInside = bRooms || (DX * DX * RY * RY + DY * DY * RX * RX) * 100 <= RX * RX * RY * RY * Rng.RangeInclusive(70, 120);
						if (bInside && Layout.InBounds(P) && !NearLot(P))
						{
							Dig(P);
						}
					}
				}
				if (Centers.Num() > 1)
				{
					const FIntPoint Prev = Centers[Centers.Num() - 2];
					const FIntVector Goal = ZoneV(Prev, Level);
					Tunnel(Level, C, [&Goal](const FIntVector& Q) { return Q == Goal; }, Noise);
				}
			}
			return Centers.Num();
		}

		/** What lies under the surface (KindDef.Under). */
		void Underground(const FSimArea& Area)
		{
			static const FName Sewers(TEXT("sewers"));
			static const FName Caves(TEXT("caves"));
			static const FName Catacombs(TEXT("catacombs"));
			if (KindDef.Under.IsNone())
			{
				return;
			}
			const int32 Level = -1;
			Layout.AddLevel(Level);
			if (KindDef.Under == Sewers)
			{
				// Tunnels under the main roads, grates down to them, and a secret door from one cellar.
				const TArray<int32> Noise = UnderNoise(4);
				TArray<FIntPoint> Line;
				for (const TArray<FIntPoint>& Corners : RoadLines)
				{
					for (int32 Corner = 1; Corner < Corners.Num(); ++Corner)
					{
						FIntPoint P = Corners[Corner - 1];
						const FIntPoint To = Corners[Corner];
						Line.Add(P);
						while (P != To)
						{
							P.X += FMath::Sign(To.X - P.X);
							if (P.X == To.X)
							{
								P.Y += FMath::Sign(To.Y - P.Y);
							}
							Line.Add(P);
						}
					}
				}
				for (const FIntPoint& P : Line)
				{
					if (!NearLot(ZoneV(P, Level)))
					{
						Dig(ZoneV(P, Level));
					}
				}
				// Bits cut off where a cellar was in the way get joined back up.
				JoinUp(Level, Noise);
				// Grates: every dozen cells or so along the tunnels, where the street above is clear.
				int32 Since = 6;
				int32 Grates = 0;
				for (const FIntPoint& P : Line)
				{
					++Since;
					const FIntVector Top = ZoneV(P);
					const FIntVector Bottom = ZoneV(P, Level);
					const int32 TopIndex = Layout.ToIndex(Top);
					if (Since < 12 || !IsUnderFloor(Bottom) || Layout.LinkAtCell(Bottom) != INDEX_NONE || Layout.LinkAtCell(Top) != INDEX_NONE || Layout.Cells[TopIndex] != ESimZoneCell::Road
						|| Layout.LotAt[TopIndex] != INDEX_NONE || Layout.EntryAt(Top) != INDEX_NONE)
					{
						continue;
					}
					Layout.Cells[TopIndex] = ESimZoneCell::Hatch;
					Layout.Cells[Layout.ToIndex(Bottom)] = ESimZoneCell::Ladder;
					FSimZoneLink Link;
					Link.Kind = ESimZoneLinkKind::Ladder;
					Link.A = Bottom;
					Link.B = Top;
					AddLink(Link);
					Since = 0;
					++Grates;
				}
				if (Grates == 0)
				{
					Errors.Add(FString::Printf(TEXT("%s: no grate down to the sewers"), *Area.Name));
				}
				CellarDoor(Level, true, Noise);
				WallIn(Level, ESimZoneCell::Wall);
				return;
			}
			const bool bCaves = KindDef.Under == Caves;
			if (!bCaves && KindDef.Under != Catacombs)
			{
				Errors.Add(FString::Printf(TEXT("%s: unknown underground '%s'"), *Area.Name, *KindDef.Under.ToString()));
				return;
			}
			// Caves: blobs joined by winding tunnels. Catacombs: rooms and straighter passages.
			const TArray<int32> Noise = UnderNoise(bCaves ? 30 : 6);
			const int32 Scale = FMath::Max(1, FMath::Min(OW, Layout.Height) / 40);
			const int32 Dug = Chambers(Level, Rng.RangeInclusive(2, 3) + Scale, !bCaves, Noise);
			if (Dug == 0)
			{
				Errors.Add(FString::Printf(TEXT("%s: no room under the ground"), *Area.Name));
				return;
			}
			JoinUp(Level, Noise);
			// The way in: a crypt's cellar door, else stairs down beside a trail; and a hidden sinkhole somewhere else.
			bool bIn = !bCaves && CellarDoor(Level, false, Noise);
			TArray<FIntPoint> Spots = WayDownCandidates(Level);
			for (int32 Try = 0; Try < 12 && !bIn && Spots.Num() > 0; ++Try)
			{
				const int32 Pick = Rng.RangeInclusive(0, Spots.Num() - 1);
				bIn = WayDown(Spots[Pick], Level, false, Noise);
				Spots.RemoveAtSwap(Pick);
			}
			if (!bIn)
			{
				Errors.Add(FString::Printf(TEXT("%s: no way down to the %s"), *Area.Name, *KindDef.Under.ToString()));
				return;
			}
			Spots = WayDownCandidates(Level);
			for (int32 Try = 0; Try < 12 && Spots.Num() > 0; ++Try)
			{
				const int32 Pick = Rng.RangeInclusive(0, Spots.Num() - 1);
				if (WayDown(Spots[Pick], Level, true, Noise))
				{
					break;
				}
				Spots.RemoveAtSwap(Pick);
			}
			WallIn(Level, bCaves ? ESimZoneCell::Rock : ESimZoneCell::Wall);
		}
	};

	/** Does the spot take someone with this tag? */
	bool ZoneSpotTakes(const FSimZoneSpot& Spot, const FName& Tag)
	{
		return Spot.Tags.Contains(Tag);
	}
}

// ---------------------------------------------------------------- enums

const TCHAR* SimZoneEnums::ToString(ESimZoneCell Cell)
{
	switch (Cell)
	{
	case ESimZoneCell::Ground: return TEXT("ground");
	case ESimZoneCell::Road: return TEXT("road");
	case ESimZoneCell::Path: return TEXT("path");
	case ESimZoneCell::Floor: return TEXT("floor");
	case ESimZoneCell::Wall: return TEXT("wall");
	case ESimZoneCell::Door: return TEXT("door");
	case ESimZoneCell::Fence: return TEXT("fence");
	case ESimZoneCell::Water: return TEXT("water");
	case ESimZoneCell::Tree: return TEXT("tree");
	case ESimZoneCell::Rock: return TEXT("rock");
	case ESimZoneCell::Rubble: return TEXT("rubble");
	case ESimZoneCell::Stairs: return TEXT("stairs");
	case ESimZoneCell::Void: return TEXT("void");
	case ESimZoneCell::StairsUp: return TEXT("stairs up");
	case ESimZoneCell::StairsDown: return TEXT("stairs down");
	case ESimZoneCell::Ladder: return TEXT("ladder");
	case ESimZoneCell::Hatch: return TEXT("hatch");
	case ESimZoneCell::SecretDoor: return TEXT("secret door");
	case ESimZoneCell::Hole: return TEXT("hole");
	case ESimZoneCell::Covered: return TEXT("covered");
	default: return TEXT("?");
	}
}

const TCHAR* SimZoneEnums::ToString(ESimZoneLinkKind Kind)
{
	switch (Kind)
	{
	case ESimZoneLinkKind::Stairs: return TEXT("stairs");
	case ESimZoneLinkKind::Ladder: return TEXT("ladder");
	case ESimZoneLinkKind::Trapdoor: return TEXT("trap door");
	case ESimZoneLinkKind::SecretDoor: return TEXT("secret door");
	case ESimZoneLinkKind::Sinkhole: return TEXT("sinkhole");
	case ESimZoneLinkKind::Threshold: return TEXT("threshold");
	default: return TEXT("?");
	}
}

// ---------------------------------------------------------------- blueprints and links

FSimLayoutKindDef FSimLayoutKindDef::ForSize(ESimZoneSize Size) const
{
	FSimLayoutKindDef Out = *this;
	const int32 Slot = FMath::Clamp(static_cast<int32>(Size), 0, static_cast<int32>(ESimZoneSize::Count) - 1);
	if (bSized[Slot])
	{
		Out.Width = SizeFor[Slot].X;
		Out.Height = SizeFor[Slot].Y;
		Out.FillMin = FillFor[Slot].X;
		Out.FillMax = FillFor[Slot].Y;
		return Out;
	}
	static const double Scales[] = { 0.75, 1.0, 2.0, 4.0, 8.0 };
	const double Scale = Scales[Slot];
	Out.Width = FMath::Clamp(FMath::RoundToInt(Width * Scale), 24, 512);
	Out.Height = FMath::Clamp(FMath::RoundToInt(Height * Scale), 24, 512);
	const double Area = static_cast<double>(Out.Width) * Out.Height / FMath::Max(1.0, static_cast<double>(Width) * Height);
	Out.FillMin = FMath::RoundToInt(FillMin * Area);
	Out.FillMax = FMath::Max(Out.FillMin, FMath::RoundToInt(FillMax * Area));
	return Out;
}

int32 FSimBlueprint::LowestLevel() const
{
	int32 Out = 0;
	for (const FSimBlueprintFloor& Floor : Floors)
	{
		Out = FMath::Min(Out, Floor.Level);
	}
	return Out;
}

int32 FSimBlueprint::HighestLevel() const
{
	int32 Out = 0;
	for (const FSimBlueprintFloor& Floor : Floors)
	{
		Out = FMath::Max(Out, Floor.Level);
	}
	return Out;
}

FIntVector FSimZoneLink::OtherEnd(const FIntVector& P) const
{
	if (P == A)
	{
		return B;
	}
	if (P == B && !bOneWay)
	{
		return A;
	}
	return FIntVector::NoneValue;
}

int32 FSimZoneLink::Cost() const
{
	switch (Kind)
	{
	case ESimZoneLinkKind::Stairs: return 2;
	case ESimZoneLinkKind::Ladder:
	case ESimZoneLinkKind::Trapdoor: return 3;
	case ESimZoneLinkKind::Sinkhole: return 1;
	default: return 1;
	}
}

// ---------------------------------------------------------------- rules

const FSimBuildingTemplate* FSimBuildingRules::FindTemplate(FName Id) const
{
	return Templates.FindByPredicate([Id](const FSimBuildingTemplate& Template) { return Template.Id == Id; });
}

const FSimBuildingTemplate* FSimBuildingRules::TemplateFor(FName LocationId) const
{
	return Templates.FindByPredicate([LocationId](const FSimBuildingTemplate& Template) { return Template.For.Contains(LocationId); });
}

const FSimLayoutKindDef* FSimBuildingRules::FindKind(FName Kind) const
{
	return Kinds.FindByPredicate([Kind](const FSimLayoutKindDef& Def) { return Def.Kind == Kind; });
}

int32 FSimBuildingRules::FindProp(FName Id) const
{
	return Props.IndexOfByPredicate([Id](const FSimZonePropDef& Def) { return Def.Id == Id; });
}

bool FSimBuildingRules::LoadFromString(const FString& JsonText, FSimBuildingRules& Out, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	Out = FSimBuildingRules();
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		OutErrors.Add(TEXT("buildings.json: not valid JSON"));
		return false;
	}
	double Hours = Out.HoursPerCell;
	Root->TryGetNumberField(TEXT("hoursPerCell"), Hours);
	Out.HoursPerCell = FMath::Max(0.0, Hours);
	if (const TSharedPtr<FJsonObject> Hidden = ZoneObject(*Root, TEXT("hidden")))
	{
		Out.TrapdoorDC = ZoneInt(*Hidden, TEXT("trapdoorDC"), Out.TrapdoorDC);
		Out.SecretDoorDC = ZoneInt(*Hidden, TEXT("secretDoorDC"), Out.SecretDoorDC);
		Out.SinkholeDC = ZoneInt(*Hidden, TEXT("sinkholeDC"), Out.SinkholeDC);
		double Reach = Out.NoticeReach;
		Hidden->TryGetNumberField(TEXT("noticeReach"), Reach);
		Out.NoticeReach = FMath::Clamp(Reach, 1.0, 15.0);
	}

	TMap<int32, int32> Symbols;
	if (const TSharedPtr<FJsonObject> Props = ZoneObject(*Root, TEXT("props")))
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Props->Values)
		{
			const TSharedPtr<FJsonObject> Obj = ZoneAsObject(Pair.Value);
			const TCHAR Symbol = Pair.Key.Len() == 1 ? Pair.Key[0] : TEXT('\0');
			if (!Obj.IsValid() || Symbol < TEXT('a') || Symbol > TEXT('z'))
			{
				OutErrors.Add(FString::Printf(TEXT("buildings.json: prop '%s' needs a lower-case letter and {id, blocks, cover}"), *Pair.Key));
				continue;
			}
			FSimZonePropDef Def;
			Def.Id = FName(*ZoneString(*Obj, TEXT("id")));
			Def.Symbol = Symbol;
			Def.bBlocks = ZoneBool(*Obj, TEXT("blocks"), true);
			Def.bCover = ZoneBool(*Obj, TEXT("cover"), false);
			Symbols.Add(static_cast<int32>(Symbol), Out.Props.Num());
			Out.Props.Add(Def);
		}
	}

	const FZoneJsonArray* Values = nullptr;
	if (!Root->TryGetArrayField(TEXT("templates"), Values))
	{
		OutErrors.Add(TEXT("buildings.json: needs 'templates'"));
	}
	else
	{
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			const TSharedPtr<FJsonObject> Obj = ZoneAsObject(Value);
			if (!Obj.IsValid())
			{
				continue;
			}
			FSimBuildingTemplate Template;
			Template.Id = FName(*ZoneString(*Obj, TEXT("id")));
			const FString Where = FString::Printf(TEXT("buildings.json %s"), *Template.Id.ToString());
			if (Template.Id.IsNone())
			{
				OutErrors.Add(TEXT("buildings.json: a template needs an 'id'"));
				continue;
			}
			Template.For = ZoneNames(*Obj, TEXT("for"));
			if (!ZoneParseAnchor(ZoneString(*Obj, TEXT("anchor")), Template.Anchor))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: anchor is road, open, entry or center"), *Where));
			}
			Template.bPaved = ZoneBool(*Obj, TEXT("paved"), false);
			if (const TSharedPtr<FJsonObject> Spots = ZoneObject(*Obj, TEXT("spots")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Spots->Values)
				{
					const int32 Digit = Pair.Key.Len() == 1 ? Pair.Key[0] - TEXT('0') : 0;
					TArray<FName> Tags;
					const FZoneJsonArray* TagValues = nullptr;
					if (Pair.Value.IsValid() && Pair.Value->TryGetArray(TagValues))
					{
						for (const TSharedPtr<FJsonValue>& Tag : *TagValues)
						{
							FString Text;
							if (Tag.IsValid() && Tag->TryGetString(Text))
							{
								Tags.Add(FName(*Text));
							}
						}
					}
					if (Digit < 1 || Digit > 9 || Tags.Num() == 0)
					{
						OutErrors.Add(FString::Printf(TEXT("%s: spot '%s' needs a digit 1-9 and a list of tags"), *Where, *Pair.Key));
						continue;
					}
					Template.Spots.Add(Digit, Tags);
				}
			}
			const FZoneJsonArray* Variants = nullptr;
			if (!Obj->TryGetArrayField(TEXT("variants"), Variants) || Variants->Num() == 0)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: needs 'variants', each a list of rows"), *Where));
				continue;
			}
			for (int32 Index = 0; Index < Variants->Num(); ++Index)
			{
				// A variant is its ground rows, or {"rows": [...], "floors": {"1": [...], "-1": [...]}}.
				const TSharedPtr<FJsonObject> VariantObj = ZoneAsObject((*Variants)[Index]);
				const TArray<FString> Rows = VariantObj.IsValid() ? ZoneRows(VariantObj->TryGetField(TEXT("rows"))) : ZoneRows((*Variants)[Index]);
				const FString VariantWhere = FString::Printf(TEXT("%s variant %d"), *Where, Index);
				FSimBlueprint Print;
				if (!ZoneParseBlueprint(Rows, Symbols, Template.bPaved, 0, VariantWhere, Print, OutErrors))
				{
					continue;
				}
				const TSharedPtr<FJsonObject> FloorsObj = VariantObj.IsValid() ? ZoneObject(*VariantObj, TEXT("floors")) : TSharedPtr<FJsonObject>();
				bool bFloorsOk = true;
				if (FloorsObj.IsValid())
				{
					for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : FloorsObj->Values)
					{
						const int32 Level = FCString::Atoi(*Pair.Key);
						const FString FloorWhere = FString::Printf(TEXT("%s level %s"), *VariantWhere, *Pair.Key);
						FSimBlueprint FloorPrint;
						if (Level == 0 || Level < -3 || Level > 4)
						{
							OutErrors.Add(FString::Printf(TEXT("%s: floors are -3 to -1 and 1 to 4"), *FloorWhere));
							bFloorsOk = false;
							continue;
						}
						if (!ZoneParseBlueprint(ZoneRows(Pair.Value), Symbols, false, Level, FloorWhere, FloorPrint, OutErrors))
						{
							bFloorsOk = false;
							continue;
						}
						if (FloorPrint.Width != Print.Width || FloorPrint.Height != Print.Height)
						{
							OutErrors.Add(FString::Printf(TEXT("%s: is %dx%d, the ground is %dx%d"), *FloorWhere, FloorPrint.Width, FloorPrint.Height, Print.Width, Print.Height));
							bFloorsOk = false;
							continue;
						}
						FSimBlueprintFloor& Floor = Print.Floors.AddDefaulted_GetRef();
						Floor.Level = Level;
						Floor.Cells = MoveTemp(FloorPrint.Cells);
					}
					Print.Floors.Sort([](const FSimBlueprintFloor& A, const FSimBlueprintFloor& B) { return A.Level < B.Level; });
					for (int32 Floor = 1; Floor < Print.Floors.Num(); ++Floor)
					{
						if (Print.Floors[Floor].Level == Print.Floors[Floor - 1].Level)
						{
							OutErrors.Add(FString::Printf(TEXT("%s: level %d twice"), *VariantWhere, Print.Floors[Floor].Level));
							bFloorsOk = false;
						}
					}
				}
				if (!bFloorsOk || !ZoneCheckFloors(Print, VariantWhere, OutErrors))
				{
					continue;
				}
				const bool bNeedsFront = Template.Anchor == ESimLotAnchor::Road || Template.Anchor == ESimLotAnchor::Open;
				if (bNeedsFront && Print.Front.X == INDEX_NONE)
				{
					OutErrors.Add(FString::Printf(TEXT("%s: needs a front door 'D' or entrance 'E' on its bottom row"), *VariantWhere));
				}
				if (Template.Anchor == ESimLotAnchor::Entry && Print.Width % 2 == 0)
				{
					OutErrors.Add(FString::Printf(TEXT("%s: an entry blueprint must be an odd number of cells wide"), *VariantWhere));
				}
				TArray<const TArray<FSimBlueprintCell>*> AllFloors;
				AllFloors.Add(&Print.Cells);
				for (const FSimBlueprintFloor& Floor : Print.Floors)
				{
					AllFloors.Add(&Floor.Cells);
				}
				for (const TArray<FSimBlueprintCell>* FloorCells : AllFloors)
				{
					for (const FSimBlueprintCell& Cell : *FloorCells)
					{
						if (Cell.Spot > 0 && !Template.Spots.Contains(Cell.Spot))
						{
							OutErrors.Add(FString::Printf(TEXT("%s: spot %d has no tags in 'spots'"), *VariantWhere, Cell.Spot));
						}
					}
				}
				Template.Variants.Add(Print);
			}
			if (Template.Variants.Num() > 0)
			{
				Out.Templates.Add(Template);
			}
		}
	}

	if (!Root->TryGetArrayField(TEXT("kinds"), Values))
	{
		OutErrors.Add(TEXT("buildings.json: needs 'kinds'"));
	}
	else
	{
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			const TSharedPtr<FJsonObject> Obj = ZoneAsObject(Value);
			if (!Obj.IsValid())
			{
				continue;
			}
			FSimLayoutKindDef Def;
			Def.Kind = FName(*ZoneString(*Obj, TEXT("kind")));
			const FString Where = FString::Printf(TEXT("buildings.json kind %s"), *Def.Kind.ToString());
			const FString Style = ZoneString(*Obj, TEXT("style"));
			Def.bSettlement = Style != TEXT("wilds");
			if (Style != TEXT("wilds") && Style != TEXT("settlement"))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: style is settlement or wilds"), *Where));
			}
			const FZoneJsonArray* Size = nullptr;
			if (Obj->TryGetArrayField(TEXT("size"), Size) && Size->Num() == 2 && (*Size)[0].IsValid() && (*Size)[1].IsValid())
			{
				Def.Width = FMath::RoundToInt((*Size)[0]->AsNumber());
				Def.Height = FMath::RoundToInt((*Size)[1]->AsNumber());
			}
			if (Def.Width < 16 || Def.Height < 16 || Def.Width > 512 || Def.Height > 512)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: size is [width, height], 16 to 512 cells"), *Where));
			}
			Def.RoadWidth = FMath::Clamp(ZoneInt(*Obj, TEXT("road"), Def.RoadWidth), 1, 3);
			if (const TSharedPtr<FJsonObject> Streets = ZoneObject(*Obj, TEXT("streets")))
			{
				ZoneParseStreets(*Streets, Def);
				Def.Plaza = FMath::Clamp(ZoneInt(*Streets, TEXT("plaza"), Def.Plaza), 2, 16);
			}
			else if (Obj->HasField(TEXT("streets")))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: streets is {block, lanes, branch, bend, plaza, gap: [min, max], setback: [min, max]}"), *Where));
			}
			const FString Ring = ZoneString(*Obj, TEXT("wall"));
			if (!Ring.IsEmpty())
			{
				Def.bRing = ZoneParseFiller(Ring, Def.Ring);
				if (!Def.bRing)
				{
					OutErrors.Add(FString::Printf(TEXT("%s: wall is '#' or '='"), *Where));
				}
			}
			Def.Fill = ZoneNames(*Obj, TEXT("fill"));
			const FZoneJsonArray* Count = nullptr;
			if (Obj->TryGetArrayField(TEXT("fillCount"), Count) && Count->Num() == 2 && (*Count)[0].IsValid() && (*Count)[1].IsValid())
			{
				Def.FillMin = FMath::Max(0, FMath::RoundToInt((*Count)[0]->AsNumber()));
				Def.FillMax = FMath::Max(Def.FillMin, FMath::RoundToInt((*Count)[1]->AsNumber()));
			}
			Def.Trees = FMath::Clamp(ZoneInt(*Obj, TEXT("trees"), 0), 0, 100);
			const FString Filler = ZoneString(*Obj, TEXT("filler"));
			if (!Filler.IsEmpty() && !ZoneParseFiller(Filler, Def.Filler))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: filler is 'T' or 'R'"), *Where));
			}
			Def.Density = FMath::Clamp(ZoneInt(*Obj, TEXT("density"), Def.Density), 0, 100);
			Def.Rubble = FMath::Clamp(ZoneInt(*Obj, TEXT("rubble"), 0), 0, 50);
			Def.Rows = ZoneNames(*Obj, TEXT("rows"));
			Def.RowPercent = FMath::Clamp(ZoneInt(*Obj, TEXT("rowPercent"), Def.RowPercent), 0, 100);
			if (const TSharedPtr<FJsonObject> Warp = ZoneObject(*Obj, TEXT("warp")))
			{
				Warp->TryGetNumberField(TEXT("amplitude"), Def.WarpAmplitude);
				Warp->TryGetNumberField(TEXT("wavelength"), Def.WarpWavelength);
				Warp->TryGetNumberField(TEXT("turn"), Def.LotTurn);
				Def.WarpAmplitude = FMath::Clamp(Def.WarpAmplitude, 0.0, 20.0);
				Def.WarpWavelength = FMath::Clamp(Def.WarpWavelength, 20.0, 400.0);
				Def.LotTurn = FMath::Clamp(Def.LotTurn, 0.0, 45.0);
			}
			// Quarters: each starts as the whole settlement (its streets, houses and rows) and changes what it lists.
			if (const TSharedPtr<FJsonObject> Quarters = ZoneObject(*Obj, TEXT("quarters")))
			{
				Quarters->TryGetNumberField(TEXT("size"), Def.QuarterSize);
				Def.QuarterSize = FMath::Clamp(Def.QuarterSize, 20.0, 400.0);
				const FZoneJsonArray* List = nullptr;
				if (Quarters->TryGetArrayField(TEXT("list"), List))
				{
					for (const TSharedPtr<FJsonValue>& QuarterValue : *List)
					{
						const TSharedPtr<FJsonObject> QuarterObj = ZoneAsObject(QuarterValue);
						if (!QuarterObj.IsValid())
						{
							continue;
						}
						FSimQuarterDef Quarter;
						Quarter.Block = Def.Block;
						Quarter.Lanes = Def.Lanes;
						Quarter.Branch = Def.Branch;
						Quarter.Bend = Def.Bend;
						Quarter.Gap = Def.Gap;
						Quarter.SetbackMin = Def.SetbackMin;
						Quarter.SetbackMax = Def.SetbackMax;
						Quarter.Fill = Def.Fill;
						Quarter.Rows = Def.Rows;
						Quarter.RowPercent = Def.RowPercent;
						Quarter.Quarter = FName(*ZoneString(*QuarterObj, TEXT("quarter")));
						Quarter.Weight = FMath::Clamp(ZoneInt(*QuarterObj, TEXT("weight"), Quarter.Weight), 0, 100);
						Quarter.Names = ZoneStrings(*QuarterObj, TEXT("names"));
						Quarter.Districts = ZoneStrings(*QuarterObj, TEXT("districts"));
						Quarter.Places = ZoneNames(*QuarterObj, TEXT("places"));
						if (QuarterObj->HasField(TEXT("fill")))
						{
							Quarter.Fill = ZoneNames(*QuarterObj, TEXT("fill"));
						}
						if (QuarterObj->HasField(TEXT("rows")))
						{
							Quarter.Rows = ZoneNames(*QuarterObj, TEXT("rows"));
						}
						Quarter.RowPercent = FMath::Clamp(ZoneInt(*QuarterObj, TEXT("rowPercent"), Quarter.RowPercent), 0, 100);
						Quarter.Square = FMath::Clamp(ZoneInt(*QuarterObj, TEXT("square"), 0), 0, 12);
						if (const TSharedPtr<FJsonObject> Streets = ZoneObject(*QuarterObj, TEXT("streets")))
						{
							ZoneParseStreets(*Streets, Quarter);
						}
						if (Quarter.Quarter.IsNone() || Quarter.Names.Num() == 0)
						{
							OutErrors.Add(FString::Printf(TEXT("%s: each quarter has a 'quarter' id and some 'names'"), *Where));
							continue;
						}
						Def.Quarters.Add(Quarter);
					}
				}
			}
			else if (Obj->HasField(TEXT("quarters")))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: quarters is {size, list: [{quarter, names, ...}]}"), *Where));
			}
			if (const TSharedPtr<FJsonObject> Sizes = ZoneObject(*Obj, TEXT("sizes")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Sizes->Values)
				{
					ESimZoneSize SizeClass = ESimZoneSize::Medium;
					const TSharedPtr<FJsonObject> SizeObj = ZoneAsObject(Pair.Value);
					const FZoneJsonArray* Dims = nullptr;
					const FZoneJsonArray* Fill = nullptr;
					if (!SimWorldEnums::ParseSize(Pair.Key, SizeClass) || !SizeObj.IsValid() || !SizeObj->TryGetArrayField(TEXT("size"), Dims) || Dims->Num() != 2)
					{
						OutErrors.Add(FString::Printf(TEXT("%s: sizes are small, medium, large, huge or vast, each {size: [w, h], fill: [min, max]}"), *Where));
						continue;
					}
					const int32 Slot = static_cast<int32>(SizeClass);
					Def.bSized[Slot] = true;
					Def.SizeFor[Slot] = FIntPoint(FMath::RoundToInt((*Dims)[0]->AsNumber()), FMath::RoundToInt((*Dims)[1]->AsNumber()));
					Def.FillFor[Slot] = FIntPoint(Def.FillMin, Def.FillMax);
					if (SizeObj->TryGetArrayField(TEXT("fill"), Fill) && Fill->Num() == 2)
					{
						Def.FillFor[Slot] = FIntPoint(FMath::RoundToInt((*Fill)[0]->AsNumber()), FMath::RoundToInt((*Fill)[1]->AsNumber()));
					}
					const FIntPoint Dim = Def.SizeFor[Slot];
					if (Dim.X < 16 || Dim.Y < 16 || Dim.X > 512 || Dim.Y > 512 || Def.FillFor[Slot].X < 0 || Def.FillFor[Slot].Y < Def.FillFor[Slot].X)
					{
						OutErrors.Add(FString::Printf(TEXT("%s %s: size is 16 to 512 cells, fill is [min, max]"), *Where, *Pair.Key));
					}
				}
			}
			const FString Under = ZoneString(*Obj, TEXT("under"));
			if (!Under.IsEmpty())
			{
				Def.Under = FName(*Under);
				if (Under != TEXT("sewers") && Under != TEXT("caves") && Under != TEXT("catacombs"))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: under is sewers, caves or catacombs"), *Where));
				}
			}
			Out.Kinds.Add(Def);
		}
	}
	return OutErrors.Num() == StartErrors;
}

bool FSimBuildingRules::LoadFromDirectory(const FString& Directory, FSimBuildingRules& Out, TArray<FString>& OutErrors)
{
	FString Text;
	const FString Path = FPaths::Combine(Directory, TEXT("buildings.json"));
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		OutErrors.Add(FString::Printf(TEXT("buildings.json: could not read %s"), *Path));
		return false;
	}
	return LoadFromString(Text, Out, OutErrors);
}

bool FSimBuildingRules::Validate(const FSimAreaRules& Areas, TArray<FString>& OutErrors) const
{
	const int32 StartErrors = OutErrors.Num();
	for (const FSimLocationDef& Location : Areas.Locations)
	{
		const FSimBuildingTemplate* Template = TemplateFor(Location.Id);
		if (!Template)
		{
			OutErrors.Add(FString::Printf(TEXT("buildings.json: no blueprint for place '%s'"), *Location.Id.ToString()));
			continue;
		}
		const bool bExit = Location.Role == ESimLocationRole::Exit;
		if (bExit != (Template->Anchor == ESimLotAnchor::Entry))
		{
			OutErrors.Add(FString::Printf(TEXT("buildings.json %s: exits (and only exits) use anchor 'entry'"), *Template->Id.ToString()));
		}
		if (Location.Role == ESimLocationRole::Site)
		{
			for (const FSimBlueprint& Print : Template->Variants)
			{
				if (!Print.Cells.ContainsByPredicate([](const FSimBlueprintCell& Cell) { return Cell.Cell == ESimZoneCell::Stairs; }))
				{
					OutErrors.Add(FString::Printf(TEXT("buildings.json %s: a site needs a way down '>' in every variant"), *Template->Id.ToString()));
					break;
				}
			}
		}
	}
	for (const FSimAreaDef& Area : Areas.Areas)
	{
		const FSimLayoutKindDef* Kind = FindKind(Area.Kind);
		if (!Kind)
		{
			OutErrors.Add(FString::Printf(TEXT("buildings.json: no layout kind for '%s'"), *Area.Kind.ToString()));
			continue;
		}
		// The whole settlement's houses and rows, and each quarter's.
		TArray<TPair<FString, const TArray<FName>*>> Fills;
		TArray<TPair<FString, const TArray<FName>*>> RowLists;
		const FString KindName = FString::Printf(TEXT("kind %s"), *Kind->Kind.ToString());
		Fills.Add({ KindName, &Kind->Fill });
		RowLists.Add({ KindName, &Kind->Rows });
		for (const FSimQuarterDef& Quarter : Kind->Quarters)
		{
			const FString QuarterName = FString::Printf(TEXT("kind %s quarter %s"), *Kind->Kind.ToString(), *Quarter.Quarter.ToString());
			Fills.Add({ QuarterName, &Quarter.Fill });
			RowLists.Add({ QuarterName, &Quarter.Rows });
			for (const FName& Place : Quarter.Places)
			{
				if (!Areas.Locations.ContainsByPredicate([&Place](const FSimLocationDef& Location) { return Location.Id == Place; }))
				{
					OutErrors.Add(FString::Printf(TEXT("buildings.json %s: unknown place '%s'"), *QuarterName, *Place.ToString()));
				}
			}
		}
		for (const TPair<FString, const TArray<FName>*>& List : Fills)
		{
			for (const FName& Fill : *List.Value)
			{
				if (!FindTemplate(Fill))
				{
					OutErrors.Add(FString::Printf(TEXT("buildings.json %s: unknown filler '%s'"), *List.Key, *Fill.ToString()));
				}
			}
		}
		for (const TPair<FString, const TArray<FName>*>& List : RowLists)
		{
			for (const FName& Row : *List.Value)
			{
				const FSimBuildingTemplate* Template = FindTemplate(Row);
				if (!Template)
				{
					OutErrors.Add(FString::Printf(TEXT("buildings.json %s: unknown row building '%s'"), *List.Key, *Row.ToString()));
					continue;
				}
				for (const FSimBlueprint& Print : Template->Variants)
				{
					if (Print.Front.X == INDEX_NONE)
					{
						OutErrors.Add(FString::Printf(TEXT("buildings.json %s: row building '%s' has a variant with no front door"), *List.Key, *Row.ToString()));
						break;
					}
				}
			}
		}
		if (!Kind->bSettlement)
		{
			for (const FName& Place : Area.Required)
			{
				const FSimBuildingTemplate* Template = TemplateFor(Place);
				if (Template && Template->Anchor == ESimLotAnchor::Center)
				{
					OutErrors.Add(FString::Printf(TEXT("buildings.json: %s is laid out as wilds, which have no middle for '%s'"), *Area.Kind.ToString(), *Place.ToString()));
				}
			}
		}
	}
	return OutErrors.Num() == StartErrors;
}

// ---------------------------------------------------------------- layout

int32 FSimZoneLayout::LowestLevel() const
{
	int32 Out = 0;
	for (const int32 Level : Levels)
	{
		Out = FMath::Min(Out, Level);
	}
	return Out;
}

int32 FSimZoneLayout::HighestLevel() const
{
	int32 Out = 0;
	for (const int32 Level : Levels)
	{
		Out = FMath::Max(Out, Level);
	}
	return Out;
}

void FSimZoneLayout::AddLevel(int32 Level)
{
	if (Levels.Num() == 0)
	{
		Levels.Add(0);
	}
	if (Levels.Contains(Level))
	{
		return;
	}
	Levels.Add(Level);
	const int32 Slab = Width * Height;
	Cells.AddUninitialized(Slab);
	LotAt.AddUninitialized(Slab);
	PropAt.AddUninitialized(Slab);
	for (int32 Index = Cells.Num() - Slab; Index < Cells.Num(); ++Index)
	{
		Cells[Index] = ESimZoneCell::Void;
		LotAt[Index] = INDEX_NONE;
		PropAt[Index] = INDEX_NONE;
	}
}

bool FSimZoneLayout::InBounds(const FIntVector& P) const
{
	return P.X >= 0 && P.Y >= 0 && P.X < Width && P.Y < Height && (P.Z == 0 || Levels.Contains(P.Z));
}

int32 FSimZoneLayout::ToIndex(const FIntVector& P) const
{
	const int32 Slab = P.Z == 0 ? 0 : Levels.IndexOfByKey(P.Z);
	return (Slab * Height + P.Y) * Width + P.X;
}

FIntVector FSimZoneLayout::ToCell(int32 Index) const
{
	const int32 Slab = Index / (Width * Height);
	const int32 Rest = Index % (Width * Height);
	return FIntVector(Rest % Width, Rest / Width, Levels.IsValidIndex(Slab) ? Levels[Slab] : 0);
}

bool FSimZoneLayout::IsWalkable(const FIntVector& P) const
{
	if (!InBounds(P))
	{
		return false;
	}
	const int32 Index = ToIndex(P);
	if (Cells[Index] == ESimZoneCell::SecretDoor)
	{
		const int32* Link = LinkAt.Find(Index);
		return Link && Links[*Link].IsUsable();
	}
	if (!ZoneIsOpen(Cells[Index]))
	{
		return false;
	}
	const int32 Prop = PropAt[Index];
	return Prop == INDEX_NONE || !Props[Prop].bBlocks;
}

int32 FSimZoneLayout::StepCost(const FIntVector& P) const
{
	return At(P) == ESimZoneCell::Rubble ? 2 : 1;
}

int32 FSimZoneLayout::LocationAt(const FIntVector& P) const
{
	if (!InBounds(P))
	{
		return INDEX_NONE;
	}
	const int32 Lot = LotAt[ToIndex(P)];
	return Lot != INDEX_NONE ? Lots[Lot].Location : INDEX_NONE;
}

int32 FSimZoneLayout::LinkAtCell(const FIntVector& P) const
{
	if (!InBounds(P))
	{
		return INDEX_NONE;
	}
	const int32* Found = LinkAt.Find(ToIndex(P));
	return Found ? *Found : INDEX_NONE;
}

TArray<int32> FSimZoneLayout::HiddenLinksNear(const FIntVector& P, int32 Reach) const
{
	TArray<int32> Out;
	for (int32 Index = 0; Index < Links.Num(); ++Index)
	{
		const FSimZoneLink& Link = Links[Index];
		if (!Link.bHidden)
		{
			continue;
		}
		// Seen from its upper end's level (a trap door from above, a secret door from either side).
		const FIntVector& End = Link.A;
		if (End.Z == P.Z && FMath::Max(FMath::Abs(End.X - P.X), FMath::Abs(End.Y - P.Y)) <= Reach)
		{
			Out.Add(Index);
		}
	}
	return Out;
}

TArray<int32> FSimZoneLayout::HiddenLinksNear(const FSimPos& Point, int32 Level, double Reach) const
{
	TArray<int32> Out;
	for (int32 Index = 0; Index < Links.Num(); ++Index)
	{
		const FSimZoneLink& Link = Links[Index];
		if (Link.bHidden && Link.A.Z == Level && SimGeo::Distance(PointOf(Link.A), Point) <= Reach)
		{
			Out.Add(Index);
		}
	}
	return Out;
}

int32 FSimZoneLayout::SolidCells(int32 Level) const
{
	if (!HasLevel(Level) && Level != 0)
	{
		return 0;
	}
	int32 Count = 0;
	for (int32 Y = 0; Y < Height; ++Y)
	{
		for (int32 X = 0; X < Width; ++X)
		{
			Count += Cells[ToIndex(FIntVector(X, Y, Level))] != ESimZoneCell::Void ? 1 : 0;
		}
	}
	return Count;
}

int32 FSimZoneLayout::LotOf(int32 Location) const
{
	if (Location == INDEX_NONE)
	{
		return INDEX_NONE;
	}
	return Lots.IndexOfByPredicate([Location](const FSimZoneLot& Lot) { return Lot.Location == Location; });
}

int32 FSimZoneLayout::EntryAt(const FIntVector& P) const
{
	return Entries.IndexOfByPredicate([&P](const FSimZoneEntry& Entry) { return Entry.Cells.Contains(P); });
}

int32 FSimZoneLayout::EntryFor(int32 Route) const
{
	if (Route == INDEX_NONE)
	{
		return INDEX_NONE;
	}
	return Entries.IndexOfByPredicate([Route](const FSimZoneEntry& Entry) { return Entry.Route == Route; });
}

const FSimZoneNpcPlacement* FSimZoneLayout::FindNpc(int32 Key) const
{
	return Npcs.FindByPredicate([Key](const FSimZoneNpcPlacement& Placement) { return Placement.Key == Key; });
}

// ---------------------------------------------------------------- generation

namespace
{
	/**
	 * A threshold (a turned building's doorway to the street, or a seam between pieces below ground) whose straight walk
	 * through clips the door's jamb (the cell picked past it lies too far to the side, so the walk comes at it slantwise)
	 * moves its far end to a cell nearby with a clear walk through, itself a clear walk from the old one. When bLast, a
	 * little further, from anywhere walkable; and a side opening on the surface still shut is no way in at all, and goes
	 * (a front door stays, whatever, and so does a seam below ground, which may be the only way back). The levels changed
	 * get their ground built again; true if any did (run it again: the new ground can shut another).
	 */
	bool ZoneMendThresholds(FSimZoneLayout& Layout, bool bLast)
	{
		TSet<int32> Changed;
		TArray<int32> Dropped;
		for (int32 LinkIndex = 0; LinkIndex < Layout.Links.Num(); ++LinkIndex)
		{
			FSimZoneLink& Link = Layout.Links[LinkIndex];
			const int32 Level = Link.A.Z;
			if (Link.Kind != ESimZoneLinkKind::Threshold || Link.B.Z != Level || !Layout.IsAtlas(Link.A) || Layout.IsAtlas(Link.B))
			{
				continue;
			}
			const FSimPos Door = Layout.PointOf(Link.A);
			const FSimPos Old = Layout.PointOf(Link.B);
			if (SimZoneLayout::CanWalk(Layout, Level, Old, Door))
			{
				continue;
			}
			FIntVector Best = FIntVector::NoneValue;
			double BestDistance = TNumericLimits<double>::Max();
			const int32 Reach = bLast ? 3 : 2;
			for (int32 DY = -Reach; DY <= Reach; ++DY)
			{
				for (int32 DX = -Reach; DX <= Reach; ++DX)
				{
					const FIntVector G(Link.B.X + DX, Link.B.Y + DY, Level);
					if ((DX == 0 && DY == 0) || G.X < 0 || G.Y < 0 || G.X >= Layout.GroundWidth() || G.Y >= Layout.Height
						|| !Layout.IsWalkable(G) || Layout.LinkAtCell(G) != INDEX_NONE)
					{
						continue;
					}
					const FSimPos Point = Layout.PointOf(G);
					const double Distance = SimGeo::Distance(Point, Door);
					if (Distance < BestDistance && SimZoneLayout::CanWalk(Layout, Level, Point, Door) && (bLast || SimZoneLayout::CanWalk(Layout, Level, Old, Point)))
					{
						BestDistance = Distance;
						Best = G;
					}
				}
			}
			if (Best == FIntVector::NoneValue)
			{
				if (bLast && Level == 0 && (!Layout.Lots.IsValidIndex(Link.Lot) || Layout.Lots[Link.Lot].Front != Link.A))
				{
					Dropped.Add(LinkIndex);
					Changed.Add(Level);
				}
				continue;
			}
			Layout.LinkAt.Remove(Layout.ToIndex(Link.B));
			Layout.LinkAt.Add(Layout.ToIndex(Best), LinkIndex);
			if (Layout.Lots.IsValidIndex(Link.Lot) && Layout.Lots[Link.Lot].FrontOutside == Link.B)
			{
				Layout.Lots[Link.Lot].FrontOutside = Best;
			}
			Link.B = Best;
			Changed.Add(Level);
		}
		if (Dropped.Num() > 0)
		{
			// (Nothing else holds a link's index yet: the cell lookup is laid again in the same order, later links winning.)
			for (int32 Index = Dropped.Num() - 1; Index >= 0; --Index)
			{
				Layout.Links.RemoveAt(Dropped[Index]);
			}
			Layout.LinkAt.Reset();
			for (int32 LinkIndex = 0; LinkIndex < Layout.Links.Num(); ++LinkIndex)
			{
				Layout.LinkAt.Add(Layout.ToIndex(Layout.Links[LinkIndex].A), LinkIndex);
				if (Layout.Links[LinkIndex].B != Layout.Links[LinkIndex].A)
				{
					Layout.LinkAt.Add(Layout.ToIndex(Layout.Links[LinkIndex].B), LinkIndex);
				}
			}
		}
		for (const int32 Level : Changed)
		{
			SimZoneLayout::BuildGround(Layout, Level, Layout.Grounds.FindOrAdd(Level));
		}
		return Changed.Num() > 0;
	}
}

bool SimZoneLayout::Generate(const FSimBuildingRules& Rules, const FSimWorld& World, const FSimArea& Area, const TArray<FSimZoneNpcRequest>& Npcs,
	FSimZoneLayout& OutLayout, TArray<FString>& OutErrors)
{
	OutLayout = FSimZoneLayout();
	const FSimLayoutKindDef* KindDef = Rules.FindKind(Area.Kind);
	if (!KindDef)
	{
		OutErrors.Add(FString::Printf(TEXT("%s: no layout for zone kind '%s'"), *Area.Name, *Area.Kind.ToString()));
		return false;
	}
	// If the places don't all fit, try again on a bigger map (an authored zone with a lot in it still gets laid out).
	const ESimZoneSize Size = World.Zones.IsValidIndex(Area.Zone) ? World.Zones[Area.Zone].Size : ESimZoneSize::Medium;
	const FSimLayoutKindDef ForSize = KindDef->ForSize(Size);
	TArray<FString> Errors;
	for (int32 Attempt = 0; Attempt < 3; ++Attempt)
	{
		Errors.Reset();
		FSimLayoutKindDef Sized = ForSize;
		Sized.Width = FMath::Min(512, ForSize.Width + Attempt * 8);
		Sized.Height = FMath::Min(512, ForSize.Height + Attempt * 8);
		OutLayout = FSimZoneLayout();
		OutLayout.Zone = Area.Zone;
		OutLayout.Kind = Area.Kind;
		OutLayout.Size = Size;
		OutLayout.Seed = Area.Seed;
		OutLayout.Width = Sized.Width;
		OutLayout.Height = Sized.Height;
		OutLayout.OutdoorWidth = Sized.Width;
		OutLayout.Warp.WidthMetres = Sized.Width * SimGeo::TileSize;
		OutLayout.Warp.HeightMetres = Sized.Height * SimGeo::TileSize;
		OutLayout.Levels.Add(0);
		OutLayout.Cells.Init(ESimZoneCell::Ground, OutLayout.Width * OutLayout.Height);
		OutLayout.LotAt.Init(INDEX_NONE, OutLayout.Cells.Num());
		OutLayout.PropAt.Init(INDEX_NONE, OutLayout.Cells.Num());

		FSimRng Rng(Area.Seed, ZoneLayoutStream + static_cast<uint64>(Attempt));
		FZoneBuilder Builder(Rules, Sized, OutLayout, Rng, Errors);
		Builder.MakeEntries(World, Area);
		if (Sized.bSettlement)
		{
			Builder.Settlement(Area);
		}
		else
		{
			Builder.Wilds(Area);
		}
		Builder.Scatter();
		Builder.Underground(Area);
		Builder.HiddenWays(World, Area);
		if (Errors.Num() == 0)
		{
			break;
		}
	}
	PlaceNpcs(OutLayout, Npcs, Errors);
	FSimRng ShapeRng(Area.Seed, ZoneLayoutStream + 97);
	Shape(OutLayout, ForSize, ShapeRng);
	BuildGrounds(OutLayout);
	for (int32 Pass = 0; Pass < 3 && ZoneMendThresholds(OutLayout, false); ++Pass)
	{
	}
	ZoneMendThresholds(OutLayout, true);
	OutErrors.Append(Errors);
	return Errors.Num() == 0;
}

bool SimZoneLayout::PlaceNpcs(FSimZoneLayout& Layout, const TArray<FSimZoneNpcRequest>& Npcs, TArray<FString>& OutErrors)
{
	bool bAll = true;
	const FName Any(TEXT("any"));
	for (const FSimZoneNpcRequest& Request : Npcs)
	{
		if (Layout.FindNpc(Request.Key))
		{
			continue;
		}
		const int32 LotIndex = Layout.LotOf(Request.Location);
		if (LotIndex == INDEX_NONE)
		{
			OutErrors.Add(FString::Printf(TEXT("zone %d: no lot for NPC %d's place %d"), Layout.Zone, Request.Key, Request.Location));
			bAll = false;
			continue;
		}
		int32 Chosen = INDEX_NONE;
		TArray<FName> Wanted = Request.Tags;
		Wanted.Add(Any);
		for (const FName& Tag : Wanted)
		{
			for (int32 Index = 0; Index < Layout.Spots.Num() && Chosen == INDEX_NONE; ++Index)
			{
				const FSimZoneSpot& Spot = Layout.Spots[Index];
				Chosen = Spot.Lot == LotIndex && Spot.Taken == INDEX_NONE && ZoneSpotTakes(Spot, Tag) ? Index : Chosen;
			}
		}
		for (int32 Index = 0; Index < Layout.Spots.Num() && Chosen == INDEX_NONE; ++Index)
		{
			const FSimZoneSpot& Spot = Layout.Spots[Index];
			Chosen = Spot.Lot == LotIndex && Spot.Taken == INDEX_NONE ? Index : Chosen;
		}
		FSimZoneNpcPlacement Placement;
		Placement.Key = Request.Key;
		Placement.Location = Request.Location;
		if (Chosen != INDEX_NONE)
		{
			Placement.Spot = Chosen;
			Placement.Cell = Layout.Spots[Chosen].Cell;
			Layout.Spots[Chosen].Taken = Layout.Npcs.Num();
		}
		else
		{
			// No spot left: the free cell of the lot nearest its middle, off the doorways.
			const FSimZoneLot& Lot = Layout.Lots[LotIndex];
			const FIntPoint Center = Lot.Min + Lot.Size / 2;
			int32 Best = MAX_int32;
			for (const FIntVector& P : Lot.Cells)
			{
				const bool bTaken = Layout.Npcs.ContainsByPredicate([&P](const FSimZoneNpcPlacement& Other) { return Other.Cell == P; })
					|| Layout.Spots.ContainsByPredicate([&P](const FSimZoneSpot& Spot) { return Spot.Cell == P; });
				const ESimZoneCell Kind = Layout.At(P);
				if (!Layout.IsWalkable(P) || bTaken || (Kind != ESimZoneCell::Floor && Kind != ESimZoneCell::Ground && Kind != ESimZoneCell::Road
					&& Kind != ESimZoneCell::Path) || Layout.EntryAt(P) != INDEX_NONE || Layout.LinkAtCell(P) != INDEX_NONE)
				{
					continue;
				}
				// The ground floor first.
				const int32 Distance = FMath::Abs(P.X - Center.X) + FMath::Abs(P.Y - Center.Y) + FMath::Abs(P.Z) * 1000;
				if (Distance < Best)
				{
					Best = Distance;
					Placement.Cell = P;
				}
			}
			if (Best == MAX_int32)
			{
				OutErrors.Add(FString::Printf(TEXT("zone %d: no room for NPC %d at %s"), Layout.Zone, Request.Key, *Lot.Template.ToString()));
				bAll = false;
				continue;
			}
		}
		Layout.Npcs.Add(Placement);
	}
	return bAll;
}

bool SimZoneLayout::CanStep(const FSimZoneLayout& Layout, const FIntVector& From, const FIntVector& To)
{
	return Layout.InBounds(From) && ZoneCanStep(Layout, From, To, false);
}

bool SimZoneLayout::FindPath(const FSimZoneLayout& Layout, const FIntVector& From, const FIntVector& To, TArray<FIntVector>& OutPath, bool bAllLinks)
{
	OutPath.Reset();
	if (!Layout.InBounds(From) || !ZoneWalkable(Layout, To, bAllLinks))
	{
		return false;
	}
	if (From == To)
	{
		OutPath.Add(From);
		return true;
	}
	TArray<int32> Cost;
	TArray<int32> Came;
	Cost.Init(MAX_int32, Layout.Cells.Num());
	Came.Init(INDEX_NONE, Layout.Cells.Num());
	// Each level apart costs at least a short climb.
	const auto Guess = [&To](const FIntVector& P)
	{
		const int32 DX = FMath::Abs(P.X - To.X);
		const int32 DY = FMath::Abs(P.Y - To.Y);
		return 10 * FMath::Max(DX, DY) + 4 * FMath::Min(DX, DY) + 10 * FMath::Abs(P.Z - To.Z);
	};
	FZoneHeap Heap;
	TArray<TPair<FIntVector, int32>> Next;
	const int32 Goal = Layout.ToIndex(To);
	Cost[Layout.ToIndex(From)] = 0;
	Heap.Push(Guess(From), Layout.ToIndex(From));
	while (Heap.Items.Num() > 0)
	{
		const TPair<int32, int32> Top = Heap.Pop();
		if (Top.Value == Goal)
		{
			break;
		}
		const FIntVector P = Layout.ToCell(Top.Value);
		if (Top.Key - Guess(P) > Cost[Top.Value])
		{
			continue;
		}
		ZoneNeighbours(Layout, P, bAllLinks, Next);
		for (const TPair<FIntVector, int32>& Step : Next)
		{
			const int32 NIndex = Layout.ToIndex(Step.Key);
			if (Cost[Top.Value] + Step.Value < Cost[NIndex])
			{
				Cost[NIndex] = Cost[Top.Value] + Step.Value;
				Came[NIndex] = Top.Value;
				Heap.Push(Cost[NIndex] + Guess(Step.Key), NIndex);
			}
		}
	}
	if (Cost[Goal] == MAX_int32)
	{
		return false;
	}
	for (int32 Index = Goal; Index != INDEX_NONE; Index = Came[Index])
	{
		OutPath.Add(Layout.ToCell(Index));
	}
	Algo::Reverse(OutPath);
	// A drop through a known sinkhole shows as the hole, then the cell below.
	for (int32 Index = OutPath.Num() - 1; Index > 0; --Index)
	{
		const FIntVector& A = OutPath[Index - 1];
		const FIntVector& B = OutPath[Index];
		const int32 Taken = Layout.LinkAtCell(A);
		if (B.Z != A.Z && (Taken == INDEX_NONE || Layout.Links[Taken].OtherEnd(A) != B))
		{
			const int32 Drop = Layout.LinkAtCell(B);
			if (Drop != INDEX_NONE && Layout.Links[Drop].Kind == ESimZoneLinkKind::Sinkhole)
			{
				OutPath.Insert(Layout.Links[Drop].A, Index);
			}
		}
	}
	return true;
}

FIntVector SimZoneLayout::NearestWalkable(const FSimZoneLayout& Layout, const FIntVector& Near)
{
	// Nearest on the ground (a turned building's cells lie far from their neighbours on the plan).
	double Best = 1.0e30;
	FIntVector Out = Near;
	const int32 Level = Layout.InBounds(FIntVector(0, 0, Near.Z)) ? Near.Z : 0;
	const FSimPos Target = Layout.PointOf(FIntVector(Near.X, Near.Y, Level));
	for (int32 Y = 0; Y < Layout.Height; ++Y)
	{
		for (int32 X = 0; X < Layout.Width; ++X)
		{
			const FIntVector P(X, Y, Level);
			if (!Layout.IsWalkable(P) || Layout.LinkAtCell(P) != INDEX_NONE)
			{
				continue;
			}
			const double Distance = (Layout.PointOf(P) - Target).SizeSquared() + 1.0e-6 * (FMath::Abs(X - Near.X) + FMath::Abs(Y - Near.Y));
			if (Distance < Best && !Layout.Npcs.ContainsByPredicate([&P](const FSimZoneNpcPlacement& Npc) { return Npc.Cell == P; }))
			{
				Best = Distance;
				Out = P;
			}
		}
	}
	return Out;
}

bool SimZoneLayout::Check(const FSimZoneLayout& Layout, const FSimArea& Area, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	const auto Fail = [&OutErrors, &Area](const FString& Text)
	{
		if (OutErrors.Num() < 200)
		{
			OutErrors.Add(FString::Printf(TEXT("%s (%s): %s"), *Area.Name, *Area.Kind.ToString(), *Text));
		}
	};
	const int32 Slabs = FMath::Max(1, Layout.Levels.Num());
	if (Layout.Cells.Num() != Layout.Width * Layout.Height * Slabs || Layout.LotAt.Num() != Layout.Cells.Num() || Layout.PropAt.Num() != Layout.Cells.Num())
	{
		Fail(TEXT("bad cell arrays"));
		return false;
	}
	for (const FSimAreaLocation& Place : Area.Locations)
	{
		if (Layout.LotOf(Place.Index) == INDEX_NONE)
		{
			Fail(FString::Printf(TEXT("%s has no lot"), *Place.Id.ToString()));
		}
	}
	for (int32 LotIndex = 0; LotIndex < Layout.Lots.Num(); ++LotIndex)
	{
		const FSimZoneLot& Lot = Layout.Lots[LotIndex];
		for (const FIntVector& P : Lot.Cells)
		{
			if (!Layout.InBounds(P) || Layout.LotAt[Layout.ToIndex(P)] != LotIndex)
			{
				Fail(FString::Printf(TEXT("%s overlaps another lot at %d,%d,%d"), *Lot.Template.ToString(), P.X, P.Y, P.Z));
				break;
			}
		}
	}
	for (int32 LinkIndex = 0; LinkIndex < Layout.Links.Num(); ++LinkIndex)
	{
		const FSimZoneLink& Link = Layout.Links[LinkIndex];
		const bool bEnds = Layout.InBounds(Link.A) && Layout.InBounds(Link.B) && Layout.LinkAtCell(Link.A) == LinkIndex && Layout.LinkAtCell(Link.B) == LinkIndex;
		if (!bEnds || (Link.Kind != ESimZoneLinkKind::SecretDoor && (!ZoneWalkable(Layout, Link.A, true) || !ZoneWalkable(Layout, Link.B, true))))
		{
			Fail(FString::Printf(TEXT("the %s at %d,%d,%d doesn't join two walkable cells"), SimZoneEnums::ToString(Link.Kind), Link.A.X, Link.A.Y, Link.A.Z));
		}
	}
	const int32 Site = Area.SiteLocation();
	if (Site != INDEX_NONE)
	{
		const int32 LotIndex = Layout.LotOf(Site);
		if (LotIndex != INDEX_NONE && Layout.Lots[LotIndex].Stairs.X == INDEX_NONE)
		{
			Fail(TEXT("the site has no way down"));
		}
	}
	const int32 Main = Layout.Entries.IndexOfByPredicate([](const FSimZoneEntry& Entry) { return Entry.bMain; });
	if (Main == INDEX_NONE)
	{
		Fail(TEXT("no main entry"));
		return false;
	}
	const FIntVector Start = Layout.Entries[Main].Cell;
	const TArray<bool> Reach = ZoneReach(Layout, Start, true);
	const TArray<bool> Plain = ZoneReach(Layout, Start, false);
	const auto Where = [&Layout](const FIntVector& P)
	{
		const int32 LotIndex = Layout.InBounds(P) ? Layout.LotAt[Layout.ToIndex(P)] : INDEX_NONE;
		return FString::Printf(TEXT("%d,%d,%d%s"), P.X, P.Y, P.Z, LotIndex != INDEX_NONE ? *FString::Printf(TEXT(" in %s"), *Layout.Lots[LotIndex].Template.ToString()) : TEXT(""));
	};
	const auto Reached = [&](const FIntVector& P, const FString& What)
	{
		if (!Layout.InBounds(P) || !Reach[Layout.ToIndex(P)])
		{
			Fail(FString::Printf(TEXT("can't walk to %s at %s"), *What, *Where(P)));
		}
	};
	for (const FSimZoneEntry& Entry : Layout.Entries)
	{
		for (const FIntVector& P : Entry.Cells)
		{
			Reached(P, Entry.bHidden ? TEXT("a hidden way") : TEXT("a way out"));
		}
	}
	for (int32 Index = 0; Index < Layout.Cells.Num(); ++Index)
	{
		const FIntVector P = Layout.ToCell(Index);
		const ESimZoneCell Kind = Layout.Cells[Index];
		if (Kind == ESimZoneCell::Door || Kind == ESimZoneCell::Stairs || Kind == ESimZoneCell::StairsUp || Kind == ESimZoneCell::StairsDown
			|| Kind == ESimZoneCell::Ladder || (Kind == ESimZoneCell::Floor && Layout.IsWalkable(P)))
		{
			Reached(P, SimZoneEnums::ToString(Kind));
		}
	}
	for (const FSimZoneSpot& Spot : Layout.Spots)
	{
		Reached(Spot.Cell, TEXT("a spot"));
	}
	for (const FSimZoneNpcPlacement& Npc : Layout.Npcs)
	{
		Reached(Npc.Cell, TEXT("an NPC"));
		if (Layout.LocationAt(Npc.Cell) != Npc.Location)
		{
			Fail(FString::Printf(TEXT("NPC %d stands outside their place"), Npc.Key));
		}
	}
	for (const FSimZoneLot& Lot : Layout.Lots)
	{
		if (Lot.Front.X != INDEX_NONE)
		{
			Reached(Lot.Front, FString::Printf(TEXT("the front of %s"), *Lot.Template.ToString()));
			if (Layout.InBounds(Lot.Front) && !Plain[Layout.ToIndex(Lot.Front)])
			{
				Fail(FString::Printf(TEXT("the front of %s is only reached through a hidden way"), *Lot.Template.ToString()));
			}
		}
	}
	// Nobody gets stuck: from the bottom of every one-way drop there's a way back to the main entry.
	for (const FSimZoneLink& Link : Layout.Links)
	{
		TArray<FIntVector> Back;
		if (Link.bOneWay && !FindPath(Layout, Link.B, Start, Back, true))
		{
			Fail(FString::Printf(TEXT("no way back up from the %s at %s"), SimZoneEnums::ToString(Link.Kind), *Where(Link.B)));
		}
	}
	return OutErrors.Num() == StartErrors;
}

void SimZoneLayout::ToCombatGrid(const FSimZoneLayout& Layout, const FIntVector& Center, int32 HalfWidth, int32 HalfHeight, FSimGrid& OutGrid,
	FIntPoint& OutOrigin)
{
	const int32 Level = Layout.InBounds(FIntVector(0, 0, Center.Z)) ? Center.Z : 0;
	// A box of the ground's own tiles round where the cell lies on the ground (the warp has moved it).
	const FIntPoint Centre = Layout.InBounds(Center) ? Layout.PointOf(Center).ToCell() : FIntPoint(Center.X, Center.Y);
	const int32 GroundWidth = Layout.GroundWidth();
	const FIntPoint Min(FMath::Clamp(Centre.X - HalfWidth, 0, GroundWidth - 1), FMath::Clamp(Centre.Y - HalfHeight, 0, Layout.Height - 1));
	const FIntPoint Max(FMath::Clamp(Centre.X + HalfWidth, 0, GroundWidth - 1), FMath::Clamp(Centre.Y + HalfHeight, 0, Layout.Height - 1));
	OutOrigin = Min;
	OutGrid = FSimGrid();
	OutGrid.Init((Max.X - Min.X + 1) * SimGeo::TileSize, (Max.Y - Min.Y + 1) * SimGeo::TileSize);

	// Cut from the same ground the party walks on: its wall segments clipped to the box, its solids and its patches.
	FSimGrid Built;
	const FSimGrid* Ground = Layout.GroundOf(Level);
	if (!Ground)
	{
		BuildGround(Layout, Level, Built);
		Ground = &Built;
	}
	const FSimPos Shift(Min.X * SimGeo::TileSize, Min.Y * SimGeo::TileSize);
	const double BoxW = OutGrid.WidthMetres();
	const double BoxH = OutGrid.HeightMetres();
	for (const FSimWall& Wall : Ground->Walls)
	{
		// Liang-Barsky against the box (in the cut's own metres).
		const FSimPos A = Wall.A - Shift;
		const FSimPos D = Wall.B - Wall.A;
		double T0 = 0.0;
		double T1 = 1.0;
		const double P[4] = { -D.X, D.X, -D.Y, D.Y };
		const double Q[4] = { A.X, BoxW - A.X, A.Y, BoxH - A.Y };
		bool bInside = true;
		for (int32 Side = 0; Side < 4 && bInside; ++Side)
		{
			if (FMath::Abs(P[Side]) < 1.0e-9)
			{
				bInside = Q[Side] >= 0.0;
				continue;
			}
			const double T = Q[Side] / P[Side];
			if (P[Side] < 0.0)
			{
				T0 = FMath::Max(T0, T);
			}
			else
			{
				T1 = FMath::Min(T1, T);
			}
			bInside = T0 <= T1;
		}
		if (bInside && T1 - T0 > 1.0e-6)
		{
			FSimWall& Cut = OutGrid.Walls.Add_GetRef(Wall);
			Cut.A = A + D * T0;
			Cut.B = A + D * T1;
		}
	}
	// Every solid and patch sits inside its cell: keep the ones whose middle is in the box.
	auto MiddleInBox = [&Shift, BoxW, BoxH](const TArray<FSimPos>& Points)
	{
		FSimPos Middle(0.0, 0.0);
		for (const FSimPos& Point : Points)
		{
			Middle = Middle + Point;
		}
		Middle = Points.Num() > 0 ? Middle * (1.0 / Points.Num()) - Shift : FSimPos(-1.0, -1.0);
		return Middle.X >= 0.0 && Middle.Y >= 0.0 && Middle.X < BoxW && Middle.Y < BoxH;
	};
	for (const FSimSolid& Solid : Ground->Solids)
	{
		if (MiddleInBox(Solid.Points))
		{
			FSimSolid& Cut = OutGrid.Solids.Add_GetRef(Solid);
			for (FSimPos& Point : Cut.Points)
			{
				Point = Point - Shift;
			}
		}
	}
	for (const FSimPatch& Patch : Ground->Patches)
	{
		if (MiddleInBox(Patch.Points))
		{
			FSimPatch& Cut = OutGrid.Patches.Add_GetRef(Patch);
			for (FSimPos& Point : Cut.Points)
			{
				Point = Point - Shift;
			}
		}
	}
	OutGrid.MarkGeometryChanged();
}

FString SimZoneLayout::ToAscii(const FSimZoneLayout& Layout, int32 Level)
{
	FString Out;
	if (!Layout.InBounds(FIntVector(0, 0, Level)))
	{
		return Out;
	}
	for (int32 Y = 0; Y < Layout.Height; ++Y)
	{
		for (int32 X = 0; X < Layout.Width; ++X)
		{
			const FIntVector P(X, Y, Level);
			const int32 Index = Layout.ToIndex(P);
			TCHAR Char = TEXT('?');
			switch (Layout.Cells[Index])
			{
			case ESimZoneCell::Ground: Char = TEXT('.'); break;
			case ESimZoneCell::Road: Char = TEXT('_'); break;
			case ESimZoneCell::Path: Char = TEXT(':'); break;
			case ESimZoneCell::Floor: Char = TEXT('-'); break;
			case ESimZoneCell::Wall: Char = TEXT('#'); break;
			case ESimZoneCell::Door: Char = TEXT('D'); break;
			case ESimZoneCell::Fence: Char = TEXT('='); break;
			case ESimZoneCell::Water: Char = TEXT('~'); break;
			case ESimZoneCell::Tree: Char = TEXT('T'); break;
			case ESimZoneCell::Rock: Char = TEXT('R'); break;
			case ESimZoneCell::Rubble: Char = TEXT('*'); break;
			case ESimZoneCell::Stairs: Char = TEXT('>'); break;
			case ESimZoneCell::Void: Char = TEXT(' '); break;
			case ESimZoneCell::StairsUp: Char = TEXT('^'); break;
			case ESimZoneCell::StairsDown: Char = TEXT('v'); break;
			case ESimZoneCell::Ladder: Char = TEXT('H'); break;
			case ESimZoneCell::Hatch: Char = TEXT('%'); break;
			case ESimZoneCell::SecretDoor: Char = TEXT('$'); break;
			case ESimZoneCell::Hole: Char = TEXT('U'); break;
			case ESimZoneCell::Covered: Char = TEXT(','); break;
			default: break;
			}
			if (Layout.PropAt[Index] != INDEX_NONE)
			{
				Char = TEXT('o');
			}
			const int32 Entry = Layout.EntryAt(P);
			if (Entry != INDEX_NONE)
			{
				Char = Layout.Entries[Entry].bHidden ? TEXT('?') : TEXT('E');
			}
			if (Layout.Npcs.ContainsByPredicate([&P](const FSimZoneNpcPlacement& Npc) { return Npc.Cell == P; }))
			{
				Char = TEXT('@');
			}
			Out.AppendChar(Char);
		}
		Out.AppendChar(TEXT('\n'));
	}
	return Out;
}

FString SimZoneLayout::ToSvg(const FSimZoneLayout& Layout, const FSimArea& Area, const FSimWorld& World, const TMap<int32, FString>& NpcNames,
	int32 PixelsPerCell, int32 Level)
{
	if (!Layout.InBounds(FIntVector(0, 0, Level)))
	{
		Level = 0;
	}
	const int32 C = FMath::Max(4, PixelsPerCell);
	const auto Escape = [](const FString& Text)
	{
		return Text.Replace(TEXT("&"), TEXT("&amp;")).Replace(TEXT("<"), TEXT("&lt;")).Replace(TEXT(">"), TEXT("&gt;"));
	};
	FString Out = FString::Printf(TEXT("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" font-family=\"sans-serif\">\n"),
		Layout.Width * C, Layout.Height * C + 24);
	Out += FString::Printf(TEXT("<rect width=\"100%%\" height=\"100%%\" fill=\"#20241f\"/>\n<text x=\"6\" y=\"%d\" fill=\"#ddd\" font-size=\"14\">%s (%s, %s, %dx%d, level %d)</text>\n"),
		Layout.Height * C + 17, *Escape(Area.Name), *Area.Kind.ToString(), SimWorldEnums::ToString(Layout.Size), Layout.Width, Layout.Height, Level);
	const int32 First = Layout.ToIndex(FIntVector(0, 0, Level));
	for (int32 Local = 0; Local < Layout.Width * Layout.Height; ++Local)
	{
		const int32 Index = First + Local;
		const TCHAR* Fill = TEXT("#6f8f4e");
		switch (Layout.Cells[Index])
		{
		case ESimZoneCell::Road: Fill = TEXT("#a89f8c"); break;
		case ESimZoneCell::Path: Fill = TEXT("#a88f62"); break;
		case ESimZoneCell::Floor: Fill = TEXT("#d9c39a"); break;
		case ESimZoneCell::Wall: Fill = TEXT("#3b3632"); break;
		case ESimZoneCell::Door: Fill = TEXT("#8a5a2b"); break;
		case ESimZoneCell::Fence: Fill = TEXT("#7d6a4a"); break;
		case ESimZoneCell::Water: Fill = TEXT("#3f6fa0"); break;
		case ESimZoneCell::Tree: Fill = TEXT("#2f5a2a"); break;
		case ESimZoneCell::Rock: Fill = TEXT("#6b6b6b"); break;
		case ESimZoneCell::Rubble: Fill = TEXT("#8c8070"); break;
		case ESimZoneCell::Stairs: Fill = TEXT("#111111"); break;
		case ESimZoneCell::Void: Fill = TEXT("#141414"); break;
		case ESimZoneCell::StairsUp: Fill = TEXT("#f0f0f0"); break;
		case ESimZoneCell::StairsDown: Fill = TEXT("#505050"); break;
		case ESimZoneCell::Ladder: Fill = TEXT("#c08a3a"); break;
		case ESimZoneCell::Hatch: Fill = TEXT("#6a4a2a"); break;
		case ESimZoneCell::SecretDoor: Fill = TEXT("#7a3a8a"); break;
		case ESimZoneCell::Hole: Fill = TEXT("#000000"); break;
		case ESimZoneCell::Covered: Fill = TEXT("#5a7840"); break;
		default: break;
		}
		if (Level != 0 && Layout.Cells[Index] == ESimZoneCell::Floor)
		{
			Fill = Level < 0 ? TEXT("#8a8070") : TEXT("#c9b48c");
		}
		Out += FString::Printf(TEXT("<rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\" fill=\"%s\"/>"), (Local % Layout.Width) * C, (Local / Layout.Width) * C, C, C, Fill);
		if (Local % Layout.Width == Layout.Width - 1)
		{
			Out += TEXT("\n");
		}
	}
	for (const FSimZoneProp& Prop : Layout.Props)
	{
		if (Prop.Cell.Z != Level)
		{
			continue;
		}
		Out += FString::Printf(TEXT("<rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\" fill=\"%s\" stroke=\"#222\" stroke-width=\"0.5\"><title>%s</title></rect>\n"),
			Prop.Cell.X * C + C / 6, Prop.Cell.Y * C + C / 6, C - C / 3, C - C / 3, Prop.bBlocks ? TEXT("#9b6b3d") : TEXT("#c9a26b"), *Prop.Id.ToString());
	}
	for (const FSimZoneLot& Lot : Layout.Lots)
	{
		if (Level < Lot.LowestLevel || Level > Lot.HighestLevel)
		{
			continue;
		}
		const bool bPlace = Lot.Location != INDEX_NONE && Area.Locations.IsValidIndex(Lot.Location);
		Out += FString::Printf(TEXT("<rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\" fill=\"none\" stroke=\"%s\" stroke-width=\"1\" stroke-dasharray=\"3,2\"/>\n"),
			Lot.Min.X * C, Lot.Min.Y * C, Lot.Size.X * C, Lot.Size.Y * C, bPlace ? TEXT("#ffe08a") : TEXT("#888"));
		if (bPlace)
		{
			Out += FString::Printf(TEXT("<text x=\"%d\" y=\"%d\" fill=\"#fff4c8\" font-size=\"11\" stroke=\"#000\" stroke-width=\"2.5\" paint-order=\"stroke\">%s</text>\n"),
				Lot.Min.X * C + 2, FMath::Max(10, Lot.Min.Y * C - 2), *Escape(Area.Locations[Lot.Location].Name));
		}
	}
	for (const FSimZoneLink& Link : Layout.Links)
	{
		for (const FIntVector& End : { Link.A, Link.B })
		{
			if (End.Z == Level)
			{
				Out += FString::Printf(TEXT("<circle cx=\"%d\" cy=\"%d\" r=\"%d\" fill=\"none\" stroke=\"%s\" stroke-width=\"2\"><title>%s</title></circle>\n"),
					End.X * C + C / 2, End.Y * C + C / 2, C / 2, Link.bHidden ? TEXT("#ff4fd8") : TEXT("#4fd8ff"), SimZoneEnums::ToString(Link.Kind));
			}
		}
	}
	for (const FSimZoneEntry& Entry : Layout.Entries)
	{
		if (Entry.Cell.Z != Level)
		{
			continue;
		}
		const FString To = World.Zones.IsValidIndex(Entry.To) ? World.Zones[Entry.To].Name : FString(TEXT("the way out"));
		const int32 X = FMath::Clamp(Entry.Cell.X * C, 4, Layout.Width * C - 90);
		const int32 Y = FMath::Clamp(Entry.Cell.Y * C + C / 2, 12, Layout.Height * C - 4);
		Out += FString::Printf(TEXT("<circle cx=\"%d\" cy=\"%d\" r=\"%d\" fill=\"%s\"/>"), Entry.Cell.X * C + C / 2, Entry.Cell.Y * C + C / 2, C / 2,
			Entry.bHidden ? TEXT("#c050ff") : TEXT("#ffffff"));
		Out += FString::Printf(TEXT("<text x=\"%d\" y=\"%d\" fill=\"%s\" font-size=\"10\" stroke=\"#000\" stroke-width=\"2.5\" paint-order=\"stroke\">%s%s%s</text>\n"),
			X, Y, Entry.bHidden ? TEXT("#e6b8ff") : TEXT("#ffffff"), Entry.bHidden ? TEXT("hidden way to ") : TEXT("to "), *Escape(To),
			Entry.bMain ? TEXT(" (main)") : TEXT(""));
	}
	for (const FSimZoneNpcPlacement& Npc : Layout.Npcs)
	{
		if (Npc.Cell.Z != Level)
		{
			continue;
		}
		const FString* Name = NpcNames.Find(Npc.Key);
		Out += FString::Printf(TEXT("<circle cx=\"%d\" cy=\"%d\" r=\"%d\" fill=\"#ff5a4f\" stroke=\"#000\"><title>%s</title></circle>"),
			Npc.Cell.X * C + C / 2, Npc.Cell.Y * C + C / 2, C / 2 - 1, Name ? *Escape(*Name) : TEXT("NPC"));
		if (Name)
		{
			Out += FString::Printf(TEXT("<text x=\"%d\" y=\"%d\" fill=\"#ffd0cc\" font-size=\"9\" stroke=\"#000\" stroke-width=\"2\" paint-order=\"stroke\">%s</text>"),
				Npc.Cell.X * C + C, Npc.Cell.Y * C + C - 2, *Escape(*Name));
		}
		Out += TEXT("\n");
	}
	Out += TEXT("</svg>\n");
	return Out;
}

namespace
{
	/** The ground's colour in a kind of quarter (the pictures). */
	const TCHAR* QuarterTint(FName Kind)
	{
		const FString Name = Kind.ToString();
		if (Name == TEXT("market"))
		{
			return TEXT("#8a8f4e");
		}
		if (Name == TEXT("rich") || Name == TEXT("green"))
		{
			return TEXT("#5e9a4c");
		}
		if (Name == TEXT("poor"))
		{
			return TEXT("#7e8160");
		}
		if (Name == TEXT("craft") || Name == TEXT("farms"))
		{
			return TEXT("#86804f");
		}
		return TEXT("#6f8f4e");
	}
}

FString SimZoneLayout::ToGroundSvg(const FSimZoneLayout& Layout, const FSimArea& Area, int32 PixelsPerMetre, int32 Level)
{
	if (!Layout.InBounds(FIntVector(0, 0, Level)))
	{
		Level = 0;
	}
	const double Scale = FMath::Max(2, PixelsPerMetre);
	const double Tile = SimGeo::TileSize;
	const auto Escape = [](const FString& Text)
	{
		return Text.Replace(TEXT("&"), TEXT("&amp;")).Replace(TEXT("<"), TEXT("&lt;")).Replace(TEXT(">"), TEXT("&gt;"));
	};
	const int32 GroundWidth = Layout.GroundWidth();
	const int32 PixelW = FMath::CeilToInt(GroundWidth * Tile * Scale);
	const int32 PixelH = FMath::CeilToInt(Layout.Height * Tile * Scale);
	FString Out = FString::Printf(TEXT("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%d\" height=\"%d\" font-family=\"sans-serif\">\n"), PixelW, PixelH + 24);
	Out += FString::Printf(TEXT("<rect width=\"100%%\" height=\"100%%\" fill=\"#20241f\"/>\n<text x=\"6\" y=\"%d\" fill=\"#ddd\" font-size=\"14\">%s on the ground (%s, %dx%d m, level %d, %d frames, %d turned buildings)</text>\n"),
		PixelH + 17, *Escape(Area.Name), *Area.Kind.ToString(), FMath::RoundToInt(GroundWidth * Tile), FMath::RoundToInt(Layout.Height * Tile), Level, Layout.Warp.Frames.Num(),
		Layout.Warp.Pieces.Num());
	auto Pt = [&Layout, Scale](const FSimPos& Plan)
	{
		const FSimPos World = Layout.Warp.ToWorld(Plan);
		return FString::Printf(TEXT("%.1f,%.1f"), World.X * Scale, World.Y * Scale);
	};
	// Every cell as the four-cornered patch it becomes (wall cells as the floor round them: the walls are drawn as lines):
	// the ground's own, its roads, then the turned buildings over them.
	auto DrawCells = [&](int32 FromX, int32 ToX)
	{
	for (int32 Y = 0; Y < Layout.Height; ++Y)
	{
		for (int32 X = FromX; X < ToX; ++X)
		{
			const FIntVector P(X, Y, Level);
			const ESimZoneCell Cell = Layout.At(P);
			if (Cell == ESimZoneCell::Void && Layout.IsAtlas(P))
			{
				continue;
			}
			const TCHAR* Fill = TEXT("#6f8f4e");
			switch (Cell)
			{
			case ESimZoneCell::Floor:
			case ESimZoneCell::Wall:
			case ESimZoneCell::SecretDoor: Fill = Level < 0 ? TEXT("#8a8070") : TEXT("#d9c39a"); break;
			case ESimZoneCell::Door: Fill = TEXT("#8a5a2b"); break;
			case ESimZoneCell::Road: Fill = TEXT("#a89f8c"); break;
			case ESimZoneCell::Path: Fill = TEXT("#a88f62"); break;
			case ESimZoneCell::Water: Fill = TEXT("#3f6fa0"); break;
			case ESimZoneCell::Rubble: Fill = TEXT("#8c8070"); break;
			case ESimZoneCell::Stairs:
			case ESimZoneCell::StairsDown:
			case ESimZoneCell::Hole: Fill = TEXT("#111111"); break;
			case ESimZoneCell::Void: Fill = TEXT("#141414"); break;
			case ESimZoneCell::StairsUp: Fill = TEXT("#f0f0f0"); break;
			case ESimZoneCell::Ladder: Fill = TEXT("#c08a3a"); break;
			case ESimZoneCell::Hatch: Fill = TEXT("#6a4a2a"); break;
			default: break;
			}
			if (Cell == ESimZoneCell::Wall && Layout.LotAt[Layout.ToIndex(P)] == INDEX_NONE)
			{
				Fill = TEXT("#6f8f4e");
			}
			// Open ground tinted by its quarter, so they show.
			if (Level == 0 && !Layout.IsAtlas(P) && FCString::Strcmp(Fill, TEXT("#6f8f4e")) == 0)
			{
				const int32 Quarter = Layout.QuarterOf(SimZoneLayout::PlanCentre(P));
				Fill = Layout.Quarters.IsValidIndex(Quarter) ? QuarterTint(Layout.Quarters[Quarter].Kind) : Fill;
			}
			// (The cell's own corners, a hair inside, so a turned building's patch doesn't take its neighbour's piece.)
			const double In = 1.0e-4;
			Out += FString::Printf(TEXT("<polygon points=\"%s %s %s %s\" fill=\"%s\" stroke=\"%s\" stroke-width=\"0.6\"/>"),
				*Pt(FSimPos(X * Tile + In, Y * Tile + In)), *Pt(FSimPos((X + 1) * Tile - In, Y * Tile + In)), *Pt(FSimPos((X + 1) * Tile - In, (Y + 1) * Tile - In)),
				*Pt(FSimPos(X * Tile + In, (Y + 1) * Tile - In)), Fill, Fill);
		}
		Out += TEXT("\n");
	}
	};
	DrawCells(0, GroundWidth);
	// Roads and trails as round patches over the ground, so their edges run smooth (the view draws them the same way).
	for (int32 Y = 0; Y < Layout.Height; ++Y)
	{
		for (int32 X = 0; X < GroundWidth; ++X)
		{
			const FIntVector P(X, Y, Level);
			const ESimZoneCell Cell = Layout.At(P);
			if (Cell == ESimZoneCell::Road || Cell == ESimZoneCell::Path)
			{
				// A round patch, and a band to each road neighbour of the same kind (right, down and both diagonals down).
				const TCHAR* Colour = Cell == ESimZoneCell::Road ? TEXT("#a89f8c") : TEXT("#a88f62");
				const FSimPos Where = Layout.PointOf(P);
				Out += FString::Printf(TEXT("<circle cx=\"%.1f\" cy=\"%.1f\" r=\"%.1f\" fill=\"%s\"/>"), Where.X * Scale, Where.Y * Scale, RoadRound * Scale, Colour);
				for (const FIntVector& Step : { FIntVector(1, 0, 0), FIntVector(0, 1, 0), FIntVector(1, 1, 0), FIntVector(-1, 1, 0) })
				{
					const FIntVector Next = P + Step;
					if (Layout.InBounds(Next) && Layout.At(Next) == Cell)
					{
						const FSimPos There = Layout.PointOf(Next);
						Out += FString::Printf(TEXT("<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"%s\" stroke-width=\"%.1f\"/>"),
							Where.X * Scale, Where.Y * Scale, There.X * Scale, There.Y * Scale, Colour, 2.0 * RoadRound * Scale);
					}
				}
			}
		}
	}
	DrawCells(GroundWidth, Layout.Width);
	if (const FSimGrid* Ground = Layout.GroundOf(Level))
	{
		for (const FSimSolid& Solid : Ground->Solids)
		{
			FString Points;
			for (const FSimPos& Point : Solid.Points)
			{
				Points += FString::Printf(TEXT("%.1f,%.1f "), Point.X * Scale, Point.Y * Scale);
			}
			Out += FString::Printf(TEXT("<polygon points=\"%s\" fill=\"%s\" stroke=\"#111\" stroke-width=\"0.5\"/>"), *Points,
				Solid.Kind == FName(TEXT("tree")) ? TEXT("#2f5a2a") : (Solid.Kind == FName(TEXT("rock")) ? TEXT("#6b6b6b") : (Solid.bLow ? TEXT("#c9a26b") : TEXT("#9b6b3d"))));
		}
		Out += TEXT("\n");
		for (const FSimWall& Wall : Ground->Walls)
		{
			const bool bEdge = Wall.Thickness < 0.15;
			Out += FString::Printf(TEXT("<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"%s\" stroke-width=\"%.1f\" stroke-linecap=\"round\"/>"),
				Wall.A.X * Scale, Wall.A.Y * Scale, Wall.B.X * Scale, Wall.B.Y * Scale,
				bEdge ? TEXT("#5d8fc0") : (Wall.bLow ? TEXT("#7d6a4a") : TEXT("#2a2622")), FMath::Max(1.0, (bEdge ? 0.1 : Wall.Thickness) * Scale));
		}
		Out += TEXT("\n");
	}
	for (const FSimZoneLot& Lot : Layout.Lots)
	{
		if (Lot.Location == INDEX_NONE || !Area.Locations.IsValidIndex(Lot.Location) || Level < Lot.LowestLevel || Level > Lot.HighestLevel)
		{
			continue;
		}
		const FIntVector At = Lot.Front.X != INDEX_NONE ? Lot.Front : FIntVector(Lot.Min.X + Lot.Size.X / 2, Lot.Min.Y + Lot.Size.Y / 2, Level);
		const FSimPos Where = Layout.PointOf(FIntVector(At.X, At.Y, Level));
		Out += FString::Printf(TEXT("<text x=\"%.1f\" y=\"%.1f\" fill=\"#fff\" font-size=\"12\" stroke=\"#000\" stroke-width=\"3\" paint-order=\"stroke\">%s</text>\n"),
			Where.X * Scale, Where.Y * Scale, *Escape(Area.Locations[Lot.Location].Name));
	}
	// The quarters' names (and kinds) at their middles.
	for (const FSimZoneQuarter& Quarter : Layout.Quarters)
	{
		Out += FString::Printf(TEXT("<text x=\"%.1f\" y=\"%.1f\" fill=\"#ffe9a8\" font-size=\"16\" font-style=\"italic\" text-anchor=\"middle\" stroke=\"#000\" stroke-width=\"3\" paint-order=\"stroke\">%s (%s)</text>\n"),
			Quarter.Centre.X * Scale, Quarter.Centre.Y * Scale, *Escape(Quarter.Name), *Quarter.Kind.ToString());
	}
	Out += TEXT("</svg>\n");
	return Out;
}

// ---- Gridless ground (Sam, 2026-12-01: the zone map moves off the grid with the fights) ----

namespace
{
	/** What a cell is for the walls: 0 nothing, 1 a wall (or an unfound secret door), 2 a fence, 3 an opening in a wall. */
	int32 ZoneWallKind(const FSimZoneLayout& Layout, int32 X, int32 Y, int32 Level)
	{
		const FIntVector P(X, Y, Level);
		if (!Layout.InBounds(P))
		{
			return 0;
		}
		switch (Layout.At(P))
		{
		case ESimZoneCell::Wall:
			return 1;
		case ESimZoneCell::Fence:
			return 2;
		case ESimZoneCell::Door:
			return 3;
		case ESimZoneCell::SecretDoor:
		{
			const int32 Link = Layout.LinkAtCell(P);
			return Link != INDEX_NONE && Layout.Links[Link].IsUsable() ? 3 : 1;
		}
		default:
			return 0;
		}
	}

	/** A steady random number in [0, 1) for a cell and a purpose: trees and rocks sit off their cell's middle, and vary. */
	double ZoneCellNoise(const FSimZoneLayout& Layout, const FIntVector& P, uint64 Salt)
	{
		uint64 H = Layout.Seed ^ (Salt * 0x9E3779B97F4A7C15ull);
		H ^= static_cast<uint64>(static_cast<uint32>(P.X)) * 0xBF58476D1CE4E5B9ull;
		H ^= static_cast<uint64>(static_cast<uint32>(P.Y)) * 0x94D049BB133111EBull;
		H ^= static_cast<uint64>(static_cast<uint32>(P.Z + 64)) * 0xD6E8FEB86659FD93ull;
		H = (H ^ (H >> 30)) * 0xBF58476D1CE4E5B9ull;
		H = (H ^ (H >> 27)) * 0x94D049BB133111EBull;
		H ^= H >> 31;
		return static_cast<double>(H >> 11) / static_cast<double>(1ull << 53);
	}

	/** A regular polygon round a point (a trunk, a boulder). */
	FSimSolid ZoneRoundSolid(const FSimPos& Centre, double Radius, int32 Sides, bool bLow, const TCHAR* Kind)
	{
		FSimSolid Solid;
		Solid.bLow = bLow;
		Solid.Kind = FName(Kind);
		for (int32 Index = 0; Index < Sides; ++Index)
		{
			const double Angle = 2.0 * UE_DOUBLE_PI * (Index + 0.5) / Sides;
			Solid.Points.Add(Centre + FSimPos(FMath::Cos(Angle), FMath::Sin(Angle)) * Radius);
		}
		return Solid;
	}
}

FSimPos SimZoneLayout::PlanCentre(const FIntVector& Cell)
{
	return FSimPos(FIntPoint(Cell.X, Cell.Y));
}

FIntVector SimZoneLayout::PlanCellAt(const FSimPos& Plan, int32 Level)
{
	const FIntPoint Tile = Plan.ToCell();
	return FIntVector(Tile.X, Tile.Y, Level);
}

FSimPos FSimZoneLayout::PointOf(const FIntVector& Cell) const
{
	return Warp.ToWorld(SimZoneLayout::PlanCentre(Cell));
}

FIntVector FSimZoneLayout::CellOf(const FSimPos& Point, int32 Level) const
{
	return SimZoneLayout::PlanCellAt(PlanOf(Point, Level), Level);
}

int32 FSimZoneLayout::QuarterOf(const FSimPos& Point) const
{
	const FIntPoint Cell = Point.ToCell();
	const int32 Across = GroundWidth();
	if (Cell.X < 0 || Cell.Y < 0 || Cell.X >= Across || Cell.Y >= Height || QuarterAt.Num() != Across * Height)
	{
		return INDEX_NONE;
	}
	return QuarterAt[Cell.Y * Across + Cell.X];
}

FSimPos FSimZoneLayout::PlanOf(const FSimPos& Point, int32 Level) const
{
	// A turned building where it has a cell on this level (its own rectangle or the ring round it), else the ground.
	if (const TArray<int32>* Near = Warp.PiecesNear(Point))
	{
		for (const int32 Index : *Near)
		{
			const FSimZonePiece& Piece = Warp.Pieces[Index];
			const FSimPos Plan = Piece.ToPlan(Point);
			const FIntVector Cell = SimZoneLayout::PlanCellAt(Plan, Level);
			if (Cell.X >= Piece.Min.X - 1 && Cell.Y >= Piece.Min.Y - 1 && Cell.X <= Piece.Min.X + Piece.Size.X && Cell.Y <= Piece.Min.Y + Piece.Size.Y
				&& InBounds(Cell) && At(Cell) != ESimZoneCell::Void)
			{
				return Plan;
			}
		}
	}
	return Warp.ToPlan(Point);
}

double FSimZoneLayout::AngleOf(const FIntVector& Cell) const
{
	return Warp.AngleAt(SimZoneLayout::PlanCentre(Cell));
}

// ---- Organic zones: the warp (Sam, 2026-12-01: "full organic rewrite") ----

namespace
{
	double ZoneSmooth(double T)
	{
		T = FMath::Clamp(T, 0.0, 1.0);
		return T * T * (3.0 - 2.0 * T);
	}

	/** How far a point is outside a box (0 inside). */
	double ZoneOutside(const FSimPos& P, const FSimPos& Min, const FSimPos& Max)
	{
		const double DX = FMath::Max3(Min.X - P.X, 0.0, P.X - Max.X);
		const double DY = FMath::Max3(Min.Y - P.Y, 0.0, P.Y - Max.Y);
		return FMath::Sqrt(DX * DX + DY * DY);
	}

	/** The gap between two boxes (0 if they touch). */
	double ZoneBoxGap(const FSimPos& MinA, const FSimPos& MaxA, const FSimPos& MinB, const FSimPos& MaxB)
	{
		const double DX = FMath::Max3(MinB.X - MaxA.X, 0.0, MinA.X - MaxB.X);
		const double DY = FMath::Max3(MinB.Y - MaxA.Y, 0.0, MinA.Y - MaxB.Y);
		return FMath::Sqrt(DX * DX + DY * DY);
	}

	/** The warp's derivatives at a plan point: where +X and +Y of the plan go (central differences). */
	void ZoneWarpAxes(const FSimZoneWarp& Warp, const FSimPos& Plan, bool bBendOnly, FSimPos& OutX, FSimPos& OutY)
	{
		const double H = 0.05;
		if (bBendOnly)
		{
			OutX = (Warp.Bend(Plan + FSimPos(H, 0.0)) - Warp.Bend(Plan - FSimPos(H, 0.0))) / (2.0 * H);
			OutY = (Warp.Bend(Plan + FSimPos(0.0, H)) - Warp.Bend(Plan - FSimPos(0.0, H))) / (2.0 * H);
		}
		else
		{
			OutX = (Warp.ToWorld(Plan + FSimPos(H, 0.0)) - Warp.ToWorld(Plan - FSimPos(H, 0.0))) / (2.0 * H);
			OutY = (Warp.ToWorld(Plan + FSimPos(0.0, H)) - Warp.ToWorld(Plan - FSimPos(0.0, H))) / (2.0 * H);
		}
	}

	/**
	 * The worst squash and stretch of the warp over a box of the plan, sampled every Step metres: the least and most a
	 * direction is scaled (the derivatives' singular values), so shear counts as well as area.
	 */
	void ZoneWarpRange(const FSimZoneWarp& Warp, const FSimPos& Min, const FSimPos& Max, double Step, bool bBendOnly, double& OutLow, double& OutHigh)
	{
		OutLow = 1.0e9;
		OutHigh = -1.0e9;
		for (double Y = Min.Y; Y <= Max.Y + 1.0e-6; Y += Step)
		{
			for (double X = Min.X; X <= Max.X + 1.0e-6; X += Step)
			{
				FSimPos AxisX;
				FSimPos AxisY;
				ZoneWarpAxes(Warp, FSimPos(X, Y), bBendOnly, AxisX, AxisY);
				const double Det = FMath::Abs(AxisX.Cross(AxisY));
				const double Sum = AxisX.SizeSquared() + AxisY.SizeSquared();
				const double Root = FMath::Sqrt(FMath::Max(0.0, Sum * Sum - 4.0 * Det * Det));
				OutLow = FMath::Min(OutLow, FMath::Sqrt(FMath::Max(0.0, (Sum - Root) * 0.5)));
				OutHigh = FMath::Max(OutHigh, FMath::Sqrt((Sum + Root) * 0.5));
				if (AxisX.Cross(AxisY) <= 0.0)
				{
					OutLow = 0.0; // folded
				}
			}
		}
	}
}

FSimPos FSimZoneWarp::Bend(const FSimPos& Plan) const
{
	if (Waves.Num() == 0)
	{
		return Plan;
	}
	const double Edge = FMath::Min(FMath::Min(Plan.X, WidthMetres - Plan.X), FMath::Min(Plan.Y, HeightMetres - Plan.Y));
	const double Fade = Taper > 0.0 ? ZoneSmooth(Edge / Taper) : 1.0;
	FSimPos Push(0.0, 0.0);
	for (const FSimZoneWave& Wave : Waves)
	{
		Push += Wave.Amplitude * FMath::Sin(Wave.Direction.Dot(Plan) * Wave.Frequency + Wave.Phase);
	}
	return Plan + Push * Fade;
}

FSimPos FSimZonePiece::PlanCentre() const
{
	return FSimPos((Min.X + Size.X * 0.5) * SimGeo::TileSize, (Min.Y + Size.Y * 0.5) * SimGeo::TileSize);
}

FSimPos FSimZonePiece::ToWorld(const FSimPos& Plan) const
{
	return WorldCentre + ZoneTurn(Plan - PlanCentre(), Angle);
}

FSimPos FSimZonePiece::ToPlan(const FSimPos& World) const
{
	return PlanCentre() + ZoneTurn(World - WorldCentre, -Angle);
}

int32 FSimZoneWarp::PieceOf(const FSimPos& Plan) const
{
	if (PieceAt.Num() == 0)
	{
		return INDEX_NONE;
	}
	const int32 X = FMath::FloorToInt(Plan.X / SimGeo::TileSize);
	const int32 Y = FMath::FloorToInt(Plan.Y / SimGeo::TileSize);
	return X < 0 || Y < 0 || X >= PlanCellsX || Y >= PlanCellsY ? INDEX_NONE : PieceAt[Y * PlanCellsX + X];
}

namespace
{
	/** Marks a piece in the warp's indexes: its rectangle and the ring round it on the plan, its bounds on the ground. */
	void ZoneIndexPiece(FSimZoneWarp& Warp, int32 Index)
	{
		const FSimZonePiece& Piece = Warp.Pieces[Index];
		if (Warp.PieceAt.Num() == Warp.PlanCellsX * Warp.PlanCellsY)
		{
			for (int32 Y = FMath::Max(0, Piece.Min.Y - 1); Y <= FMath::Min(Warp.PlanCellsY - 1, Piece.Min.Y + Piece.Size.Y); ++Y)
			{
				for (int32 X = FMath::Max(0, Piece.Min.X - 1); X <= FMath::Min(Warp.PlanCellsX - 1, Piece.Min.X + Piece.Size.X); ++X)
				{
					Warp.PieceAt[Y * Warp.PlanCellsX + X] = Index;
				}
			}
		}
		if (Warp.Buckets.Num() == 0)
		{
			return;
		}
		const double Tile = SimGeo::TileSize;
		const FSimPos Low((Piece.Min.X - 1) * Tile, (Piece.Min.Y - 1) * Tile);
		const FSimPos High((Piece.Min.X + Piece.Size.X + 1) * Tile, (Piece.Min.Y + Piece.Size.Y + 1) * Tile);
		FSimPos BoxMin(1.0e30, 1.0e30);
		FSimPos BoxMax(-1.0e30, -1.0e30);
		for (const FSimPos& Corner : { Low, FSimPos(High.X, Low.Y), High, FSimPos(Low.X, High.Y) })
		{
			const FSimPos World = Piece.ToWorld(Corner);
			BoxMin = FSimPos(FMath::Min(BoxMin.X, World.X), FMath::Min(BoxMin.Y, World.Y));
			BoxMax = FSimPos(FMath::Max(BoxMax.X, World.X), FMath::Max(BoxMax.Y, World.Y));
		}
		const int32 X0 = FMath::Clamp(FMath::FloorToInt(BoxMin.X / FSimZoneWarp::BucketSize), 0, Warp.BucketsX - 1);
		const int32 Y0 = FMath::Clamp(FMath::FloorToInt(BoxMin.Y / FSimZoneWarp::BucketSize), 0, Warp.BucketsY - 1);
		const int32 X1 = FMath::Clamp(FMath::FloorToInt(BoxMax.X / FSimZoneWarp::BucketSize), 0, Warp.BucketsX - 1);
		const int32 Y1 = FMath::Clamp(FMath::FloorToInt(BoxMax.Y / FSimZoneWarp::BucketSize), 0, Warp.BucketsY - 1);
		for (int32 Y = Y0; Y <= Y1; ++Y)
		{
			for (int32 X = X0; X <= X1; ++X)
			{
				Warp.Buckets[Y * Warp.BucketsX + X].Add(Index);
			}
		}
	}
}

int32 FSimZoneWarp::AddPiece(const FSimZonePiece& Piece)
{
	const int32 Index = Pieces.Add(Piece);
	if (PieceAt.Num() == 0 || Buckets.Num() == 0)
	{
		IndexPieces(PlanCellsX, PlanCellsY);
	}
	else
	{
		ZoneIndexPiece(*this, Index);
	}
	return Index;
}

void FSimZoneWarp::IndexPieces(int32 InPlanCellsX, int32 InPlanCellsY)
{
	PlanCellsX = InPlanCellsX;
	PlanCellsY = InPlanCellsY;
	PieceAt.Reset();
	Buckets.Reset();
	BucketsX = 0;
	BucketsY = 0;
	if (Pieces.Num() == 0)
	{
		return;
	}
	PieceAt.Init(INDEX_NONE, PlanCellsX * PlanCellsY);
	BucketsX = FMath::Max(1, FMath::CeilToInt(WidthMetres / BucketSize));
	BucketsY = FMath::Max(1, FMath::CeilToInt(HeightMetres / BucketSize));
	Buckets.SetNum(BucketsX * BucketsY);
	for (int32 Index = 0; Index < Pieces.Num(); ++Index)
	{
		ZoneIndexPiece(*this, Index);
	}
}

const TArray<int32>* FSimZoneWarp::PiecesNear(const FSimPos& World) const
{
	if (Buckets.Num() == 0)
	{
		return nullptr;
	}
	const int32 X = FMath::FloorToInt(World.X / BucketSize);
	const int32 Y = FMath::FloorToInt(World.Y / BucketSize);
	return X < 0 || Y < 0 || X >= BucketsX || Y >= BucketsY ? nullptr : &Buckets[Y * BucketsX + X];
}

FSimPos FSimZoneWarp::ToWorld(const FSimPos& Plan) const
{
	// A turned building's part of the plan: laid down as one stiff piece.
	const int32 Piece = PieceOf(Plan);
	if (Piece != INDEX_NONE)
	{
		return Pieces[Piece].ToWorld(Plan);
	}
	const FSimPos Bent = Bend(Plan);
	if (FrameAt.Num() == 0)
	{
		return Bent;
	}
	const int32 X = FMath::FloorToInt(Plan.X / SimGeo::TileSize);
	const int32 Y = FMath::FloorToInt(Plan.Y / SimGeo::TileSize);
	if (X < 0 || Y < 0 || X >= CellsX || Y >= CellsY)
	{
		return Bent;
	}
	const int32 Index = FrameAt[Y * CellsX + X];
	if (!Frames.IsValidIndex(Index))
	{
		return Bent;
	}
	// Inside the lot: turned as one stiff piece. In its yard and the ground round it: easing back into the bend.
	const FSimZoneFrame& Frame = Frames[Index];
	const double Out = ZoneOutside(Plan, Frame.Min, Frame.Max);
	if (Out >= Frame.Margin)
	{
		return Bent;
	}
	const double Weight = 1.0 - ZoneSmooth(Out / Frame.Margin);
	const FSimPos Stiff = Frame.WorldCentre + ZoneTurn(Plan - Frame.PlanCentre, Frame.Angle);
	return Bent + (Stiff - Bent) * Weight;
}

FSimPos FSimZoneWarp::ToPlan(const FSimPos& World) const
{
	if (Waves.Num() == 0 && Frames.Num() == 0)
	{
		return World;
	}
	// Newton's method from the point itself (the warp moves nothing more than a few metres, and never folds).
	FSimPos Plan = World;
	for (int32 Iteration = 0; Iteration < 16; ++Iteration)
	{
		const FSimPos Miss = ToWorld(Plan) - World;
		if (Miss.SizeSquared() < 1.0e-14)
		{
			break;
		}
		FSimPos AxisX;
		FSimPos AxisY;
		ZoneWarpAxes(*this, Plan, false, AxisX, AxisY);
		const double Det = AxisX.Cross(AxisY);
		if (FMath::Abs(Det) < 1.0e-6)
		{
			Plan -= Miss;
			continue;
		}
		Plan -= FSimPos((Miss.X * AxisY.Y - Miss.Y * AxisY.X) / Det, (AxisX.X * Miss.Y - AxisX.Y * Miss.X) / Det);
	}
	return Plan;
}

double FSimZoneWarp::AngleAt(const FSimPos& Plan) const
{
	const int32 Piece = PieceOf(Plan);
	if (Piece != INDEX_NONE)
	{
		return Pieces[Piece].Angle;
	}
	if (Waves.Num() == 0 && Frames.Num() == 0)
	{
		return 0.0;
	}
	FSimPos AxisX;
	FSimPos AxisY;
	ZoneWarpAxes(*this, Plan, false, AxisX, AxisY);
	return FMath::Atan2(AxisX.Y, AxisX.X);
}

double FSimZoneWarp::StretchAt(const FSimPos& Plan) const
{
	if (PieceOf(Plan) != INDEX_NONE || (Waves.Num() == 0 && Frames.Num() == 0))
	{
		return 1.0;
	}
	FSimPos AxisX;
	FSimPos AxisY;
	ZoneWarpAxes(*this, Plan, false, AxisX, AxisY);
	return AxisX.Cross(AxisY);
}

void SimZoneLayout::Shape(FSimZoneLayout& Layout, const FSimLayoutKindDef& Kind, FSimRng& Rng)
{
	FSimZoneWarp& Warp = Layout.Warp;
	TArray<FSimZonePiece> Pieces = MoveTemp(Warp.Pieces);
	Warp = FSimZoneWarp();
	const double Tile = SimGeo::TileSize;
	const int32 GroundWidth = Layout.GroundWidth();
	Warp.WidthMetres = GroundWidth * Tile;
	Warp.HeightMetres = Layout.Height * Tile;
	Warp.CellsX = GroundWidth;
	Warp.CellsY = Layout.Height;
	Warp.Pieces = MoveTemp(Pieces);
	Warp.IndexPieces(Layout.Width, Layout.Height);
	if (Kind.bSettlement)
	{
		// The street graph gave the settlement its shape and laid its buildings down: nothing is bent.
		return;
	}
	const double Span = FMath::Min(Warp.WidthMetres, Warp.HeightMetres);
	Warp.Taper = FMath::Clamp(Span * 0.2, 6.0, 30.0);

	// The bend: three long waves, each pushing mostly across itself (so a road along it snakes), the later ones shorter
	// and weaker. Small maps bend less.
	const double Amplitude = FMath::Min(Kind.WarpAmplitude, Span * 0.06);
	const double Wavelength = FMath::Clamp(Kind.WarpWavelength, 20.0, FMath::Max(20.0, Span * 1.5));
	if (Amplitude > 0.05)
	{
		static const double WaveForms[3][2] = { { 1.0, 1.0 }, { 1.7, 0.45 }, { 2.9, 0.2 } };
		for (const auto& Form : WaveForms)
		{
			FSimZoneWave& Wave = Warp.Waves.AddDefaulted_GetRef();
			Wave.Direction = SimGeo::FromAngle(Rng.Uniform(0.0, 360.0));
			const FSimPos Across(-Wave.Direction.Y, Wave.Direction.X);
			Wave.Amplitude = (Across + Wave.Direction * Rng.Uniform(-0.3, 0.3)).Normal() * (Amplitude * Form[1]);
			Wave.Frequency = 2.0 * UE_DOUBLE_PI / Wavelength * Form[0];
			Wave.Phase = Rng.Uniform(0.0, 2.0 * UE_DOUBLE_PI);
		}
		// Never folded or badly squashed: ease the waves off until every patch keeps a fair shape.
		for (int32 Try = 0; Try < 8; ++Try)
		{
			double Low = 1.0;
			double High = 1.0;
			ZoneWarpRange(Warp, FSimPos(0.0, 0.0), FSimPos(Warp.WidthMetres, Warp.HeightMetres), FMath::Max(1.5, Span / 160.0), true, Low, High);
			if (Low >= 0.75 && High <= 1.33)
			{
				break;
			}
			for (FSimZoneWave& Wave : Warp.Waves)
			{
				Wave.Amplitude = Wave.Amplitude * 0.7;
			}
		}
	}

	// Frames: each lot with room round it is laid down stiff (walls straight, rooms square), turned with the bend at its
	// middle plus up to LotTurn of its own; packed lots (row houses) just follow the bend.
	const int32 LotCount = Layout.Lots.Num();
	TArray<FSimPos> Mins;
	TArray<FSimPos> Maxs;
	for (const FSimZoneLot& Lot : Layout.Lots)
	{
		Mins.Add(FSimPos(Lot.Min.X * Tile, Lot.Min.Y * Tile));
		Maxs.Add(FSimPos((Lot.Min.X + Lot.Size.X) * Tile, (Lot.Min.Y + Lot.Size.Y) * Tile));
	}
	Warp.FrameAt.Init(INDEX_NONE, GroundWidth * Layout.Height);
	const double MaxTurn = Kind.LotTurn * UE_DOUBLE_PI / 180.0;
	for (int32 LotIndex = 0; LotIndex < LotCount; ++LotIndex)
	{
		const FSimZoneLot& Lot = Layout.Lots[LotIndex];
		if (Lot.Size.X <= 0 || Lot.Size.Y <= 0 || (Warp.Waves.Num() == 0 && MaxTurn <= 0.0))
		{
			continue;
		}
		const FSimPos& Min = Mins[LotIndex];
		const FSimPos& Max = Maxs[LotIndex];
		double Room = FMath::Min(FMath::Min(Min.X, Min.Y), FMath::Min(Warp.WidthMetres - Max.X, Warp.HeightMetres - Max.Y)) - Tile;
		for (int32 Other = 0; Other < LotCount && Room > 0.0; ++Other)
		{
			if (Other != LotIndex)
			{
				Room = FMath::Min(Room, ZoneBoxGap(Min, Max, Mins[Other], Maxs[Other]) * 0.5 - Tile);
			}
		}
		// The blend must be gentle: a cell's straight step through it may not bow more than a few centimetres off the bent
		// plan, so the margin is wide (three cells or more) and the lot's stiff pose stays near the bend round it.
		const double Margin = FMath::Min(9.0, Room);
		if (Margin < 4.5)
		{
			continue;
		}
		FSimZoneFrame Frame;
		Frame.Lot = LotIndex;
		Frame.Min = Min;
		Frame.Max = Max;
		Frame.PlanCentre = (Min + Max) * 0.5;
		Frame.Margin = Margin;
		Frame.WorldCentre = Warp.Bend(Frame.PlanCentre);
		FSimPos AxisX;
		FSimPos AxisY;
		ZoneWarpAxes(Warp, Frame.PlanCentre, true, AxisX, AxisY);
		const double BendAngle = FMath::Atan2(AxisX.Y, AxisX.X);
		// How far the stiff pose (turned by Extra) strays from the bend round the footprint's edge.
		auto Stray = [&Warp, &Frame, BendAngle](double Extra)
		{
			double Worst = 0.0;
			for (int32 Step = 0; Step <= 8; ++Step)
			{
				const double T = Step / 8.0;
				const FSimPos Edges[4] = { FSimPos(FMath::Lerp(Frame.Min.X, Frame.Max.X, T), Frame.Min.Y), FSimPos(FMath::Lerp(Frame.Min.X, Frame.Max.X, T), Frame.Max.Y),
					FSimPos(Frame.Min.X, FMath::Lerp(Frame.Min.Y, Frame.Max.Y, T)), FSimPos(Frame.Max.X, FMath::Lerp(Frame.Min.Y, Frame.Max.Y, T)) };
				for (const FSimPos& Edge : Edges)
				{
					const FSimPos Stiff = Frame.WorldCentre + ZoneTurn(Edge - Frame.PlanCentre, BendAngle + Extra);
					Worst = FMath::Max(Worst, SimGeo::Distance(Stiff, Warp.Bend(Edge)));
				}
			}
			return Worst;
		};
		const double Allowed = 0.04 * Margin * Margin;
		const double Unturned = Stray(0.0);
		if (Unturned > Allowed)
		{
			continue;
		}
		const double Reach = FMath::Max(1.0, (Max - Min).Size() * 0.5);
		const double Turn = FMath::Min(MaxTurn, (Allowed - Unturned) / Reach);
		Frame.Extra = Turn > 0.0 ? Rng.Uniform(-Turn, Turn) : 0.0;
		for (int32 Try = 0; Try < 4 && Stray(Frame.Extra) > Allowed; ++Try)
		{
			Frame.Extra *= 0.5;
		}
		if (Stray(Frame.Extra) > Allowed)
		{
			Frame.Extra = 0.0;
		}
		Frame.Angle = BendAngle + Frame.Extra;
		// The blend reaches into these cells; a cell another frame already reaches stays with it (and this lot just bends).
		const int32 X0 = FMath::Max(0, FMath::FloorToInt((Min.X - Margin) / Tile));
		const int32 Y0 = FMath::Max(0, FMath::FloorToInt((Min.Y - Margin) / Tile));
		const int32 X1 = FMath::Min(GroundWidth - 1, FMath::FloorToInt((Max.X + Margin) / Tile));
		const int32 Y1 = FMath::Min(Layout.Height - 1, FMath::FloorToInt((Max.Y + Margin) / Tile));
		bool bFree = true;
		for (int32 Y = Y0; Y <= Y1 && bFree; ++Y)
		{
			for (int32 X = X0; X <= X1 && bFree; ++X)
			{
				bFree = Warp.FrameAt[Y * GroundWidth + X] == INDEX_NONE;
			}
		}
		if (!bFree)
		{
			continue;
		}
		const int32 FrameIndex = Warp.Frames.Num();
		for (int32 Y = Y0; Y <= Y1; ++Y)
		{
			for (int32 X = X0; X <= X1; ++X)
			{
				Warp.FrameAt[Y * GroundWidth + X] = FrameIndex;
			}
		}
		Warp.Frames.Add(Frame);
	}
	if (Warp.Frames.Num() == 0)
	{
		Warp.FrameAt.Reset();
	}
}

void SimZoneLayout::BuildGround(const FSimZoneLayout& Layout, int32 Level, FSimGrid& OutGrid)
{
	OutGrid = FSimGrid();
	OutGrid.Init(Layout.GroundWidth() * SimGeo::TileSize, Layout.Height * SimGeo::TileSize);
	if (!Layout.HasLevel(Level))
	{
		return;
	}
	// What shuts a cell off from open ground beside it: water (low), and solid earth or open air (void). Not the atlas's
	// void round a turned building on the ground floor (that is the street), nor the ground's own void under a turned
	// building on other levels (its cellar or upper floor stands there, walled by itself), nor either side of a threshold.
	auto IsShut = [&Layout, Level](ESimZoneCell Cell, int32 X, int32 Y)
	{
		if (Cell == ESimZoneCell::Water)
		{
			return true;
		}
		if (Cell != ESimZoneCell::Void)
		{
			return false;
		}
		if (Layout.IsAtlas(FIntVector(X, Y, Level)))
		{
			return Level != 0;
		}
		return Level == 0 || Layout.At(FIntVector(X, Y, 0)) != ESimZoneCell::Covered
			|| !Layout.IsAtlas(Layout.CellOf(Layout.PointOf(FIntVector(X, Y, Level)), Level));
	};
	auto IsThreshold = [&Layout](const FIntVector& P)
	{
		const int32 Link = Layout.LinkAtCell(P);
		return Link != INDEX_NONE && Layout.Links[Link].Kind == ESimZoneLinkKind::Threshold;
	};
	// Drawn on the plan, laid on the ground through the warp: every point goes through Warp.ToWorld.
	const FSimZoneWarp& Warp = Layout.Warp;
	const double Tile = SimGeo::TileSize;
	const double Half = 0.5 * Tile;
	auto AddWall = [&OutGrid, &Warp](const FSimPos& PlanA, const FSimPos& PlanB, bool bLow, double Thickness)
	{
		FSimWall& Wall = OutGrid.Walls.AddDefaulted_GetRef();
		Wall.A = Warp.ToWorld(PlanA);
		Wall.B = Warp.ToWorld(PlanB);
		Wall.Thickness = Thickness;
		Wall.bLow = bLow;
	};
	auto Kind = [&Layout, Level](int32 X, int32 Y)
	{
		const FIntVector P(X, Y, Level);
		return Layout.InBounds(P) ? Layout.At(P) : ESimZoneCell::Void;
	};
	for (int32 Y = 0; Y < Layout.Height; ++Y)
	{
		for (int32 X = 0; X < Layout.Width; ++X)
		{
			const FIntVector P(X, Y, Level);
			const int32 Index = Layout.ToIndex(P);
			const FSimPos Plan = PlanCentre(P);
			const ESimZoneCell Here = Layout.Cells[Index];
			switch (Here)
			{
			case ESimZoneCell::Rubble:
			{
				// Hard going over the whole cell, laid on the ground through the warp like everything else.
				FSimPatch& Patch = OutGrid.Patches.AddDefaulted_GetRef();
				Patch.Points = { Warp.ToWorld(Plan + FSimPos(-Half, -Half)), Warp.ToWorld(Plan + FSimPos(Half, -Half)),
					Warp.ToWorld(Plan + FSimPos(Half, Half)), Warp.ToWorld(Plan + FSimPos(-Half, Half)) };
				break;
			}
			case ESimZoneCell::Tree:
			{
				// Off the middle and of any size, so a wood isn't an orchard: always clear of the neighbours' middles.
				const double Radius = 0.3 + 0.2 * ZoneCellNoise(Layout, P, 1);
				const double Slack = 0.7 - Radius;
				const FSimPos Shift((ZoneCellNoise(Layout, P, 2) - 0.5) * Slack, (ZoneCellNoise(Layout, P, 3) - 0.5) * Slack);
				OutGrid.Solids.Add(ZoneRoundSolid(Warp.ToWorld(Plan + Shift), Radius, 8, false, TEXT("tree")));
				break;
			}
			case ESimZoneCell::Rock:
			{
				const double Radius = 0.5 + 0.15 * ZoneCellNoise(Layout, P, 4);
				const double Slack = 0.75 - Radius;
				const FSimPos Shift((ZoneCellNoise(Layout, P, 5) - 0.5) * Slack, (ZoneCellNoise(Layout, P, 6) - 0.5) * Slack);
				OutGrid.Solids.Add(ZoneRoundSolid(Warp.ToWorld(Plan + Shift), Radius, 7, false, TEXT("rock")));
				break;
			}
			default:
				break;
			}
			const int32 Prop = Layout.PropAt[Index];
			if (Prop != INDEX_NONE && Layout.Props[Prop].bBlocks)
			{
				// A blocking prop fills most of its cell (a bar counter, a bed), turned with the ground; one that gives cover is low.
				FSimSolid Solid;
				Solid.bLow = Layout.Props[Prop].bCover;
				Solid.Kind = Layout.Props[Prop].Id;
				const double R = 0.55;
				for (const FSimPos& Corner : { FSimPos(-R, -R), FSimPos(R, -R), FSimPos(R, R), FSimPos(-R, R) })
				{
					Solid.Points.Add(Warp.ToWorld(Plan + Corner));
				}
				OutGrid.Solids.Add(Solid);
			}

			// Water's and solid earth's (or open air's) edges against open ground: a thin edge (water's low), each edge once.
			static const FIntPoint EdgeSides[2] = { FIntPoint(1, 0), FIntPoint(0, 1) };
			for (const FIntPoint& D : EdgeSides)
			{
				const ESimZoneCell There = Kind(X + D.X, Y + D.Y);
				if (!Layout.InBounds(FIntVector(X + D.X, Y + D.Y, Level)))
				{
					continue;
				}
				const bool bHereShut = IsShut(Here, X, Y);
				const bool bThereShut = IsShut(There, X + D.X, Y + D.Y);
				const bool bEdge = (bHereShut && ZoneIsOpen(There)) || (bThereShut && ZoneIsOpen(Here));
				if (!bEdge || IsThreshold(P) || IsThreshold(FIntVector(X + D.X, Y + D.Y, Level)))
				{
					continue;
				}
				const bool bWater = Here == ESimZoneCell::Water || There == ESimZoneCell::Water;
				const FSimPos EdgeA = D.X ? FSimPos((X + 1) * Tile, Y * Tile) : FSimPos(X * Tile, (Y + 1) * Tile);
				const FSimPos EdgeB = D.X ? FSimPos((X + 1) * Tile, (Y + 1) * Tile) : FSimPos((X + 1) * Tile, (Y + 1) * Tile);
				AddWall(EdgeA, EdgeB, bWater, EdgeThickness);
			}

			// Walls: from this wall cell's middle to each wall neighbour's (right and down, so each joint once), or to the
			// edge it shares with a door; diagonally where two wall cells touch only at a corner.
			const int32 WallKind = ZoneWallKind(Layout, X, Y, Level);
			if (WallKind != 1 && WallKind != 2)
			{
				continue;
			}
			bool bJoined = false;
			static const FIntPoint Sides[4] = { FIntPoint(1, 0), FIntPoint(0, 1), FIntPoint(-1, 0), FIntPoint(0, -1) };
			for (int32 Side = 0; Side < 4; ++Side)
			{
				const FIntPoint D = Sides[Side];
				const int32 Other = ZoneWallKind(Layout, X + D.X, Y + D.Y, Level);
				if (Other == 1 || Other == 2)
				{
					bJoined = true;
					if (Side < 2)
					{
						AddWall(Plan, PlanCentre(FIntVector(X + D.X, Y + D.Y, Level)), WallKind == 2 || Other == 2, WallThickness);
					}
				}
				else if (Other == 3)
				{
					bJoined = true;
					AddWall(Plan, Plan + FSimPos(D.X * Half, D.Y * Half), WallKind == 2, WallThickness);
				}
			}
			static const FIntPoint Corners[2] = { FIntPoint(1, 1), FIntPoint(-1, 1) };
			for (const FIntPoint& D : Corners)
			{
				const int32 Other = ZoneWallKind(Layout, X + D.X, Y + D.Y, Level);
				const bool bAround = (ZoneWallKind(Layout, X + D.X, Y, Level) % 3 != 0) || (ZoneWallKind(Layout, X, Y + D.Y, Level) % 3 != 0);
				if ((Other == 1 || Other == 2) && !bAround)
				{
					bJoined = true;
					AddWall(Plan, PlanCentre(FIntVector(X + D.X, Y + D.Y, Level)), WallKind == 2 || Other == 2, WallThickness);
				}
			}
			// (Diagonals from the other side are made by the cell above.)
			if (!bJoined)
			{
				const bool bUpDiagonal = (ZoneWallKind(Layout, X + 1, Y - 1, Level) % 3 != 0) || (ZoneWallKind(Layout, X - 1, Y - 1, Level) % 3 != 0);
				if (!bUpDiagonal)
				{
					// A lone post.
					OutGrid.Solids.Add(ZoneRoundSolid(Warp.ToWorld(Plan), 0.25, 6, WallKind == 2, TEXT("post")));
				}
			}
		}
	}
	OutGrid.MarkGeometryChanged();
}

void SimZoneLayout::BuildGrounds(FSimZoneLayout& Layout)
{
	Layout.Grounds.Reset();
	for (const int32 Level : Layout.Levels)
	{
		BuildGround(Layout, Level, Layout.Grounds.FindOrAdd(Level));
	}
}

bool SimZoneLayout::CanStand(const FSimZoneLayout& Layout, int32 Level, const FSimPos& Point, double Radius)
{
	const FSimGrid* Ground = Layout.GroundOf(Level);
	return Ground && Ground->IsCircleClear(Point, Radius);
}

FSimPos SimZoneLayout::NearestStand(const FSimZoneLayout& Layout, int32 Level, const FSimPos& Point, double Reach)
{
	if (CanStand(Layout, Level, Point))
	{
		return Point;
	}
	// Rings outward a tenth of a metre apart, each tried all the way round (more tries the wider the ring).
	for (double Ring = 0.1; Ring <= Reach + 1.0e-6; Ring += 0.1)
	{
		const int32 Tries = FMath::Max(8, FMath::CeilToInt(2.0 * UE_DOUBLE_PI * Ring / 0.1));
		for (int32 Try = 0; Try < Tries; ++Try)
		{
			const double Angle = 2.0 * UE_DOUBLE_PI * Try / Tries;
			const FSimPos There = Point + FSimPos(FMath::Cos(Angle), FMath::Sin(Angle)) * Ring;
			if (CanStand(Layout, Level, There))
			{
				return There;
			}
		}
	}
	return FSimPos::Unset();
}

bool SimZoneLayout::CanWalk(const FSimZoneLayout& Layout, int32 Level, const FSimPos& A, const FSimPos& B, double Radius)
{
	const FSimGrid* Ground = Layout.GroundOf(Level);
	if (!Ground)
	{
		return false;
	}
	const double Length = SimGeo::Distance(A, B);
	const int32 Samples = FMath::Max(1, FMath::CeilToInt(Length / 0.2));
	for (int32 Index = 0; Index <= Samples; ++Index)
	{
		if (!Ground->IsCircleClear(A + (B - A) * (static_cast<double>(Index) / Samples), Radius))
		{
			return false;
		}
	}
	return true;
}

namespace
{
	/**
	 * Would a straight walk from A to B on a level step onto a sinkhole the walker knows of (one not in Allowed, the cells
	 * the plan meant to cross)? Sampled as FSimWorldCampaign::WalkTo walks it, a quarter metre at a time.
	 */
	bool ZoneLegDrops(const FSimZoneLayout& Layout, int32 Level, const FSimPos& A, const FSimPos& B, const TArray<FIntVector>& Allowed)
	{
		const int32 Stretches = FMath::Max(1, FMath::CeilToInt(SimGeo::Distance(A, B) / 0.25));
		for (int32 Index = 1; Index <= Stretches; ++Index)
		{
			const FIntVector Cell = Layout.CellOf(A + (B - A) * (static_cast<double>(Index) / Stretches), Level);
			const int32 Link = Layout.InBounds(Cell) ? Layout.LinkAtCell(Cell) : INDEX_NONE;
			if (Link != INDEX_NONE && Layout.Links[Link].Kind == ESimZoneLinkKind::Sinkhole && Layout.Links[Link].A == Cell
				&& Layout.Links[Link].bFound && !Allowed.Contains(Cell))
			{
				return true;
			}
		}
		return false;
	}
}

bool SimZoneLayout::FindWalk(const FSimZoneLayout& Layout, const FSimPos& From, int32 FromLevel, const FSimPos& To, int32 ToLevel,
	TArray<FSimZoneWaypoint>& OutWalk)
{
	OutWalk.Reset();
	const FIntVector Start = Layout.CellOf(From, FromLevel);
	const FIntVector Goal = Layout.CellOf(To, ToLevel);
	if (!Layout.InBounds(Start) || !Layout.InBounds(Goal) || !CanStand(Layout, ToLevel, To))
	{
		return false;
	}
	// (Never across a sinkhole it knows of, unless the walk is to it: walking round it is the plan's business.)
	const TArray<FIntVector> GoalOnly = { Goal };
	if (FromLevel == ToLevel && CanWalk(Layout, FromLevel, From, To) && !ZoneLegDrops(Layout, FromLevel, From, To, GoalOnly))
	{
		OutWalk.Add({ To, ToLevel, INDEX_NONE });
		return true;
	}
	TArray<FIntVector> Cells;
	if (!FindPath(Layout, Start, Goal, Cells))
	{
		return false;
	}
	// Corner points: each cell's middle, the link ends where the level changes, the exact start and goal.
	struct FCorner
	{
		FSimPos Point;
		int32 Level = 0;
		int32 Link = INDEX_NONE;
	};
	TArray<FCorner> Corners;
	Corners.Add({ From, FromLevel, INDEX_NONE });
	for (int32 Index = 1; Index < Cells.Num(); ++Index)
	{
		const FIntVector& Cell = Cells[Index];
		const bool bClimb = Cell.Z != Cells[Index - 1].Z;
		const int32 Link = bClimb ? Layout.LinkAtCell(Cells[Index - 1]) : INDEX_NONE;
		if (bClimb && Corners.Last().Level == Cells[Index - 1].Z && SimGeo::Distance(Corners.Last().Point, Layout.PointOf(Cells[Index - 1])) > 1.0e-3)
		{
			Corners.Add({ Layout.PointOf(Cells[Index - 1]), Cells[Index - 1].Z, INDEX_NONE });
		}
		Corners.Add({ Index == Cells.Num() - 1 ? To : Layout.PointOf(Cell), Cell.Z, Link });
	}
	// Pulled straight: from each corner, on to the furthest one on the same level it can walk to directly.
	int32 Anchor = 0;
	while (Anchor < Corners.Num() - 1)
	{
		int32 Next = Anchor + 1;
		if (Corners[Next].Level == Corners[Anchor].Level && Corners[Next].Link == INDEX_NONE)
		{
			for (int32 Try = FMath::Min(Corners.Num() - 1, Anchor + 48); Try > Anchor + 1; --Try)
			{
				bool bSameLevel = true;
				for (int32 Between = Anchor + 1; Between <= Try; ++Between)
				{
					bSameLevel &= Corners[Between].Level == Corners[Anchor].Level && Corners[Between].Link == INDEX_NONE;
				}
				if (bSameLevel && CanWalk(Layout, Corners[Anchor].Level, Corners[Anchor].Point, Corners[Try].Point)
					&& !ZoneLegDrops(Layout, Corners[Anchor].Level, Corners[Anchor].Point, Corners[Try].Point, Cells))
				{
					Next = Try;
					break;
				}
			}
		}
		OutWalk.Add({ Corners[Next].Point, Corners[Next].Level, Corners[Next].Link });
		Anchor = Next;
	}
	return OutWalk.Num() > 0;
}
