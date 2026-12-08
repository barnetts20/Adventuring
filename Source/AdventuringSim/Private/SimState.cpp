// Adventuring - headless rules core.

#include "SimState.h"

#include "SimContent.h"

int32 FSimState::AddUnit(const FSimUnit& Unit, FString& OutError)
{
	if (!Grid.IsInBounds(Unit.Position))
	{
		OutError = FString::Printf(TEXT("'%s' placed out of bounds at %s"), *Unit.Name, *Unit.Position.ToString());
		return INDEX_NONE;
	}
	if (!Grid.IsCircleClear(Unit.Position, Unit.Radius))
	{
		OutError = FString::Printf(TEXT("'%s' placed on blocked terrain at %s"), *Unit.Name, *Unit.Position.ToString());
		return INDEX_NONE;
	}
	for (const FSimUnit& Existing : Units)
	{
		if (Existing.IsAlive() && SimGeo::Overlaps(Unit.Position, Unit.Radius, Existing.Position, Existing.Radius))
		{
			OutError = FString::Printf(TEXT("'%s' placed at %s, overlapping '%s'"), *Unit.Name, *Unit.Position.ToString(), *Existing.Name);
			return INDEX_NONE;
		}
	}

	FSimUnit& Added = Units.Add_GetRef(Unit);
	Added.Id = NextUnitId++;
	return Added.Id;
}

FSimUnit* FSimState::FindUnit(int32 UnitId)
{
	return Units.FindByPredicate([UnitId](const FSimUnit& Unit) { return Unit.Id == UnitId; });
}

const FSimUnit* FSimState::FindUnit(int32 UnitId) const
{
	return Units.FindByPredicate([UnitId](const FSimUnit& Unit) { return Unit.Id == UnitId; });
}

const FSimUnit* FSimState::FindUnitAt(const FSimPos& Point) const
{
	return Units.FindByPredicate([&Point](const FSimUnit& Unit)
	{
		return Unit.IsAlive() && SimGeo::Distance(Unit.Position, Point) < Unit.Radius - SimGeo::Epsilon;
	});
}

FSimIntent* FSimState::FindIntent(int32 UnitId)
{
	return Intents.FindByPredicate([UnitId](const FSimIntent& Intent) { return Intent.UnitId == UnitId; });
}

const FSimIntent* FSimState::FindIntent(int32 UnitId) const
{
	return Intents.FindByPredicate([UnitId](const FSimIntent& Intent) { return Intent.UnitId == UnitId; });
}

int32 FSimState::CountLiving(ESimTeam Team) const
{
	int32 Count = 0;
	for (const FSimUnit& Unit : Units)
	{
		if (Unit.Team == Team && Unit.IsAlive() && !Unit.bIllusion) // an illusion doesn't hold the field
		{
			++Count;
		}
	}
	return Count;
}

void FSimState::SeedRng(uint64 InSeed)
{
	Seed = InSeed;
	CombatRng.Seed(InSeed, CombatStream);
	CardRng.Seed(InSeed, CardStream);
}

bool FSimScenarioBuilder::Build(const FSimContent& Content, FName ScenarioId, uint64 Seed, FSimState& OutState, TArray<FString>& OutErrors)
{
	return Build(Content, ScenarioId, Seed, TArray<FName>(), OutState, OutErrors);
}

bool FSimScenarioBuilder::AddPartySpots(const FSimGrid& Grid, int32 WantedSpots, double Radius, TArray<FSimPlacementDef>& InOutPlacements)
{
	// Spots a body's width plus a pace apart: 1.5 m for a medium hero, as wide again for a large one.
	const double Spacing = 2.0 * Radius + 0.7;
	int32 LastParty = INDEX_NONE;
	int32 PartySpots = 0;
	for (int32 Index = 0; Index < InOutPlacements.Num(); ++Index)
	{
		if (InOutPlacements[Index].Team == ESimTeam::Party)
		{
			LastParty = Index;
			++PartySpots;
		}
	}
	if (LastParty == INDEX_NONE)
	{
		return WantedSpots <= 0;
	}
	auto IsFree = [&Grid, &InOutPlacements, Radius, Spacing](const FSimPos& Spot)
	{
		return Grid.IsCircleClear(Spot, Radius) && !InOutPlacements.ContainsByPredicate([&Spot, Spacing](const FSimPlacementDef& Other)
		{
			return SimGeo::Distance(Other.Position, Spot) < Spacing - SimGeo::Epsilon;
		});
	};

	// Behind the line first (heroes start at the bottom of the map), then beside, then the diagonals behind, then in front.
	const double Slant = UE_DOUBLE_PI / 4.0;
	const FSimPos Directions[] = { FSimPos(0.0, 1.0), FSimPos(-1.0, 0.0), FSimPos(1.0, 0.0), FSimPos(-FMath::Sin(Slant), FMath::Cos(Slant)),
		FSimPos(FMath::Sin(Slant), FMath::Cos(Slant)), FSimPos(0.0, -1.0), FSimPos(-FMath::Sin(Slant), -FMath::Cos(Slant)),
		FSimPos(FMath::Sin(Slant), -FMath::Cos(Slant)) };
	// Sources are the scenario's own party spots, in order, then the spots added from them, so the line grows outward.
	TArray<int32> Sources;
	for (int32 Index = 0; Index <= LastParty; ++Index)
	{
		if (InOutPlacements[Index].Team == ESimTeam::Party)
		{
			Sources.Add(Index);
		}
	}
	int32 InsertAt = LastParty + 1;
	for (int32 Cursor = 0; Cursor < Sources.Num() && PartySpots < WantedSpots; ++Cursor)
	{
		const FSimPlacementDef Source = InOutPlacements[Sources[Cursor]];
		for (const FSimPos& Direction : Directions)
		{
			const FSimPos Spot = Source.Position + Direction * Spacing;
			if (!IsFree(Spot))
			{
				continue;
			}
			FSimPlacementDef Added = Source;
			Added.Position = Spot;
			InOutPlacements.Insert(Added, InsertAt);
			Sources.Add(InsertAt);
			++InsertAt;
			++PartySpots;
			break; // one spot per source per pass keeps the added heroes spread along the line
		}
	}
	return PartySpots >= WantedSpots;
}

