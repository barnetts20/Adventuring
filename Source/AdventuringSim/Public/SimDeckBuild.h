// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimTypes.h"

struct FSimCardDef;
struct FSimContent;
struct FSimUnit;
struct FSimUnitTemplate;

/**
 * Deck building rules (design doc, Deck system), shared by the deck manager screen and anything that builds a
 * hero's deck from a saved list. Plain data and checks; no UObjects, so the harness can test them.
 *
 *   A deck belongs to one subclass (a hero preset such as guardian_warrior) and draws from its class's pool.
 *   It always has SimFormulas::DeckSlots slots, numbered 1 to 25, one card each. A card fits only the slot of
 *   its own number, unless the player owns a copy that mutated into another slot of the same role band
 *   (FSimOwnedCard::Slot), which is how a deck holds two similar cards or two copies of one.
 *   Every Common of the class pool is always available. Anything above Common (hand-written tiers and generated
 *   instances, "base~tier.quality.seed") must be owned.
 *   A card owned above the hero's unlocked tier still goes in the deck and plays at the best unlocked tier.
 *
 * Multiclassing (off-class cards costing slots) isn't in yet: off-class cards are refused.
 */

/** A saved deck list. Slots[0] is slot 1. Card ids may be generated instance ids. */
struct ADVENTURINGSIM_API FSimDeckList
{
	FString Name;
	/** The hero preset (unit template id) the deck is for, e.g. guardian_warrior. */
	FName Subclass;
	TArray<FName> Slots;
};

/**
 * One owned card of the player's collection: a hand-written tier or a generated instance (its id carries tier,
 * quality and rider seed), or any card that mutated. Slot 0 means the card's own number.
 */
struct ADVENTURINGSIM_API FSimOwnedCard
{
	FName CardId;
	int32 Slot = 0;
};

/** Why a card can't go in a slot. */
enum class ESimSlotFit : uint8
{
	Fits,
	/** No such card. */
	UnknownCard,
	/** Not a numbered deck card (monster, basic, path). */
	NotADeckCard,
	/** From another class's pool. */
	WrongClass,
	/** Its number is another slot, and no owned copy mutated into this one. */
	WrongSlot,
	/** Above Common and not owned. */
	NotOwned,
};

namespace SimDeckBuild
{
	/** The generic card pool ("pool": "generic"): cards any class can build into its deck. None are authored yet. */
	inline const FName GenericPool() { return FName(TEXT("generic")); }
	/** A card a deck of this class can hold: from the class's own pool or the generic one. */
	ADVENTURINGSIM_API bool InClassPool(const FSimCardDef& Card, FName Class);
	/** A hero preset whose class has a numbered base deck (the Sorcerer draws from its whole pool and has none). */
	ADVENTURINGSIM_API bool HasDeck(const FSimContent& Content, const FSimUnitTemplate& Template);
	/** Every hero preset with a deck, by class then id. */
	ADVENTURINGSIM_API void ListSubclasses(const FSimContent& Content, TArray<FName>& OutSubclasses);
	/** The subclass's class id, or None. */
	ADVENTURINGSIM_API FName ClassOf(const FSimContent& Content, FName Subclass);

	/** The subclass's default deck: the class base deck with its deckSwaps in place (slot mutations included). */
	ADVENTURINGSIM_API bool DefaultSlots(const FSimContent& Content, FName Subclass, TArray<FName>& OutSlots);

	/** The Common a card is a tier of (itself for a Common). None if unknown. */
	ADVENTURINGSIM_API FName BaseCardId(const FSimContent& Content, FName CardId);
	/** 0 Common to 3 Legendary; -1 if unknown. */
	ADVENTURINGSIM_API int32 CardTier(const FSimContent& Content, FName CardId);
	/** The slot number printed on the card (its Common's), 0 if none. */
	ADVENTURINGSIM_API int32 HomeSlot(const FSimContent& Content, FName CardId);

	/** Weapon tags of the preset's gear, main and off hand. */
	ADVENTURINGSIM_API ESimWeaponTags GearTags(const FSimContent& Content, const FSimUnitTemplate& Template);
	/** The weapon tags the card needs that Gear lacks (None when it can be played). */
	ADVENTURINGSIM_API ESimWeaponTags MissingGear(const FSimCardDef& Card, ESimWeaponTags Gear);

	/** Can CardId go in Slot (1-based) of a Class deck, given what the player owns? */
	ADVENTURINGSIM_API ESimSlotFit CheckFit(const FSimContent& Content, FName Class, FName CardId, int32 Slot,
		const TArray<FSimOwnedCard>& Owned);
	ADVENTURINGSIM_API const TCHAR* FitText(ESimSlotFit Fit);

	/** Every problem with the deck, as text ("Slot 4: Sunder is slot 1's card"). Empty when it is legal. */
	ADVENTURINGSIM_API void Validate(const FSimContent& Content, const FSimDeckList& Deck, const TArray<FSimOwnedCard>& Owned,
		TArray<FString>& OutProblems);

	/**
	 * Puts the deck on a built hero: its 25 cards in slot order, each above the hero's unlocked tier gated down to
	 * the best unlocked one (FSimUnitFactory::SetSlotTier). The hero must be of the deck's class. Slots that fail
	 * CheckFit keep the hero's current card and add an error, so a stale save never breaks a fight.
	 */
	ADVENTURINGSIM_API bool ApplyToUnit(const FSimContent& Content, const FSimDeckList& Deck, const TArray<FSimOwnedCard>& Owned,
		FSimUnit& Unit, TArray<FString>& OutErrors);

	/** Role band names for slot headers: Offense, Mobility, Control, Defense, Utility. */
	ADVENTURINGSIM_API const TCHAR* BandName(int32 Slot);
}
