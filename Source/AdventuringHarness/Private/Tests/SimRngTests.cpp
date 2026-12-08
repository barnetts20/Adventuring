// Adventuring - automation tests for FSimRng.

#include "Misc/AutomationTest.h"
#include "SimRng.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimRngKnownAnswerTest, "Adventuring.Sim.Rng.KnownAnswer", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimRngKnownAnswerTest::RunTest(const FString& Parameters)
{
	// Reference PCG32 output for seed 42, stream 54 (pcg32-demo). If this fails,
	// the generator changed and every saved replay is invalid.
	const uint32 Expected[] = { 0xa15c02b7u, 0x7b47f409u, 0xba1d3330u, 0x83d2f293u, 0xbfa4784bu, 0xcbed606eu };

	FSimRng Rng(42, 54);
	for (int32 Index = 0; Index < static_cast<int32>(UE_ARRAY_COUNT(Expected)); ++Index)
	{
		TestEqual(*FString::Printf(TEXT("Output %d"), Index), static_cast<int64>(Rng.NextUInt32()), static_cast<int64>(Expected[Index]));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimRngDeterminismTest, "Adventuring.Sim.Rng.Determinism", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimRngDeterminismTest::RunTest(const FString& Parameters)
{
	FSimRng A(1234);
	FSimRng B(1234);
	for (int32 Index = 0; Index < 1000; ++Index)
	{
		if (A.NextUInt32() != B.NextUInt32())
		{
			AddError(FString::Printf(TEXT("Same seed diverged at draw %d"), Index));
			return false;
		}
	}

	// Same seed, different stream: should not produce the same sequence.
	FSimRng Combat(1234, 1);
	FSimRng Loot(1234, 2);
	int32 Matches = 0;
	for (int32 Index = 0; Index < 100; ++Index)
	{
		Matches += (Combat.NextUInt32() == Loot.NextUInt32()) ? 1 : 0;
	}
	TestTrue(TEXT("Different streams are independent"), Matches < 5);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimRngDiceRangeTest, "Adventuring.Sim.Rng.DiceRange", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimRngDiceRangeTest::RunTest(const FString& Parameters)
{
	FSimRng Rng(7);
	const int32 DieSizes[] = { 4, 6, 8, 10, 12, 20 };

	for (const int32 Sides : DieSizes)
	{
		TArray<int32> Counts;
		Counts.SetNumZeroed(Sides + 1);

		const int32 Rolls = Sides * 2000;
		for (int32 Index = 0; Index < Rolls; ++Index)
		{
			const int32 Roll = Rng.RangeInclusive(1, Sides);
			if (Roll < 1 || Roll > Sides)
			{
				AddError(FString::Printf(TEXT("d%d rolled %d"), Sides, Roll));
				return false;
			}
			++Counts[Roll];
		}

		// Every face shows up, and none is wildly off its expected 2000.
		for (int32 Face = 1; Face <= Sides; ++Face)
		{
			TestTrue(*FString::Printf(TEXT("d%d face %d count %d within 1600..2400"), Sides, Face, Counts[Face]),
				Counts[Face] > 1600 && Counts[Face] < 2400);
		}
	}

	double Sum = 0.0;
	for (int32 Index = 0; Index < 20000; ++Index)
	{
		const double Unit = Rng.NextUnit();
		if (Unit < 0.0 || Unit >= 1.0)
		{
			AddError(FString::Printf(TEXT("NextUnit gave %f"), Unit));
			return false;
		}
		Sum += Unit;
	}
	TestTrue(*FString::Printf(TEXT("NextUnit mean %.4f near 0.5"), Sum / 20000), FMath::Abs(Sum / 20000 - 0.5) < 0.01);
	const double Uniform = Rng.Uniform(2.5, 4.0);
	TestTrue(TEXT("Uniform within its range"), Uniform >= 2.5 && Uniform < 4.0);
	const int32 Percent = Rng.RollPercent();
	TestTrue(TEXT("Percentile within 1..100"), Percent >= 1 && Percent <= 100);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
