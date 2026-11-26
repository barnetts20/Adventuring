// Adventuring - automation tests for FSimDice.

#include "Misc/AutomationTest.h"
#include "SimDice.h"
#include "SimRng.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDiceParseTest, "Adventuring.Sim.Dice.Parse", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDiceParseTest::RunTest(const FString& Parameters)
{
	struct FCase { const TCHAR* Text; FSimDice Expected; };
	const FCase Good[] =
	{
		{ TEXT("d8"),       FSimDice(1, 8) },
		{ TEXT("1d12"),     FSimDice(1, 12) },
		{ TEXT("2d6"),      FSimDice(2, 6) },
		{ TEXT("2D6 + 1"),  FSimDice(2, 6, 1) },
		{ TEXT("1d4-1"),    FSimDice(1, 4, -1) },
		{ TEXT("3"),        FSimDice(0, 0, 3) },
		{ TEXT("-2"),       FSimDice(0, 0, -2) },
	};
	for (const FCase& Case : Good)
	{
		FSimDice Parsed;
		if (TestTrue(*FString::Printf(TEXT("'%s' parses"), Case.Text), FSimDice::Parse(Case.Text, Parsed)))
		{
			TestTrue(*FString::Printf(TEXT("'%s' -> %s (got %s)"), Case.Text, *Case.Expected.ToString(), *Parsed.ToString()), Parsed == Case.Expected);
		}
	}

	const TCHAR* Bad[] = { TEXT(""), TEXT("d"), TEXT("2d"), TEXT("d0"), TEXT("xd6"), TEXT("2d6+"), TEXT("2d6*2"), TEXT("1d6+1d4") };
	for (const TCHAR* Text : Bad)
	{
		FSimDice Parsed;
		TestFalse(*FString::Printf(TEXT("'%s' is rejected"), Text), FSimDice::Parse(Text, Parsed));
	}

	TestEqual(TEXT("ToString round trip"), FSimDice(2, 6, -1).ToString(), FString(TEXT("2d6-1")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDiceRollTest, "Adventuring.Sim.Dice.Roll", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDiceRollTest::RunTest(const FString& Parameters)
{
	FSimRng Rng(99);
	const FSimDice Dice(2, 6, 1);
	TestEqual(TEXT("Min"), Dice.Min(), 3);
	TestEqual(TEXT("Max"), Dice.Max(), 13);
	TestTrue(TEXT("Average"), FMath::IsNearlyEqual(Dice.Average(), 8.0));

	int64 Total = 0;
	const int32 Rolls = 20000;
	for (int32 Index = 0; Index < Rolls; ++Index)
	{
		const int32 Roll = Dice.Roll(Rng);
		if (Roll < Dice.Min() || Roll > Dice.Max())
		{
			AddError(FString::Printf(TEXT("2d6+1 rolled %d"), Roll));
			return false;
		}
		Total += Roll;
	}
	const double Mean = static_cast<double>(Total) / Rolls;
	TestTrue(*FString::Printf(TEXT("Mean %.3f is close to 8"), Mean), FMath::Abs(Mean - 8.0) < 0.1);

	TestEqual(TEXT("Flat dice roll their bonus"), FSimDice(0, 0, 4).Roll(Rng), 4);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
