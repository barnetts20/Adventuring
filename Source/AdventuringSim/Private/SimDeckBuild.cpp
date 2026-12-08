// Adventuring - headless rules core.

#include "SimDeckBuild.h"
#include "SimCardGen.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimUnit.h"

bool SimDeckBuild::HasDeck(const FSimContent& Content, const FSimUnitTemplate& Template)
{
	if (!Template.IsHero() || Template.Path == ESimPath::WildMagic)
	{
		return false;
	}
	const FSimClassDef* ClassDef = Content.FindClass(Template.Class);
	return ClassDef && ClassDef->BaseDeck.Num() == SimFormulas::DeckSlots;
}

void SimDeckBuild::ListSubclasses(const FSimContent& Content, TArray<FName>& OutSubclasses)
{
	OutSubclasses.Reset();
	for (const TPair<FName, FSimUnitTemplate>& Pair : Content.Units)
	{
		if (HasDeck(Content, Pair.Value))
		{
			OutSubclasses.Add(Pair.Key);
		}
	}
	OutSubclasses.Sort([&Content](const FName& A, const FName& B)
	{
		const FName ClassA = Content.FindUnit(A)->Class;
		const FName ClassB = Content.FindUnit(B)->Class;
		if (ClassA != ClassB)
		{
			return ClassA.LexicalLess(ClassB);
		}
		return A.LexicalLess(B);
	});
}

FName SimDeckBuild::ClassOf(const FSimContent& Content, FName Subclass)
{
	const FSimUnitTemplate* Template = Content.FindUnit(Subclass);
	return Template ? Template->Class : NAME_None;
}

bool SimDeckBuild::DefaultSlots(const FSimContent& Content, FName Subclass, TArray<FName>& OutSlots)
{
	OutSlots.Reset();
	const FSimUnitTemplate* Template = Content.FindUnit(Subclass);
	if (!Template || !HasDeck(Content, *Template))
	{
		return false;
	}
	OutSlots = Content.FindClass(Template->Class)->BaseDeck;
	for (const FName Entry : Template->DeckSwaps)
	{
		// "card" goes to its own number's slot; "card@N" is a slot mutation into slot N (same rules as FSimUnitFactory::Build).
		FName SwapId;
		int32 MutatedSlot = 0;
		if (!SimDeck::ParseSwap(Entry, SwapId, MutatedSlot))
		{
			continue;
		}
		const int32 Slot = MutatedSlot > 0 ? MutatedSlot : HomeSlot(Content, SwapId);
		if (OutSlots.IsValidIndex(Slot - 1))
		{
			OutSlots[Slot - 1] = SwapId;
		}
	}
	return true;
}

FName SimDeckBuild::BaseCardId(const FSimContent& Content, FName CardId)
{
	const FSimCardDef* Card = Content.FindCard(CardId);
	if (!Card)
	{
		return NAME_None;
	}
	return Card->VariantOf.IsNone() ? Card->Id : Card->VariantOf;
}

int32 SimDeckBuild::CardTier(const FSimContent& Content, FName CardId)
{
	const FSimCardDef* Card = Content.FindCard(CardId);
	return Card ? FMath::Max(0, SimFormulas::RarityTier(Card->Rarity)) : -1;
}

int32 SimDeckBuild::HomeSlot(const FSimContent& Content, FName CardId)
{
	const FSimCardDef* Card = Content.FindCard(BaseCardId(Content, CardId));
	return Card ? Card->Number : 0;
}

ESimWeaponTags SimDeckBuild::GearTags(const FSimContent& Content, const FSimUnitTemplate& Template)
{
	ESimWeaponTags Gear = ESimWeaponTags::None;
	if (const FSimWeaponDef* MainHand = Content.FindWeapon(Template.MainHand)) { Gear |= MainHand->Tags; }
	if (const FSimWeaponDef* OffHand = Content.FindWeapon(Template.OffHand))   { Gear |= OffHand->Tags; }
	if (const FSimWeaponDef* Ranged = Content.FindWeapon(Template.Ranged))     { Gear |= Ranged->Tags; }
	return Gear;
}

ESimWeaponTags SimDeckBuild::MissingGear(const FSimCardDef& Card, ESimWeaponTags Gear)
{
	// "requires" is any-of: one matching tag on either hand is enough.
	if (Card.RequiresWeapon == ESimWeaponTags::None || EnumHasAnyFlags(Gear, Card.RequiresWeapon))
	{
		return ESimWeaponTags::None;
	}
	return Card.RequiresWeapon;
}

bool SimDeckBuild::InClassPool(const FSimCardDef& Card, FName Class)
{
	return Card.Pool == Class || Card.Pool == GenericPool();
}

ESimSlotFit SimDeckBuild::CheckFit(const FSimContent& Content, FName Class, FName CardId, int32 Slot, const TArray<FSimOwnedCard>& Owned)
{
	const FSimCardDef* Card = Content.FindCard(CardId);
	if (!Card)
	{
		return ESimSlotFit::UnknownCard;
	}
	const int32 Home = HomeSlot(Content, CardId);
	if (Home < 1 || Home > SimFormulas::DeckSlots)
	{
		return ESimSlotFit::NotADeckCard;
	}
	if (!InClassPool(*Card, Class))
	{
		return ESimSlotFit::WrongClass;
	}
	const bool bCommon = CardTier(Content, CardId) == 0;
	if (bCommon && Slot == Home)
	{
		return ESimSlotFit::Fits; // every Common of the class is always available
	}
	bool bOwnedAnywhere = false;
	for (const FSimOwnedCard& Copy : Owned)
	{
		if (Copy.CardId != CardId)
		{
			continue;
		}
		bOwnedAnywhere = true;
		const int32 CopySlot = Copy.Slot > 0 ? Copy.Slot : Home;
		if (CopySlot == Slot && SimFormulas::SlotBand(CopySlot) == SimFormulas::SlotBand(Home))
		{
			return ESimSlotFit::Fits;
		}
	}
	if (!bCommon && !bOwnedAnywhere)
	{
		return ESimSlotFit::NotOwned;
	}
	return ESimSlotFit::WrongSlot;
}

