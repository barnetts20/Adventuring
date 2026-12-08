// Adventuring - automation tests for FSimGrid.

#include "Misc/AutomationTest.h"
#include "SimDebugText.h"
#include "SimGrid.h"
#include "SimState.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimGridAsciiTest, "Adventuring.Sim.Grid.Ascii", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimGridAsciiTest::RunTest(const FString& Parameters)
{
	// A character map loads as shapes, one character per 1.5 m: there is no tile layer underneath.
	const TArray<FString> Rows = { TEXT(".#c"), TEXT("~^.") };
	FSimGrid Grid;
	FString Error;
	if (!TestTrue(TEXT("Parses"), FSimGrid::FromAscii(Rows, Grid, Error)))
	{
		AddError(Error);
		return false;
	}

	TestEqual(TEXT("Width in metres"), Grid.WidthMetres(), 4.5);
	TestEqual(TEXT("Height in metres"), Grid.HeightMetres(), 3.0);
	TestEqual(TEXT("A wall and a low wall become two solids"), Grid.Solids.Num(), 2);
	TestEqual(TEXT("The mud becomes a patch"), Grid.Patches.Num(), 1);
	TestTrue(TEXT("Open ground is clear"), Grid.IsCircleClear(FSimGrid::MapPoint(0, 0), 0.4));
	TestEqual(TEXT("Wall blocks fully"), Grid.BlockAt(FSimGrid::MapPoint(1, 0), 0.1), 2);
	TestEqual(TEXT("Low wall blocks low"), Grid.BlockAt(FSimGrid::MapPoint(2, 0), 0.1), 1);
	TestFalse(TEXT("Wall blocks sight"), Grid.HasSightLine(FSimPos(0.75, 0.2), FSimPos(4.4, 0.2)));
	TestTrue(TEXT("Low wall doesn't block sight"), Grid.HasSightLine(FSimPos(3.2, 1.4), FSimPos(4.4, 0.1)));
	TestEqual(TEXT("Difficult ground costs double"), Grid.MoveMultiplierAt(FSimGrid::MapPoint(0, 1)), 2.0);
	TestEqual(TEXT("...and only inside its square"), Grid.MoveMultiplierAt(FSimPos(1.6, 2.25)), 1.0);
	TestEqual(TEXT("High ground stands 1.5 m up"), Grid.HeightAt(FSimGrid::MapPoint(1, 1)), 1.5, 1.e-9);
	TestEqual(TEXT("...all the way to its edge"), Grid.HeightAt(FSimPos(3.0, 2.25)), 1.5, 1.e-9);
	TestEqual(TEXT("...sloping down over the next half metre"), Grid.HeightAt(FSimPos(3.25, 2.25)), 0.75, 1.e-9);
	TestEqual(TEXT("...to the ground beyond"), Grid.HeightAt(FSimGrid::MapPoint(2, 1)), 0.0, 1.e-9);
	TestFalse(TEXT("Out of bounds"), Grid.IsInBounds(FSimPos(4.6, 0.5)));

	// The ground reads back as the characters it was written in.
	FSimState State;
	State.Grid = Grid;
	TestEqual(TEXT("Glyph round trip"), SimDebugText::DrawGrid(State), FString(TEXT(".#c\n~^.\n")));

	FSimGrid Bad;
	TestFalse(TEXT("Ragged rows are rejected"), FSimGrid::FromAscii({ TEXT("..."), TEXT("..") }, Bad, Error));
	TestFalse(TEXT("Unknown glyphs are rejected"), FSimGrid::FromAscii({ TEXT(".x.") }, Bad, Error));
	TestFalse(TEXT("Empty maps are rejected"), FSimGrid::FromAscii({}, Bad, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimGridShapesTest, "Adventuring.Sim.Grid.Shapes", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimGridShapesTest::RunTest(const FString& Parameters)
{
	// Runs of one character merge into rectangles: as wide as the run goes, then as tall as whole rows allow.
	FSimGrid Grid;
	FString Error;
	if (!FSimGrid::FromAscii({ TEXT("###.."), TEXT("###.~"), TEXT("#...~") }, Grid, Error))
	{
		AddError(Error);
		return false;
	}
	TestEqual(TEXT("Two wall blocks: 3 x 2 and the 1 x 1 under it"), Grid.Solids.Num(), 2);
	TestEqual(TEXT("One mud strip, two tall"), Grid.Patches.Num(), 1);
	TestTrue(TEXT("A body fits beside the wall's foot"), Grid.IsCircleClear(FSimPos(2.25, 3.75), 0.4));
	TestFalse(TEXT("...but not across its corner"), Grid.IsCircleClear(FSimPos(1.7, 3.2), 0.4));

	// Created terrain is tagged, and only its own shapes go when it is taken away.
	FSimSolid Pillar;
	Pillar.Points = { FSimPos(6.0, 0.5), FSimPos(6.5, 0.5), FSimPos(6.5, 1.0), FSimPos(6.0, 1.0) };
	Pillar.Tag = 7;
	Grid.Solids.Add(Pillar);
	Grid.MarkGeometryChanged();
	TestFalse(TEXT("The pillar blocks"), Grid.IsCircleClear(FSimPos(6.25, 0.75), 0.2));
	TestEqual(TEXT("Taking tag 7 away removes one shape"), Grid.RemoveTagged(7), 1);
	TestTrue(TEXT("...and the ground is clear again"), Grid.IsCircleClear(FSimPos(6.25, 0.75), 0.2));
	TestEqual(TEXT("The map's own shapes stay"), Grid.Solids.Num(), 2);
	TestEqual(TEXT("Tag 0 (the map's own) is never taken"), Grid.RemoveTagged(0), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimGridMetricTest, "Adventuring.Sim.Grid.Metric", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimGridMetricTest::RunTest(const FString& Parameters)
{
	// Gridless combat (Sam 2026-12-01): a map character is 1.5 m and its column and row convert to its middle; ranges are
	// edge to edge.
	TestTrue(TEXT("tile (2, 1) is centred at (3.75, 2.25)"), FSimPos(FIntPoint(2, 1)) == FSimPos(3.75, 2.25));
	TestEqual(TEXT("gap between neighbours' edges"), SimGeo::Gap(FIntPoint(0, 0), 0.4, FIntPoint(1, 0), 0.4), 0.7, 1.e-9);
	TestTrue(TEXT("diagonal neighbours are in melee reach"),
		SimGeo::Within(SimGeo::Gap(FIntPoint(0, 0), 0.4, FIntPoint(1, 1), 0.4), SimGeo::MeleeReach));
	TestFalse(TEXT("two squares away is not"),
		SimGeo::Within(SimGeo::Gap(FIntPoint(0, 0), 0.4, FIntPoint(2, 0), 0.4), SimGeo::MeleeReach));
	TestEqual(TEXT("metres read cleanly"), SimGeo::Metres(9.0), FString(TEXT("9 m")));
	TestEqual(TEXT("...with a tenth when needed"), SimGeo::Metres(4.5), FString(TEXT("4.5 m")));

	FSimGrid Grid;
	FString Error;
	if (!FSimGrid::FromAscii({ TEXT("....."), TEXT("..#.."), TEXT("..c.."), TEXT(".....") }, Grid, Error))
	{
		AddError(Error);
		return false;
	}
	TestTrue(TEXT("a unit fits in the middle of a square"), Grid.IsCircleClear(FIntPoint(0, 0), 0.4));
	TestFalse(TEXT("...but not hard against a wall"), Grid.IsCircleClear(FSimPos(2.9, 2.25), 0.4));
	TestFalse(TEXT("...or hanging off the map"), Grid.IsCircleClear(FSimPos(0.2, 0.75), 0.4));
	TestFalse(TEXT("the wall blocks sight across it"), Grid.HasSightLine(FIntPoint(0, 1), FIntPoint(4, 1)));
	TestTrue(TEXT("the low wall doesn't"), Grid.HasSightLine(FIntPoint(0, 2), FIntPoint(4, 2)));
	TestTrue(TEXT("a low wall next to the target is cover"), Grid.HasCoverAlong(FIntPoint(0, 2), FIntPoint(3, 2)));
	TestFalse(TEXT("one far from it isn't"), Grid.HasCoverAlong(FIntPoint(4, 2), FIntPoint(0, 2)));
	TestEqual(TEXT("walking 3 m of open ground costs 3"), Grid.SegmentCost(FIntPoint(0, 0), FIntPoint(2, 0)), 3.0, 1.e-6);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
