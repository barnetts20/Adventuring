// Adventuring - automation tests for the shared Rare pool (rares.json, Sam 2026-12-03): a card's Rare options are its
// own two plus every shared Rare that fits it (6 to 12 in all); fit reads the card's delivery, mode, roles and shape,
// so a projectile Rare never lands on a melee card.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCardGen.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimRarePool.h"
#include "SimRng.h"
#include "SimState.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool SharedRareLoad(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	const FSimSharedRare* FindShared(const FSimContent& Content, const TCHAR* Name)
	{
		return Content.SharedRares.FindByPredicate([Name](const FSimSharedRare& Rare) { return Rare.Name == Name; });
	}

	bool AnyFits(const FSimSharedRare& Rare, const FSimCardDef& Card)
	{
		return Rare.Fits.ContainsByPredicate([&Card](const FSimRareFit& Fit) { return SimRarePool::FitMatches(Fit, Card); });
	}

	/** A plain weapon attack card with the given delivery. */
	FSimCardDef SharedRareTestCard(ESimDeliveryKind Kind, bool bSpell)
	{
		FSimCardDef Card;
		Card.Id = FName(TEXT("test_card"));
		Card.Target = ESimCardTarget::Enemy;
		Card.Delivery.Kind = Kind;
		Card.Cost = 1;
		if (bSpell)
		{
			Card.Tags.Add(FName(TEXT("Spell")));
			Card.RangeKind = ESimCardRange::Fixed;
			Card.Range = 9.0;
		}
		FSimCardEffect& Attack = Card.Effects.AddDefaulted_GetRef();
		Attack.Type = ESimEffectType::Attack;
		Attack.Weapon = bSpell ? 0.0 : 1.0;
		return Card;
	}

	bool AddsProjectile(const FSimCardDef& Common, const FSimCardDef& Rare)
	{
		auto Count = [](const FSimCardDef& Card)
		{
			int32 N = 0;
			for (const FSimCardEffect& Effect : Card.Effects)
			{
				N += Effect.Fork + Effect.Ricochet + (Effect.bReturns ? 1 : 0);
			}
			return N;
		};
		return Count(Rare) > Count(Common);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSharedRarePoolTest, "Adventuring.Sim.SharedRares.PoolAndCounts", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSharedRarePoolTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!SharedRareLoad(*this, Content)) { return false; }
	TestTrue(TEXT("The shared pool loaded"), Content.SharedRares.Num() >= 40);

	int32 ClassCards = 0;
	TArray<FString> Outside;
	for (const TPair<FName, FSimAuthoredRarity>& Pair : Content.AuthoredRarity)
	{
		const FSimAuthoredRarity& Authored = Pair.Value;
		if (Authored.OwnRares == 0)
		{
			continue;
		}
		++ClassCards;
		const int32 Options = Authored.Rares.Num();
		if (Options < 6 || Options > 12)
		{
			Outside.Add(FString::Printf(TEXT("%s: %d"), *Pair.Key.ToString(), Options));
		}
		TestEqual(*FString::Printf(TEXT("%s: every Legendary on every Rare"), *Pair.Key.ToString()), Authored.Legendaries.Num(),
			Authored.LegendaryKinds * Authored.Bases());
		for (int32 Index = 0; Index < Authored.Rares.Num(); ++Index)
		{
			TestEqual(TEXT("Own Rares first, then shared"), Authored.Rares[Index].bShared, Index >= Authored.OwnRares);
		}
	}
	TestTrue(TEXT("Every class card has Rares"), ClassCards >= 200);
	TestEqual(*FString::Printf(TEXT("Cards outside 6-12 Rare options: %s"), *FString::Join(Outside, TEXT(", "))), Outside.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSharedRareFitTest, "Adventuring.Sim.SharedRares.Fits", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSharedRareFitTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!SharedRareLoad(*this, Content)) { return false; }
	const FSimSharedRare* Twin = FindShared(Content, TEXT("Twin-tailed"));
	const FSimSharedRare* Parry = FindShared(Content, TEXT("Parrying"));
	const FSimSharedRare* Returning = FindShared(Content, TEXT("Returning"));
	const FSimSharedRare* Echo = FindShared(Content, TEXT("Echoing"));
	if (!TestNotNull(TEXT("Twin-tailed"), Twin) || !TestNotNull(TEXT("Parrying"), Parry) || !TestNotNull(TEXT("Returning"), Returning)
		|| !TestNotNull(TEXT("Echoing"), Echo))
	{
		return false;
	}

	const FSimCardDef Swing = SharedRareTestCard(ESimDeliveryKind::Swing, false);
	const FSimCardDef Shot = SharedRareTestCard(ESimDeliveryKind::Shot, false);
	const FSimCardDef Throw = SharedRareTestCard(ESimDeliveryKind::Throw, false);
	const FSimCardDef Bolt = SharedRareTestCard(ESimDeliveryKind::Bolt, true);
	TestEqual(TEXT("A swing is melee"), SimRarePool::CardMode(Swing), FName(TEXT("melee")));
	TestEqual(TEXT("A shot is ranged"), SimRarePool::CardMode(Shot), FName(TEXT("ranged")));
	TestEqual(TEXT("A spell bolt is a spell"), SimRarePool::CardMode(Bolt), FName(TEXT("spell")));

	TestFalse(TEXT("No extra projectile on a swing"), AnyFits(*Twin, Swing));
	TestTrue(TEXT("An extra projectile on a shot"), AnyFits(*Twin, Shot));
	TestTrue(TEXT("An extra projectile on a spell bolt"), AnyFits(*Twin, Bolt));
	TestTrue(TEXT("Riposte on a swing"), AnyFits(*Parry, Swing));
	TestFalse(TEXT("No riposte on a shot"), AnyFits(*Parry, Shot));
	TestTrue(TEXT("A thrown weapon returns"), AnyFits(*Returning, Throw));
	TestFalse(TEXT("A shot doesn't"), AnyFits(*Returning, Shot));
	TestTrue(TEXT("A damage spell can echo"), AnyFits(*Echo, Bolt));
	TestFalse(TEXT("A weapon swing can't"), AnyFits(*Echo, Swing));

	// The card already doing it rules a shared Rare out: an echoing spell can't echo again, a forking shot can't fork again.
	FSimCardDef Echoing = Bolt;
	Echoing.EchoPercent = 50;
	TestFalse(TEXT("No echo on an echo"), SimRarePool::SharedRareFits(*Echo, Echoing, {}));
	FSimCardDef Forking = Shot;
	Forking.Effects[0].Fork = 1;
	TestFalse(TEXT("No fork on a fork"), SimRarePool::SharedRareFits(*Twin, Forking, {}));
	TestTrue(TEXT("A plain shot takes it"), SimRarePool::SharedRareFits(*Twin, Shot, {}));

	// The rider lands on the card's attack: Twin-tailed on a shot forks it.
	const FSimAuthoredRarity* Knife = Content.AuthoredRarity.Find(FName(TEXT("throwing_knife")));
	if (TestNotNull(TEXT("Throwing Knife"), Knife))
	{
		const FSimAuthoredTier* Tier = Knife->Rares.FindByPredicate([](const FSimAuthoredTier& Each) { return Each.Name == TEXT("Twin-tailed"); });
		if (TestNotNull(TEXT("Throwing Knife can roll Twin-tailed"), Tier))
		{
			TestTrue(TEXT("Its attack forks"), Tier->Card.Effects.ContainsByPredicate([](const FSimCardEffect& Effect) { return Effect.Type == ESimEffectType::Attack && Effect.Fork == 1; }));
			TestTrue(TEXT("Shared"), Tier->bShared);
			TestEqual(TEXT("Its family"), Tier->Family, FString(TEXT("extra-strikes")));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSharedRareMeleeTest, "Adventuring.Sim.SharedRares.NoMeleeProjectiles", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSharedRareMeleeTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!SharedRareLoad(*this, Content)) { return false; }
	int32 MeleeCards = 0;
	for (const TPair<FName, FSimAuthoredRarity>& Pair : Content.AuthoredRarity)
	{
		const FSimCardDef* Common = Content.FindCard(Pair.Key);
		if (!Common || SimRarePool::CardMode(*Common) != TEXT("melee"))
		{
			continue;
		}
		++MeleeCards;
		for (const FSimAuthoredTier& Tier : Pair.Value.Rares)
		{
			if (Tier.bShared)
			{
				TestFalse(*FString::Printf(TEXT("%s: shared Rare '%s' adds a projectile to a melee card"), *Pair.Key.ToString(), *Tier.Name),
					AddsProjectile(*Common, Tier.Card));
			}
		}
	}
	TestTrue(TEXT("Melee cards checked"), MeleeCards >= 40);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSharedRareRollTest, "Adventuring.Sim.SharedRares.Rolls", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSharedRareRollTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!SharedRareLoad(*this, Content)) { return false; }
	const FName SwingId(TEXT("heavy_swing"));
	const FSimAuthoredRarity* Authored = Content.AuthoredRarity.Find(SwingId);
	if (!TestNotNull(TEXT("Heavy Swing"), Authored)) { return false; }

	bool bOwn = false;
	bool bShared = false;
	TSet<FString> Seen;
	for (int32 Seed = 0; Seed < 300; ++Seed)
	{
		FSimCardDef Rare;
		if (!TestTrue(TEXT("Rare generated"), SimCardGen::Generate(Content, SwingId, 2, 50, Seed, Rare)) || Rare.TierLines.Num() < 2)
		{
			return false;
		}
		const FString Name = Rare.TierLines[1].Modifier;
		Seen.Add(Name);
		const FSimAuthoredTier* Tier = Authored->Rares.FindByPredicate([&Name](const FSimAuthoredTier& Each) { return Each.Name == Name; });
		if (!TestNotNull(*FString::Printf(TEXT("'%s' is one of Heavy Swing's Rare options"), *Name), Tier))
		{
			continue;
		}
		(Tier->bShared ? bShared : bOwn) = true;
		TestTrue(TEXT("Named for it"), Rare.Name.StartsWith(Name));
		if (Name == TEXT("Jagged"))
		{
			TestTrue(TEXT("Jagged cuts bleed"), Rare.Effects.ContainsByPredicate([](const FSimCardEffect& Effect) { return Effect.Type == ESimEffectType::ApplyStatus && Effect.Status == ESimStatus::Bleeding; }));
		}
		FSimCardDef Legend;
		SimCardGen::Generate(Content, SwingId, 3, 50, Seed, Legend);
		TestTrue(TEXT("The Legendary keeps the Rare it grew from"), Legend.TierLines.Num() > 2 && Legend.TierLines[1].Modifier == Name);
	}
	TestTrue(TEXT("Its own Rares roll"), bOwn);
	TestTrue(TEXT("Shared Rares roll"), bShared);
	TestEqual(TEXT("Every option turns up in 300 seeds"), Seen.Num(), Authored->Rares.Num());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckProfileTest, "Adventuring.Sim.SharedRares.DeckProfiles", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckProfileTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!SharedRareLoad(*this, Content)) { return false; }
	// Highest and lowest tier in the heroes' decks after a profile, at the scenario's level.
	auto Tiers = [this, &Content](const TCHAR* Scenario, const TCHAR* Profile, int32& OutLow, int32& OutHigh, int32& OutCards)
	{
		FSimState State;
		TArray<FString> Errors;
		OutLow = 9;
		OutHigh = -1;
		OutCards = 0;
		if (!TestTrue(TEXT("Scenario builds"), FSimScenarioBuilder::Build(Content, FName(Scenario), 3, State, Errors)))
		{
			return false;
		}
		for (FSimUnit& Unit : State.Units)
		{
			if (!Unit.bHero)
			{
				continue;
			}
			FSimRng Rng(7, Unit.Id);
			if (!TestTrue(TEXT("Known profile"), FSimUnitFactory::ApplyDeckProfile(Content, Unit, FName(Profile), Rng)))
			{
				return false;
			}
			for (const FName CardId : Unit.Deck)
			{
				const FSimCardDef* Card = Content.FindCard(CardId);
				if (Card && (Card->Number > 0 || !Card->VariantOf.IsNone()))
				{
					OutLow = FMath::Min(OutLow, Unit.CardTier(*Card));
					OutHigh = FMath::Max(OutHigh, Unit.CardTier(*Card));
					++OutCards;
				}
			}
		}
		return OutCards > 0;
	};
	int32 Low = 0;
	int32 High = 0;
	int32 Cards = 0;
	if (Tiers(TEXT("bandit_ambush_l11"), TEXT("common"), Low, High, Cards)) { TestEqual(TEXT("common: all Common"), High, 0); }
	if (Tiers(TEXT("bandit_ambush_l11"), TEXT("legendary"), Low, High, Cards))
	{
		TestEqual(TEXT("legendary at 11: Legendaries"), High, 3);
		TestTrue(TEXT("legendary: nothing below Uncommon"), Low >= 1);
	}
	if (Tiers(TEXT("bandit_ambush_l5"), TEXT("legendary"), Low, High, Cards)) { TestEqual(TEXT("legendary at 5: gated to Rare"), High, 2); }
	if (Tiers(TEXT("bandit_ambush_l1"), TEXT("rare"), Low, High, Cards)) { TestEqual(TEXT("rare at 1: gated to Common"), High, 0); }
	if (Tiers(TEXT("bandit_ambush_l5"), TEXT("uncommon"), Low, High, Cards)) { TestEqual(TEXT("uncommon: at most Uncommon"), High, 1); }
	FSimUnit Blank;
	FSimRng Rng(1, 1);
	TestFalse(TEXT("An unknown profile is refused"), FSimUnitFactory::ApplyDeckProfile(Content, Blank, FName(TEXT("mythic")), Rng));
	return true;
}

#endif
