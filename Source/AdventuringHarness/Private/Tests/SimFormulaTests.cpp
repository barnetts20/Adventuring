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
	TestEqual(TEXT("Standard L1"), SimFormulas::TierMaxHP(ESimTier::Standard, 1), 15);
	TestEqual(TEXT("Standard L10"), SimFormulas::TierMaxHP(ESimTier::Standard, 10), 37);
	TestEqual(TEXT("Standard L20"), SimFormulas::TierMaxHP(ESimTier::Standard, 20), 62);
	TestEqual(TEXT("Elite L10"), SimFormulas::TierMaxHP(ESimTier::Elite, 10), 90);
	TestEqual(TEXT("Boss L1"), SimFormulas::TierMaxHP(ESimTier::Boss, 1), 72);
	TestEqual(TEXT("Boss L20"), SimFormulas::TierMaxHP(ESimTier::Boss, 20), 360);

	const int32 Mid = SimFormulas::TierMaxHP(ESimTier::Standard, 5);
	TestTrue(TEXT("Standard L5 sits between L1 and L10"), Mid > 15 && Mid < 37);

	// Monster damage scaling (tuning pass 1).
	TestEqual(TEXT("Standard L1 damage bonus"), SimFormulas::TierDamageBonus(ESimTier::Standard, 1), 4);
	TestEqual(TEXT("Standard L11 damage bonus"), SimFormulas::TierDamageBonus(ESimTier::Standard, 11), 14);
	TestEqual(TEXT("Boss L1 damage bonus"), SimFormulas::TierDamageBonus(ESimTier::Boss, 1), 9);
	TestEqual(TEXT("Boss L11 damage bonus"), SimFormulas::TierDamageBonus(ESimTier::Boss, 11), 21);
	TestEqual(TEXT("Elite L11 damage bonus"), SimFormulas::TierDamageBonus(ESimTier::Elite, 11), 14);
	TestEqual(TEXT("Minion L11 damage bonus"), SimFormulas::TierDamageBonus(ESimTier::Minion, 11), 5);
	TestEqual(TEXT("Exploit Opening adds no [W]"), SimFormulas::PathBonusWeaponDice(ESimPath::ExploitOpening, 11), 0);
	TestEqual(TEXT("Mender heal dice 1 at 1"), SimFormulas::MenderHealDice(1), 1);
	TestEqual(TEXT("Mender heal dice 2 at 5"), SimFormulas::MenderHealDice(5), 2);
	TestEqual(TEXT("Mender heal dice 3 at 11"), SimFormulas::MenderHealDice(11), 3);
	TestEqual(TEXT("Sneak 2d6 at 1"), SimFormulas::SneakDice(1), 2);
	TestEqual(TEXT("Sneak 2d6 at 4"), SimFormulas::SneakDice(4), 2);
	TestEqual(TEXT("Sneak 3d6 at 5"), SimFormulas::SneakDice(5), 3);
	TestEqual(TEXT("Sneak 3d6 at 10"), SimFormulas::SneakDice(10), 3);
	TestEqual(TEXT("Sneak 4d6 at 11"), SimFormulas::SneakDice(11), 4);
	TestEqual(TEXT("Steady Aim is the same at 11"), SimFormulas::PathBonusWeaponDice(ESimPath::SteadyAim, 11), SimFormulas::SteadyAimWeaponDice);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimFormulaDerivedTest, "Adventuring.Sim.Formulas.Derived", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimFormulaDerivedTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("Evasion: Agility +2 in heavy armor"), SimFormulas::Evasion(2, -2), 10);
	TestEqual(TEXT("Evasion: Agility +3 in leather"), SimFormulas::Evasion(3, 1), 14);
	TestEqual(TEXT("Accuracy: L1, +3"), SimFormulas::Accuracy(1, 3), 5);
	TestEqual(TEXT("Accuracy: L20, +5, +3 gear"), SimFormulas::Accuracy(20, 5, 3), 14);
	TestEqual(TEXT("Speed: 9 m base, Agility +3, no penalty"), SimFormulas::Speed(9.0, 3, 0.0), 10.5);
	TestEqual(TEXT("Speed: 9 m base, Agility +2, heavy armor"), SimFormulas::Speed(9.0, 2, 1.5), 9.0);
	TestEqual(TEXT("Speed never below 1.5 m"), SimFormulas::Speed(1.5, -5, 4.5), 1.5);
	TestEqual(TEXT("Initiative: Agility +2, heavy armor"), SimFormulas::InitiativeBonus(2, 2), 0);
	TestEqual(TEXT("Crit: Luck -1"), SimFormulas::CritChance(-1), 5);
	TestEqual(TEXT("Crit: Luck +1"), SimFormulas::CritChance(1), 5);
	TestEqual(TEXT("Crit: Luck +2"), SimFormulas::CritChance(2), 10);
	TestEqual(TEXT("Crit: Luck +5"), SimFormulas::CritChance(5), 15);
	TestEqual(TEXT("Check: even rating, 15 short of a DC is 30%"), SimFormulas::CheckPercent(0, 15), 30);
	TestEqual(TEXT("Check: never above 95%"), SimFormulas::CheckPercent(20, 5), 95);
	TestEqual(TEXT("Check: never below 5%"), SimFormulas::CheckPercent(0, 40), 5);
	TestTrue(TEXT("Check: 71 passes a 30% check"), SimFormulas::CheckPasses(71, 0, 15));
	TestFalse(TEXT("Check: 70 fails it"), SimFormulas::CheckPasses(70, 0, 15));
	TestEqual(TEXT("Check margin: just over the line is 0"), SimFormulas::CheckMargin(71, 0, 15), 0);
	TestEqual(TEXT("Check margin: 5 under the line is -1"), SimFormulas::CheckMargin(66, 0, 15), -1);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