bool FSimScenarioBuilder::Build(const FSimContent& Content, FName ScenarioId, uint64 Seed, const TArray<FName>& PartyOverride,
	FSimState& OutState, TArray<FString>& OutErrors)
{
	const FSimScenarioDef* Scenario = Content.FindScenario(ScenarioId);
	if (!Scenario)
	{
		OutErrors.Add(FString::Printf(TEXT("unknown scenario '%s'"), *ScenarioId.ToString()));
		return false;
	}

	FSimState State;
	FString GridError;
	if (!FSimGrid::FromAscii(Scenario->MapRows, State.Grid, GridError))
	{
		OutErrors.Add(FString::Printf(TEXT("scenario '%s': %s"), *ScenarioId.ToString(), *GridError));
		return false;
	}

	State.SeedRng(Seed);
	State.DrawInterval = Scenario->DrawInterval;

	const int32 StartErrors = OutErrors.Num();
	TArray<FSimPlacementDef> Placements = Scenario->Placements;
	if (PartyOverride.Num() > 0)
	{
		const int32 PartySlots = Placements.FilterByPredicate([](const FSimPlacementDef& Placement) { return Placement.Team == ESimTeam::Party; }).Num();
		double Widest = SimGeo::RadiusForSize(ESimSize::Medium);
		for (const FName& Hero : PartyOverride)
		{
			if (const FSimUnitTemplate* HeroTemplate = Content.FindUnit(Hero))
			{
				Widest = FMath::Max(Widest, SimGeo::RadiusForSize(HeroTemplate->Size));
			}
		}
		if (PartyOverride.Num() > PartySlots
			&& !FSimScenarioBuilder::AddPartySpots(State.Grid, PartyOverride.Num(), Widest, Placements))
		{
			OutErrors.Add(FString::Printf(TEXT("scenario '%s': %d heroes in the party override, but only %d party placements and no free ground next to them"),
				*ScenarioId.ToString(), PartyOverride.Num(), PartySlots));
			return false;
		}
	}
	// Who stands where: the party override takes the party's spots in order (a smaller party leaves the rest empty).
	int32 PartyIndex = 0;
	TArray<FSimUnit> Lineup;
	for (const FSimPlacementDef& ScenarioPlacement : Placements)
	{
		FSimPlacementDef Placement = ScenarioPlacement;
		if (Placement.Team == ESimTeam::Party && PartyOverride.Num() > 0)
		{
			if (!PartyOverride.IsValidIndex(PartyIndex))
			{
				continue;
			}
			Placement.Template = PartyOverride[PartyIndex++];
		}
		const FSimUnitTemplate* Template = Content.FindUnit(Placement.Template);
		if (!Template)
		{
			OutErrors.Add(FString::Printf(TEXT("scenario '%s': unknown unit '%s'"), *ScenarioId.ToString(), *Placement.Template.ToString()));
			continue;
		}
		FSimUnit Unit;
		if (!FSimUnitFactory::Build(Content, *Template, Placement.Level.Get(0), Unit, OutErrors))
		{
			continue;
		}
		Unit.Team = Placement.Team;
		Unit.Position = Placement.Position;
		Lineup.Add(MoveTemp(Unit));
	}

	// The lineup is loosened a little: everyone starts up to LineupJitter off their written spot, the same way for the
	// same seed, unless that could bring them into something or someone (then they stand where they were written).
	FSimRng Loosen(Seed, LineupStream);
	for (int32 Index = 0; Index < Lineup.Num(); ++Index)
	{
		FSimUnit Unit = Lineup[Index];
		const double Angle = Loosen.Uniform(0.0, 2.0 * UE_DOUBLE_PI);
		const double Reach = LineupJitter * FMath::Sqrt(Loosen.Uniform(0.0, 1.0));
		const FSimPos Loosened = Unit.Position + FSimPos(FMath::Cos(Angle), FMath::Sin(Angle)) * Reach;
		bool bRoom = State.Grid.IsCircleClear(Loosened, Unit.Radius);
		for (int32 Other = 0; Other < Lineup.Num() && bRoom; ++Other)
		{
			// Everyone else may move too, so keep a jitter's width more than the gap from where they were written.
			bRoom = Other == Index || SimGeo::Distance(Lineup[Other].Position, Loosened)
				>= Unit.Radius + Lineup[Other].Radius + LineupGap + LineupJitter;
		}
		if (bRoom)
		{
			Unit.Position = Loosened;
		}

		FString PlaceError;
		if (State.AddUnit(Unit, PlaceError) == INDEX_NONE)
		{
			OutErrors.Add(FString::Printf(TEXT("scenario '%s': %s"), *ScenarioId.ToString(), *PlaceError));
		}
	}

	if (OutErrors.Num() > StartErrors)
	{
		return false;
	}

	OutState = MoveTemp(State);
	return true;
}
