// Adventuring - automation tests for deck building: saved deck lists, the slot rule, ownership and the level gate.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCardGen.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimDeckBuild.h"
#include "SimFormulas.h"
#include "SimUnit.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool DeckBuildLoadContent(FAutomationTestBase& Test, FSimContent& OutContent)
	{
		TArray<FString> Errors;
		const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return bLoaded;
	}

	/** A Common of Pool for Slot that isn't Except, or None. Lowest id first, so the test is stable. */
	FName DeckBuildOtherCard(const FSimContent& Content, FName Pool, int32 Slot, FName Except)
	{
		TArray<FName> Ids;
		for (const TPair<FName, FSimCardDef>& Pair : Content.Cards)
		{
			const FSimCardDef& Card = Pair.Value;
			if (Card.Pool == Pool && Card.Number == Slot && Card.VariantOf.IsNone() && Card.Id != Except
				&& SimFormulas::RarityTier(Card.Rarity) == 0)
			{
				Ids.Add(Card.Id);
			}
		}
		Ids.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
		return Ids.Num() > 0 ? Ids[0] : NAME_None;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckBuildSubclassesTest, "Adventuring.Sim.DeckBuild.SubclassesAndDefaults", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckBuildSubclassesTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckBuildLoadContent(*this, Content))
	{
		return false;
	}
	TArray<FName> Subclasses;
	SimDeckBuild::ListSubclasses(Content, Subclasses);
	TestTrue(TEXT("Guardian has a deck"), Subclasses.Contains(FName(TEXT("guardian_warrior"))));
	TestTrue(TEXT("Enchanter has a deck"), Subclasses.Contains(FName(TEXT("enchanter_magus"))));
	TestTrue(TEXT("Warlord has a deck"), Subclasses.Contains(FName(TEXT("warlord_warrior"))));
	TestTrue(TEXT("Trickster has a deck"), Subclasses.Contains(FName(TEXT("trickster_rogue"))));
	TestTrue(TEXT("Oracle has a deck"), Subclasses.Contains(FName(TEXT("oracle_cleric"))));
	TestFalse(TEXT("Sorcerer has no deck (whole pool)"), Subclasses.Contains(FName(TEXT("wild_sorcerer"))));

	// Every subclass's default deck is what the preset builds with, and is legal with nothing owned.
	const TArray<FSimOwnedCard> NoneOwned;
	for (const FName Subclass : Subclasses)
	{
		FSimDeckList Deck;
		Deck.Name = TEXT("Default");
		Deck.Subclass = Subclass;
		TestTrue(FString::Printf(TEXT("%s: default slots"), *Subclass.ToString()), SimDeckBuild::DefaultSlots(Content, Subclass, Deck.Slots));
		TestEqual(FString::Printf(TEXT("%s: 25 slots"), *Subclass.ToString()), Deck.Slots.Num(), SimFormulas::DeckSlots);

		TArray<FString> Problems;
		SimDeckBuild::Validate(Content, Deck, NoneOwned, Problems);
		for (const FString& Problem : Problems)
		{
			AddError(FString::Printf(TEXT("%s default deck: %s"), *Subclass.ToString(), *Problem));
		}

		FSimUnit Unit;
		TArray<FString> Errors;
		if (TestTrue(FString::Printf(TEXT("%s builds"), *Subclass.ToString()), FSimUnitFactory::Build(Content, *Content.FindUnit(Subclass), 0, Unit, Errors)))
		{
			TestTrue(FString::Printf(TEXT("%s: default slots match the preset's deck"), *Subclass.ToString()), Unit.Deck == Deck.Slots);
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckBuildFitTest, "Adventuring.Sim.DeckBuild.SlotRule", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckBuildFitTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckBuildLoadContent(*this, Content))
	{
		return false;
	}
	const FName Warrior(TEXT("warrior"));
	const FName Rogue(TEXT("rogue"));
	const FSimClassDef* ClassDef = Content.FindClass(Warrior);
	if (!TestNotNull(TEXT("Warrior class"), ClassDef))
	{
		return false;
	}
	const FName Slot1 = ClassDef->BaseDeck[0];
	const FName Slot4 = ClassDef->BaseDeck[3];
	TArray<FSimOwnedCard> Owned;

	TestTrue(TEXT("A Common fits its own slot"), SimDeckBuild::CheckFit(Content, Warrior, Slot1, 1, Owned) == ESimSlotFit::Fits);
	TestTrue(TEXT("A Common doesn't fit another slot"), SimDeckBuild::CheckFit(Content, Warrior, Slot1, 2, Owned) == ESimSlotFit::WrongSlot);
	TestTrue(TEXT("A warrior card doesn't fit a rogue deck"), SimDeckBuild::CheckFit(Content, Rogue, Slot1, 1, Owned) == ESimSlotFit::WrongClass);
	TestTrue(TEXT("Unknown card"), SimDeckBuild::CheckFit(Content, Warrior, FName(TEXT("no_such_card")), 1, Owned) == ESimSlotFit::UnknownCard);

	// A Rare instance has to be owned.
	const FName Rare = SimCardGen::InstanceId(Slot1, 2, 14, 3071);
	TestTrue(TEXT("An unowned Rare is refused"), SimDeckBuild::CheckFit(Content, Warrior, Rare, 1, Owned) == ESimSlotFit::NotOwned);
	Owned.Add({ Rare, 0 });
	TestTrue(TEXT("An owned Rare fits its slot"), SimDeckBuild::CheckFit(Content, Warrior, Rare, 1, Owned) == ESimSlotFit::Fits);
	TestTrue(TEXT("An owned Rare still keeps to its slot"), SimDeckBuild::CheckFit(Content, Warrior, Rare, 2, Owned) == ESimSlotFit::WrongSlot);
	TestEqual(TEXT("A Rare's home slot is its Common's"), SimDeckBuild::HomeSlot(Content, Rare), 1);
	TestEqual(TEXT("A Rare's tier"), SimDeckBuild::CardTier(Content, Rare), 2);

	// A mutated copy fits the slot it mutated into (same band), not across bands.
	Owned.Add({ Slot1, 4 });
	TestTrue(TEXT("A mutated copy fits its new slot"), SimDeckBuild::CheckFit(Content, Warrior, Slot1, 4, Owned) == ESimSlotFit::Fits);
	TestTrue(TEXT("...and the Common still fits its own"), SimDeckBuild::CheckFit(Content, Warrior, Slot1, 1, Owned) == ESimSlotFit::Fits);
	Owned.Add({ Slot1, 20 });
	TestTrue(TEXT("A copy marked across bands is refused"), SimDeckBuild::CheckFit(Content, Warrior, Slot1, 20, Owned) == ESimSlotFit::WrongSlot);

	FSimDeckList Deck;
	Deck.Name = TEXT("Two Sunders");
	Deck.Subclass = FName(TEXT("guardian_warrior"));
	TestTrue(TEXT("Guardian default"), SimDeckBuild::DefaultSlots(Content, Deck.Subclass, Deck.Slots));
	Deck.Slots[3] = Slot1;
	TArray<FString> Problems;
	SimDeckBuild::Validate(Content, Deck, Owned, Problems);
	TestEqual(TEXT("A deck with the mutated copy is legal"), Problems.Num(), 0);
	Deck.Slots[4] = Slot4;
	SimDeckBuild::Validate(Content, Deck, Owned, Problems);
	TestEqual(TEXT("A card out of its slot is one problem"), Problems.Num(), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimDeckBuildApplyTest, "Adventuring.Sim.DeckBuild.ApplyToUnit", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimDeckBuildApplyTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	if (!DeckBuildLoadContent(*this, Content))
	{
		return false;
	}
	const FName Subclass(TEXT("berserker_warrior"));
	const FSimUnitTemplate* Template = Content.FindUnit(Subclass);
	if (!TestNotNull(TEXT("Berserker preset"), Template))
	{
		return false;
	}
	FSimDeckList Deck;
	Deck.Name = TEXT("Test");
	Deck.Subclass = Subclass;
	SimDeckBuild::DefaultSlots(Content, Subclass, Deck.Slots);

	// Slot 2 takes another of its Commons; slot 1 an owned Legendary, which a level 1 hero plays as its Common.
	const FName Other = DeckBuildOtherCard(Content, Template->Class, 2, Deck.Slots[1]);
	if (!TestFalse(TEXT("Slot 2 has an alternate"), Other.IsNone()))
	{
		return false;
	}
	const FName BaseSlot1 = SimDeckBuild::BaseCardId(Content, Deck.Slots[0]);
	const FName Legendary = SimCardGen::CardForTier(Content, BaseSlot1, 3, 15, 42);
	Deck.Slots[1] = Other;
	Deck.Slots[0] = Legendary;
	TArray<FSimOwnedCard> Owned;
	Owned.Add({ Legendary, 0 });

	FSimUnit Unit;
	TArray<FString> Errors;
	if (!TestTrue(TEXT("Berserker builds"), FSimUnitFactory::Build(Content, *Template, 1, Unit, Errors)))
	{
		return false;
	}
	TestTrue(TEXT("Deck applies cleanly"), SimDeckBuild::ApplyToUnit(Content, Deck, Owned, Unit, Errors));
	TestEqual(TEXT("No errors"), Errors.Num(), 0);
	TestTrue(TEXT("Slot 2 holds the chosen card"), Unit.Deck[1] == Other);
	TestEqual(TEXT("The Legendary is gated to Common at level 1"), SimDeckBuild::CardTier(Content, Unit.Deck[0]), SimFormulas::MaxCardTier(1));
	TestTrue(TEXT("...and is still the same card"), SimDeckBuild::BaseCardId(Content, Unit.Deck[0]) == BaseSlot1);

	FSimUnit High;
	if (TestTrue(TEXT("Level 12 Berserker builds"), FSimUnitFactory::Build(Content, *Template, 12, High, Errors)))
	{
		SimDeckBuild::ApplyToUnit(Content, Deck, Owned, High, Errors);
		TestTrue(TEXT("Level 12 plays it as Legendary"), High.Deck[0] == Legendary);
	}

	// A stale save (a card out of its slot) keeps the preset's card for that slot and says so.
	FSimUnit Stale;
	Errors.Reset();
	FSimUnitFactory::Build(Content, *Template, 1, Stale, Errors);
	const FName PresetSlot3 = Stale.Deck[2];
	Deck.Slots[2] = Other;
	TestFalse(TEXT("A bad slot is reported"), SimDeckBuild::ApplyToUnit(Content, Deck, Owned, Stale, Errors));
	TestEqual(TEXT("One error"), Errors.Num(), 1);
	TestTrue(TEXT("The bad slot keeps the preset's card"), Stale.Deck[2] == PresetSlot3);

	// Another class's hero is refused outright.
	FSimUnit Rogue;
	Errors.Reset();
	if (FSimUnitFactory::Build(Content, *Content.FindUnit(FName(TEXT("assassin_rogue"))), 0, Rogue, Errors))
	{
		const TArray<FName> Before = Rogue.Deck;
		TestFalse(TEXT("A warrior deck doesn't go on a rogue"), SimDeckBuild::ApplyToUnit(Content, Deck, Owned, Rogue, Errors));
		TestTrue(TEXT("The rogue's deck is untouched"), Rogue.Deck == Before);
	}
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
