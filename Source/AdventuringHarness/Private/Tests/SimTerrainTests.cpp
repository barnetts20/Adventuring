// Adventuring - headless sim tests: gridless geometry and the organic generators (phase 4, Sam 2026-12-01).

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimController.h"
#include "SimFightRunner.h"
#include "SimGeo.h"
#include "SimGrid.h"
#include "SimPathfinding.h"
#include "SimState.h"
#include "SimTerrainGen.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool TerrainTestLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	/** A bare walker of the given radius at a point. */
	int32 TerrainTestWalker(FSimState& State, const FSimPos& At, double Radius = 0.4)
	{
		FSimUnit Unit;
		Unit.Name = TEXT("Walker");
		Unit.Team = ESimTeam::Party;
		Unit.Position = At;
		Unit.Radius = Radius;
		Unit.HP = 10;
		Unit.Stats.MaxHP = 10;
		FString Error;
		return State.AddUnit(Unit, Error);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimTerrainGeometryTest, "Adventuring.Sim.Terrain.Geometry", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimTerrainGeometryTest::RunTest(const FString& Parameters)
{
	// A thin wall down x = 6 m, a low wall across the top, a boulder in the bottom right.
	FSimGrid Grid;
	Grid.Init(SimGeo::Tiles(10), SimGeo::Tiles(6)); // 15 x 9 m
	FSimWall& Wall = Grid.Walls.AddDefaulted_GetRef();
	Wall.A = FSimPos(6.0, 3.0);
	Wall.B = FSimPos(6.0, 9.0);
	Wall.Thickness = 0.25;
	FSimWall& Low = Grid.Walls.AddDefaulted_GetRef();
	Low.A = FSimPos(9.0, 0.0);
	Low.B = FSimPos(9.0, 2.5);
	Low.Thickness = 0.4;
	Low.bLow = true;
	FSimSolid& Boulder = Grid.Solids.AddDefaulted_GetRef();
	Boulder.Points = { FSimPos(11.0, 5.0), FSimPos(13.0, 5.0), FSimPos(13.0, 7.0), FSimPos(11.0, 7.0) };
	Boulder.Kind = TEXT("rock");
	Grid.MarkGeometryChanged();

	TestFalse(TEXT("A circle can't overlap a wall's thickness"), Grid.IsCircleClear(FSimPos(5.6, 5.0), 0.4));
	TestTrue(TEXT("Clear once its edge is past the wall's face"), Grid.IsCircleClear(FSimPos(5.4, 5.0), 0.4));
	TestFalse(TEXT("Nobody stands inside a boulder"), Grid.IsCircleClear(FSimPos(12.0, 6.0), 0.1));
	TestFalse(TEXT("Or with an edge in it"), Grid.IsCircleClear(FSimPos(10.7, 6.0), 0.4));
	TestTrue(TEXT("Beside it is fine"), Grid.IsCircleClear(FSimPos(10.5, 6.0), 0.4));
	TestFalse(TEXT("Low walls block movement too"), Grid.IsCircleClear(FSimPos(9.1, 1.0), 0.4));

	TestFalse(TEXT("A wall blocks sight"), Grid.HasSightLine(FSimPos(3.0, 6.0), FSimPos(8.0, 6.0)));
	TestTrue(TEXT("Over the wall's end there's a line"), Grid.HasSightLine(FSimPos(3.0, 1.5), FSimPos(8.0, 1.5)));
	TestTrue(TEXT("A low wall doesn't block sight"), Grid.HasSightLine(FSimPos(7.0, 1.0), FSimPos(10.0, 1.0)));
	TestTrue(TEXT("It gives cover to someone just behind it"), Grid.HasCoverAlong(FSimPos(7.0, 1.0), FSimPos(10.0, 1.0)));
	TestFalse(TEXT("Not to someone far behind it"), Grid.HasCoverAlong(FSimPos(7.0, 1.0), FSimPos(14.0, 1.0)));
	TestFalse(TEXT("A boulder blocks sight"), Grid.HasSightLine(FSimPos(10.0, 6.0), FSimPos(14.0, 6.0)));

	// Walking round the wall: reachable, and longer than the straight line.
	{
		FSimState State;
		State.Grid = Grid;
		const int32 Walker = TerrainTestWalker(State, FSimPos(4.5, 6.0));
		if (!TestTrue(TEXT("Walker placed"), Walker != INDEX_NONE))
		{
			return false;
		}
		FSimPathMap Map;
		SimPathfinding::BuildPathMap(State, *State.FindUnit(Walker), -1.0, Map);
		const FSimPos Goal(7.5, 6.0);
		TArray<FSimPos> Path;
		TestTrue(TEXT("The other side of the wall is reachable"), Map.GetPath(Goal, Path));
		const double Cost = Map.GetCost(Goal);
		TestTrue(FString::Printf(TEXT("Round the wall's end costs more than 3 m (%.2f)"), Cost), Cost > 6.0);
		FString Error;
		TestTrue(TEXT("The path validates"), SimPathfinding::ValidatePath(State, *State.FindUnit(Walker), Path, -1.0, Error) >= 0.0);
		TestTrue(TEXT("Straight through doesn't"), SimPathfinding::ValidatePath(State, *State.FindUnit(Walker), { Goal }, -1.0, Error) < 0.0);
	}

	// Ground: a 4 m ridge between two people hides them from each other; climbing costs, going down doesn't.
	{
		FSimGrid Hill;
		Hill.Init(SimGeo::Tiles(10), SimGeo::Tiles(4));
		Hill.Ground.Init(11, 5, SimGeo::TileSize);
		for (int32 Y = 0; Y < 5; ++Y)
		{
			Hill.Ground.Sample(5, Y) = 4.0;
		}
		TestEqual(TEXT("Height on the ridge"), Hill.HeightAt(FSimPos(7.5, 3.0)), 4.0, 1.0e-6);
		TestEqual(TEXT("Halfway up"), Hill.HeightAt(FSimPos(6.75, 3.0)), 2.0, 1.0e-6);
		TestFalse(TEXT("The ridge blocks sight"), Hill.HasSightLine(FSimPos(2.0, 3.0), FSimPos(13.0, 3.0)));
		TestTrue(TEXT("From the top you see down"), Hill.HasSightLine(FSimPos(7.5, 3.0), FSimPos(13.0, 3.0)));
		const double Up = Hill.SegmentCost(FSimPos(6.0, 3.0), FSimPos(7.5, 3.0));
		const double Down = Hill.SegmentCost(FSimPos(7.5, 3.0), FSimPos(9.0, 3.0));
		TestEqual(TEXT("Climbing 4 m adds 8 m"), Up, 1.5 + 4.0 * SimGeo::ClimbCost, 1.0e-6);
		TestEqual(TEXT("Going down is free"), Down, 1.5, 1.0e-6);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimTerrainGeneratorsTest, "Adventuring.Sim.Terrain.Generators", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimTerrainGeneratorsTest::RunTest(const FString& Parameters)
{
	const ESimTerrainKind Kinds[] = { ESimTerrainKind::Wilds, ESimTerrainKind::Cave, ESimTerrainKind::Ruin };
	for (const ESimTerrainKind Kind : Kinds)
	{
		for (uint64 Seed = 1; Seed <= 6; ++Seed)
		{
			FSimTerrainParams Params;
			Params.Kind = Kind;
			FSimGrid Grid;
			FString Error;
			const FString Label = FString::Printf(TEXT("%s seed %llu"), SimTerrainGen::KindName(Kind), Seed);
			if (!TestTrue(Label + TEXT(" generates"), SimTerrainGen::Generate(Params, Seed, Grid, Error)))
			{
				AddError(Error);
				continue;
			}
			TestTrue(Label + TEXT(": has geometry"), Grid.HasGeometry());
			TestFalse(Label + TEXT(": has ground"), Grid.Ground.IsEmpty() && Kind != ESimTerrainKind::Cave);
			TestTrue(Label + TEXT(": the two sides are joined for a Large unit"),
				SimTerrainGen::AreConnected(Grid, SimTerrainGen::WestAnchor(Grid), SimTerrainGen::EastAnchor(Grid), 0.6));
			TestTrue(Label + TEXT(": spawn areas are clear"), Grid.IsCircleClear(SimTerrainGen::WestAnchor(Grid), 1.0)
				&& Grid.IsCircleClear(SimTerrainGen::EastAnchor(Grid), 1.0));

			FSimGrid Again;
			SimTerrainGen::Generate(Params, Seed, Again, Error);
			bool bSame = Again.Walls.Num() == Grid.Walls.Num() && Again.Solids.Num() == Grid.Solids.Num() && Again.Ground.Samples == Grid.Ground.Samples
				&& Again.Rock == Grid.Rock;
			for (int32 Index = 0; bSame && Index < Grid.Walls.Num(); ++Index)
			{
				bSame = Again.Walls[Index].A == Grid.Walls[Index].A && Again.Walls[Index].B == Grid.Walls[Index].B;
			}
			TestTrue(Label + TEXT(": same seed, same map"), bSame);
		}
	}

	// Different seeds give different maps.
	FSimTerrainParams Params;
	FSimGrid One;
	FSimGrid Two;
	FString Error;
	SimTerrainGen::Generate(Params, 1, One, Error);
	SimTerrainGen::Generate(Params, 2, Two, Error);
	TestFalse(TEXT("Seeds differ"), One.Ground.Samples == Two.Ground.Samples);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimTerrainFightsTest, "Adventuring.Sim.Terrain.Fights", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimTerrainFightsTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!TerrainTestLoadContent(*this, Content))
	{
		return false;
	}
	// Scenario fights moved onto generated ground: everyone placed clear, sides apart, and the AI plays to an end without
	// the rules rejecting a command.
	const ESimTerrainKind Kinds[] = { ESimTerrainKind::Wilds, ESimTerrainKind::Cave, ESimTerrainKind::Ruin };
	const TCHAR* Scenarios[] = { TEXT("bandit_ambush_l1"), TEXT("bandit_captain_l5"), TEXT("ogre_den_l1") };
	FSimBasicAI AI;
	FSimFightRunner::FOptions Options;
	Options.MaxRounds = 30;
	for (const ESimTerrainKind Kind : Kinds)
	{
		int32 Finished = 0;
		int32 Fights = 0;
		for (const TCHAR* ScenarioId : Scenarios)
		{
			for (uint64 Seed = 1; Seed <= 4; ++Seed)
			{
				const FString Label = FString::Printf(TEXT("%s on %s seed %llu"), ScenarioId, SimTerrainGen::KindName(Kind), Seed);
				FSimState State;
				TArray<FString> Errors;
				if (!FSimScenarioBuilder::Build(Content, FName(ScenarioId), Seed, State, Errors))
				{
					for (const FString& BuildError : Errors)
					{
						AddError(BuildError);
					}
					return false;
				}
				FSimTerrainParams Params;
				Params.Kind = Kind;
				FString Error;
				if (!TestTrue(Label + TEXT(": terrain applied"), SimTerrainGen::ApplyToFight(State, Params, Seed * 31, Error)))
				{
					AddError(Error);
					continue;
				}
				bool bClear = true;
				double PartyMaxX = 0.0;
				double EnemyMinX = TNumericLimits<double>::Max();
				for (const FSimUnit& Unit : State.Units)
				{
					bClear = bClear && SimPathfinding::CanEndOn(State, Unit, Unit.Position);
					if (Unit.Team == ESimTeam::Party)
					{
						PartyMaxX = FMath::Max(PartyMaxX, Unit.Position.X);
					}
					else
					{
						EnemyMinX = FMath::Min(EnemyMinX, Unit.Position.X);
					}
				}
				TestTrue(Label + TEXT(": everyone stands clear"), bClear);
				TestTrue(Label + TEXT(": party west, enemies east"), PartyMaxX < EnemyMinX);

				const FSimFightResult Result = FSimFightRunner::Run(State, Content, AI, AI, Options);
				++Fights;
				Finished += Result.bTimedOut ? 0 : 1;
				if (Result.RejectedCommands > 0)
				{
					AddError(FString::Printf(TEXT("%s: %d rejected AI commands, first: %s"), *Label, Result.RejectedCommands, *Result.FirstRejection));
				}
			}
		}
		AddInfo(FString::Printf(TEXT("%s: %d of %d fights finished inside 30 rounds"), SimTerrainGen::KindName(Kind), Finished, Fights));
		TestTrue(FString::Printf(TEXT("%s: most fights finish"), SimTerrainGen::KindName(Kind)), Finished * 4 >= Fights * 3);
	}
	return true;
}

#endif
