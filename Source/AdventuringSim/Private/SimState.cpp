// Adventuring - headless rules core.

#include "SimState.h"

#include "SimContent.h"

int32 FSimState::AddUnit(const FSimUnit& Unit, FString& OutError)
{
	if (!Grid.IsInBounds(Unit.Position))
	{
		OutError = FString::Printf(TEXT("'%s' placed out of bounds at (%d, %d)"), *Unit.Name, Unit.Position.X, Unit.Position.Y);
		return INDEX_NONE;
	}
	if (!Grid.IsPassable(Unit.Position))
	{
		OutError = FString::Printf(TEXT("'%s' placed on blocked terrain at (%d, %d)"), *Unit.Name, Unit.Position.X, Unit.Position.Y);
		return INDEX_NONE;
	}
	if (const FSimUnit* Existing = FindUnitAt(Unit.Position))
	{
		OutError = FString::Printf(TEXT("'%s' placed on (%d, %d), already taken by '%s'"),
			*Unit.Name, Unit.Position.X, Unit.Position.Y, *Existing->Name);
		return INDEX_NONE;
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

const FSimUnit* FSimState::FindUnitAt(const FIntPoint& Point) const
{
	return Units.FindByPredicate([&Point](const FSimUnit& Unit) { return Unit.IsAlive() && Unit.Position == Point; });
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
		if (Unit.Team == Team && Unit.IsAlive())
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
	for (const FSimPlacementDef& Placement : Scenario->Placements)
	{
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