const TCHAR* SimDeckBuild::FitText(ESimSlotFit Fit)
{
	switch (Fit)
	{
	case ESimSlotFit::Fits:         return TEXT("fits");
	case ESimSlotFit::UnknownCard:  return TEXT("unknown card");
	case ESimSlotFit::NotADeckCard: return TEXT("not a deck card");
	case ESimSlotFit::WrongClass:   return TEXT("another class's card");
	case ESimSlotFit::WrongSlot:    return TEXT("belongs in another slot");
	case ESimSlotFit::NotOwned:     return TEXT("not owned");
	}
	return TEXT("?");
}

void SimDeckBuild::Validate(const FSimContent& Content, const FSimDeckList& Deck, const TArray<FSimOwnedCard>& Owned, TArray<FString>& OutProblems)
{
	OutProblems.Reset();
	const FSimUnitTemplate* Template = Content.FindUnit(Deck.Subclass);
	if (!Template || !HasDeck(Content, *Template))
	{
		OutProblems.Add(FString::Printf(TEXT("'%s' is not a subclass with a deck"), *Deck.Subclass.ToString()));
		return;
	}
	if (Deck.Slots.Num() != SimFormulas::DeckSlots)
	{
		OutProblems.Add(FString::Printf(TEXT("has %d slots, needs %d"), Deck.Slots.Num(), SimFormulas::DeckSlots));
	}
	for (int32 Index = 0; Index < Deck.Slots.Num(); ++Index)
	{
		const ESimSlotFit Fit = CheckFit(Content, Template->Class, Deck.Slots[Index], Index + 1, Owned);
		if (Fit != ESimSlotFit::Fits)
		{
			OutProblems.Add(FString::Printf(TEXT("Slot %d: '%s' %s"), Index + 1, *Deck.Slots[Index].ToString(), FitText(Fit)));
		}
	}
}

bool SimDeckBuild::ApplyToUnit(const FSimContent& Content, const FSimDeckList& Deck, const TArray<FSimOwnedCard>& Owned,
	FSimUnit& Unit, TArray<FString>& OutErrors)
{
	const FName Class = ClassOf(Content, Deck.Subclass);
	if (Class.IsNone() || Class != Unit.Class)
	{
		OutErrors.Add(FString::Printf(TEXT("%s: deck '%s' is for another class"), *Unit.Name, *Deck.Name));
		return false;
	}
	bool bClean = true;
	TArray<FName> NewDeck;
	NewDeck.Reserve(SimFormulas::DeckSlots);
	for (int32 Index = 0; Index < SimFormulas::DeckSlots; ++Index)
	{
		const FName CardId = Deck.Slots.IsValidIndex(Index) ? Deck.Slots[Index] : NAME_None;
		const ESimSlotFit Fit = CheckFit(Content, Class, CardId, Index + 1, Owned);
		if (Fit == ESimSlotFit::Fits)
		{
			NewDeck.Add(CardId);
			continue;
		}
		bClean = false;
		OutErrors.Add(FString::Printf(TEXT("%s: deck '%s' slot %d '%s' %s; kept the preset's card"),
			*Unit.Name, *Deck.Name, Index + 1, *CardId.ToString(), FitText(Fit)));
		if (Unit.Deck.IsValidIndex(Index))
		{
			NewDeck.Add(Unit.Deck[Index]);
		}
	}
	if (NewDeck.Num() != SimFormulas::DeckSlots)
	{
		return false; // the preset's own deck was short too: leave it alone
	}
	Unit.Deck = MoveTemp(NewDeck);

	// Level gate: a card owned above the unlocked tier plays at the best unlocked one, keeping its quality and seed.
	const int32 MaxTier = SimFormulas::MaxCardTier(Unit.Level);
	for (int32 Index = 0; Index < Unit.Deck.Num(); ++Index)
	{
		const int32 Tier = CardTier(Content, Unit.Deck[Index]);
		if (Tier > MaxTier)
		{
			FName BaseId;
			int32 ParsedTier = 0;
			int32 Quality = SimCardGen::QualityStep;
			int32 Seed = 0;
			SimCardGen::ParseInstanceId(Unit.Deck[Index], BaseId, ParsedTier, Quality, Seed);
			FSimUnitFactory::SetSlotTier(Content, Unit, Index, MaxTier, Quality, Seed);
		}
	}
	return bClean;
}

const TCHAR* SimDeckBuild::BandName(int32 Slot)
{
	switch (SimFormulas::SlotBand(Slot))
	{
	case 0: return TEXT("Offense");
	case 1: return TEXT("Mobility");
	case 2: return TEXT("Control");
	case 3: return TEXT("Defense");
	case 4: return TEXT("Utility");
	default: return TEXT("");
	}
}
