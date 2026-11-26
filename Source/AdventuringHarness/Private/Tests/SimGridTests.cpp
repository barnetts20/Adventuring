// Adventuring - automation tests for FSimGrid.

#include "Misc/AutomationTest.h"
#include "SimGrid.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimGridAsciiTest, "Adventuring.Sim.Grid.Ascii", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimGridAsciiTest::RunTest(const FString& Parameters)
{
	const TArray<FString> Rows = { TEXT(".#c"), TEXT("~^.") };
	FSimGrid Grid;
	FString Error;
	if (!TestTrue(TEXT("Parses"), FSimGrid::FromAscii(Rows, Grid, Error)))
	{
		AddError(Error);
		return false;
	}

	TestEqual(TEXT("Width"), Grid.Width, 3);
	TestEqual(TEXT("Height"), Grid.Height, 2);
	TestTrue(TEXT("Open tile is passable"), Grid.IsPassable(FIntPoint(0, 0)));
	TestFalse(TEXT("Wall blocks movement"), Grid.IsPassable(FIntPoint(1, 0)));
	TestTrue(TEXT("Wall blocks sight"), Grid.GetTile(FIntPoint(1, 0)).BlocksSight());
	TestFalse(TEXT("Low wall blocks movement"), Grid.IsPassable(FIntPoint(2, 0)));
	TestTrue(TEXT("Low wall gives cover"), Grid.GetTile(FIntPoint(2, 0)).GivesCover());
	TestFalse(TEXT("Low wall doesn't block sight"), Grid.GetTile(FIntPoint(2, 0)).BlocksSight());
	TestEqual(TEXT("Difficult terrain costs 2"), Grid.GetTile(FIntPoint(0, 1)).MoveCost(), 2);
	TestEqual(TEXT("High ground has elevation 1"), static_cast<int32>(Grid.GetTile(FIntPoint(1, 1)).Elevation), 1);
	TestFalse(TEXT("Out of bounds"), Grid.IsInBounds(FIntPoint(3, 0)));

	// Round trip through TileGlyph.
	FString Redrawn;
	for (int32 Y = 0; Y < Grid.Height; ++Y)
	{
		for (int32 X = 0; X < Grid.Width; ++X)
		{
			Redrawn.AppendChar(FSimGrid::TileGlyph(Grid.GetTile(FIntPoint(X, Y))));
		}
	}
	TestEqual(TEXT("Glyph round trip"), Redrawn, FString(TEXT(".#c~^.")));

	FSimGrid Bad;
	TestFalse(TEXT("Ragged rows are rejected"), FSimGrid::FromAscii({ TEXT("..."), TEXT("..") }, Bad, Error));
	TestFalse(TEXT("Unknown glyphs are rejected"), FSimGrid::FromAscii({ TEXT(".x.") }, Bad, Error));
	TestFalse(TEXT("Empty maps are rejected"), FSimGrid::FromAscii({}, Bad, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimGridDistanceTest, "Adventuring.Sim.Grid.Distance", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimGridDistanceTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("Same tile"), FSimGrid::Distance(FIntPoint(2, 2), FIntPoint(2, 2)), 0);
	TestEqual(TEXT("Adjacent"), FSimGrid::Distance(FIntPoint(2, 2), FIntPoint(3, 2)), 1);
	TestEqual(TEXT("Diagonal counts as 1"), FSimGrid::Distance(FIntPoint(2, 2), FIntPoint(3, 3)), 1);
	TestEqual(TEXT("Knight's move"), FSimGrid::Distance(FIntPoint(0, 0), FIntPoint(1, 2)), 2);
	TestEqual(TEXT("Long diagonal"), FSimGrid::Distance(FIntPoint(0, 0), FIntPoint(5, 3)), 5);

	FSimGrid Grid;
	FString Error;
	FSimGrid::FromAscii({ TEXT("..."), TEXT(".#."), TEXT("...") }, Grid, Error);

	TArray<FIntPoint> Neighbors;
	Grid.GetPassableNeighbors(FIntPoint(0, 0), Neighbors);
	TestEqual(TEXT("Corner next to a wall has 2 passable neighbours"), Neighbors.Num(), 2);

	Grid.GetPassableNeighbors(FIntPoint(1, 1), Neighbors);
	TestEqual(TEXT("Centre (itself a wall) still lists its 8 open neighbours"), Neighbors.Num(), 8);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
