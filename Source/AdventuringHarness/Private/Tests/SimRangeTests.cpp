// Adventuring - automation tests for FSimRange (rolled ranges; they replaced dice, Sam 2026-11-30).

#include "Misc/AutomationTest.h"
#include "SimRange.h"
#include "SimRng.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimRangeParseTest, "Adventuring.Sim.Range.Parse", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimRangeParseTest::RunTest(const FString& Parameters)
{
	struct FCase { const TCHAR* Text; FSimRange Expected; };
	const FCase Good[] =
	{
		{ TEXT("4-9"),      FSimRange(4, 9) },
		{ TEXT("4.5 - 9.2"), FSimRange(4.5, 9.2) },
		{ TEXT("7"),        FSimRange(7, 7) },
		{ TEXT("-2"),       FSimRange(-2, -2) },
		{ TEXT("-3--1"),    FSimRange(-3, -1) },
		// The old dice text still loads, as the range it could roll.
		{ TEXT("d8"),       FSimRange(1, 8) },
		{ TEXT("2d6"),      FSimRange(2, 12) },
		{ TEXT("2D6 + 1"),  FSimRange(3, 13) },
		{ TEXT("1d4-1"),    FSimRange(0, 3) },
	};
	for (const FCase& Case : Good)
	{
		FSimRange Parsed;
		if (TestTrue(*FString::Printf(TEXT("'%s' parses"), Case.Text), FSimRange::Parse(Case.Text, Parsed)))
		{
			TestTrue(*FString::Printf(TEXT("'%s' -> %s (got %s)"), Case.Text, *Case.Expected.ToString(), *Parsed.ToString()),
				FMath::IsNearlyEqual(Parsed.Min, Case.Expected.Min) && FMath::IsNearlyEqual(Parsed.Max, Case.Expected.Max));
		}
	}

	const TCHAR* Bad[] = { TEXT(""), TEXT("d"), TEXT("2d"), TEXT("d0"), TEXT("xd6"), TEXT("2d6+"), TEXT("9-4"), TEXT("4-"), TEXT("4..5"), TEXT("1d6+1d4"), TEXT("4-9-12") };
	for (const TCHAR* Text : Bad)
	{
		FSimRange Parsed;
		TestFalse(*FString::Printf(TEXT("'%s' is rejected"), Text), FSimRange::Parse(Text, Parsed));
	}

	TestEqual(TEXT("ToString"), FSimRange(4.5, 9).ToString(), FString(TEXT("4.5-9")));
	TestEqual(TEXT("ToString flat"), FSimRange::Flat(3).ToString(), FString(TEXT("3")));
	TestEqual(TEXT("Steps"), FSimRange::Steps(2, 6).ToString(), FString(TEXT("2-12")));
	TestEqual(TEXT("Whole rounds half away from zero"), SimRange::Whole(2.5), 3);
	TestEqual(TEXT("Whole rounds down below half"), SimRange::Whole(2.49), 2);
	TestEqual(TEXT("Whole of a negative"), SimRange::Whole(-2.5), -3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimRangeRollTest, "Adventuring.Sim.Range.Roll", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimRangeRollTest::RunTest(const FString& Parameters)
{
	FSimRng Rng(99);
	const FSimRange Range(3.5, 13);
	TestTrue(TEXT("Average"), FMath::IsNearlyEqual(Range.Average(), 8.25));

	double Total = 0.0;
	int64 WholeTotal = 0;
	const int32 Rolls = 20000;
	bool bFractional = false;
	for (int32 Index = 0; Index < Rolls; ++Index)
	{
		const double Roll = Range.Roll(Rng);
		if (Roll < Range.Min || Roll > Range.Max)
		{
			AddError(FString::Printf(TEXT("3.5-13 rolled %f"), Roll));
			return false;
		}
		bFractional = bFractional || Roll != FMath::FloorToDouble(Roll);
		Total += Roll;
		WholeTotal += Range.RollWhole(Rng);
	}
	TestTrue(TEXT("Rolls are real numbers, not steps"), bFractional);
	TestTrue(*FString::Printf(TEXT("Mean %.3f is close to 8.25"), Total / Rolls), FMath::Abs(Total / Rolls - 8.25) < 0.1);
	TestTrue(*FString::Printf(TEXT("Rounded mean %.3f is close to 8.25"), static_cast<double>(WholeTotal) / Rolls),
		FMath::Abs(static_cast<double>(WholeTotal) / Rolls - 8.25) < 0.1);

	const uint64 Before = Rng.GetState();
	TestEqual(TEXT("A flat range rolls its value"), FSimRange::Flat(4).RollWhole(Rng), 4);
	TestEqual(TEXT("A flat range leaves the stream alone"), Rng.GetState(), Before);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
