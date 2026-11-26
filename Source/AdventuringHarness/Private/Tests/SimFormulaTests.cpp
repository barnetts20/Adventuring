// Adventuring - automation tests for SimFormulas and FSimAttributes.

#include "Misc/AutomationTest.h"
#include "SimAttributes.h"
#include "SimFormulas.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimFormulaModifierTest, "Adventuring.Sim.Formulas.AttributeModifier", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimFormulaModifierTest::RunTest(const FString& Parameters)
{
	const int32 Cases[][2] = { { 6, -2 }, { 7, -2 }, { 8, -1 }, { 9, -1 }, { 10, 0 }, { 11, 0 }, { 12, 1 }, { 15, 2 }, { 16, 3 }, { 17, 3 }, { 20, 5 } };
	for (const auto& Case : Cases)
	{
		TestEqual(*FString::Printf(TEXT("Modifier of %d"), Case[0]), SimFormulas::AttributeModifier(Case[0]), Case[1]);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimFormulaProficiencyTest, "Adventuring.Sim.Formulas.Proficiency", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimFormulaProficiencyTest::RunTest(const FString& Parameters)
{
	const int32 Cases[][2] = { { 1, 2 }, { 4, 2 }, { 5, 3 }, { 8, 3 }, { 9, 4 }, { 13, 5 }, { 17, 6 }, { 20, 6 }, { 0, 2 }, { 25, 6 } };
	for (const auto& Case : Cases)
	{
		TestEqual(*FString::Printf(TEXT("Proficiency at level %d"), Case[0]), SimFormulas::ProficiencyBonus(Case[0]), Case[1]);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimFormulaPointBuyTest, "Adventuring.Sim.Formulas.PointBuy", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimFormulaPointBuyTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("8 costs 0"), SimFormulas::PointBuyCost(8), 0);
	TestEqual(TEXT("13 costs 5"), SimFormulas::PointBuyCost(13), 5);
	TestEqual(TEXT("14 costs 7"), SimFormulas::PointBuyCost(14), 7);
	TestEqual(TEXT("15 costs 9"), SimFormulas::PointBuyCost(15), 9);
	TestEqual(TEXT("7 is not buyable"), SimFormulas::PointBuyCost(7), -1);
	TestEqual(TEXT("16 is not buyable"), SimFormulas::PointBuyCost(16), -1);

	// The design doc's Guardian example: 15 / 14 / 13 / 11 / 10 / 9 = 27.
	FSimAttributes Guardian;
	Guardian.Set(ESimAttribute::Might, 15);
	Guardian.Set(ESimAttribute::Agility, 14);
	Guardian.Set(ESimAttribute::Spirit, 13);
	Guardian.Set(ESimAttribute::Presence, 11);
	Guardian.Set(ESimAttribute::Wits, 10);
	Guardian.Set(ESimAttribute::Luck, 9);
	TestEqual(TEXT("Guardian example costs 27"), Guardian.PointBuyTotal(), SimFormulas::PointBuyBudget);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimFormulaHeroHPTest, "Adventuring.Sim.Formulas.HeroHP", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimFormulaHeroHPTest::RunTest(const FString& Parameters)
{
	// The doc's HP table: Warrior with Might +3, the others with Might +1.
	struct FCase { const TCHAR* Name; int32 Base; int32 Growth; int32 MightMod; int32 L1; int32 L10; int32 L20; };
	const FCase Cases[] =
	{
		{ TEXT("Warrior"), 21, 6, 3, 30, 111, 201 },
		{ TEXT("Cleric"),  18, 5, 1, 21,  75, 135 },
		{ TEXT("Rogue"),   15, 4, 1, 18,  63, 113 },
		{ TEXT("Magus"),   13, 3, 1, 16,  52,  92 },
	};
	for (const FCase& Case : Cases)
	{
		TestEqual(*FString::Printf(TEXT("%s L1"), Case.Name), SimFormulas::HeroMaxHP(Case.Base, Case.Growth, Case.MightMod, 1), Case.L1);
		TestEqual(*FString::Printf(TEXT("%s L10"), Case.Name), SimFormulas::HeroMaxHP(Case.Base, Case.Growth, Case.MightMod, 10), Case.L10);
		TestEqual(*FString::Printf(TEXT("%s L20"), Case.Name), SimFormulas::HeroMaxHP(Case.Base, Case.Growth, Case.MightMod, 20), Case.L20);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimFormulaTierHPTest, "Adventuring.Sim.Formulas.TierHP", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimFormulaTierHPTest::RunTest(const FString& Parameters)
{
	// Enemy tier anchors from the doc.
	TestEqual(TEXT("Minion L1"), SimFormulas::TierMaxHP(ESimTier::Minion, 1), 1);
	TestEqual(TEXT("Minion L20"), SimFormulas::TierMaxHP(ESimTier::Minion, 20), 1);
	TestEqual(TEXT("Standard L1"), SimFormulas::TierMaxHP(ESimTier::Standard, 1), 12);
	TestEqual(TEXT("Standard L10"), SimFormulas::TierMaxHP(ESimTier::Standard, 10), 30);
	TestEqual(TEXT("Standard L20"), SimFormulas::TierMaxHP(ESimTier::Standard, 20), 50);
	TestEqual(TEXT("Elite L10"), SimFormulas::TierMaxHP(ESimTier::Elite, 10), 90);
	TestEqual(TEXT("Boss L1"), SimFormulas::TierMaxHP(ESimTier::Boss, 1), 80);
	TestEqual(TEXT("Boss L20"), SimFormulas::TierMaxHP(ESimTier::Boss, 20), 400);

	const int32 Mid = SimFormulas::TierMaxHP(ESimTier::Standard, 5);
	TestTrue(TEXT("Standard L5 sits between L1 and L10"), Mid > 12 && Mid < 30);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimFormulaDerivedTest, "Adventuring.Sim.Formulas.Derived", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimFormulaDerivedTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("Evasion: Agility +2 in heavy armor"), SimFormulas::Evasion(2, -2), 10);
	TestEqual(TEXT("Evasion: Agility +3 in leather"), SimFormulas::Evasion(3, 1), 14);
	TestEqual(TEXT("Accuracy: L1, +3"), SimFormulas::Accuracy(1, 3), 5);
	TestEqual(TEXT("Accuracy: L20, +5, +3 gear"), SimFormulas::Accuracy(20, 5, 3), 14);
	TestEqual(TEXT("Speed: 6 base, Agility +3, no penalty"), SimFormulas::Speed(6, 3, 0), 7);
	TestEqual(TEXT("Speed: 6 base, Agility +2, heavy armor"), SimFormulas::Speed(6, 2, 1), 6);
	TestEqual(TEXT("Speed never below 1"), SimFormulas::Speed(1, -5, 3), 1);
	TestEqual(TEXT("Initiative: Agility +2, heavy armor"), SimFormulas::InitiativeBonus(2, 2), 0);
	TestEqual(TEXT("Crit: Luck -1"), SimFormulas::CritRangeMin(-1), 20);
	TestEqual(TEXT("Crit: Luck +1"), SimFormulas::CritRangeMin(1), 20);
	TestEqual(TEXT("Crit: Luck +2"), SimFormulas::CritRangeMin(2), 19);
	TestEqual(TEXT("Crit: Luck +5"), SimFormulas::CritRangeMin(5), 18);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
