// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimAttributes.h"
#include "SimCardDefs.h"
#include "SimCardGen.h"
#include "SimCombatTypes.h"
#include "SimFormulas.h"
#include "SimGeo.h"
#include "SimTypes.h"

struct FSimContent;
struct FSimUnitTemplate;

/** Numbers derived from attributes, level, class and gear when a unit is built. */
struct ADVENTURINGSIM_API FSimDerivedStats
{
	int32 MaxHP = 1;
	int32 Armor = 0;
	int32 Evasion = 10;
	int32 Accuracy = 0;
	/** Flat bonus added to weapon damage: the governing attribute modifier. */
	int32 DamageBonus = 0;
	/** Movement per turn in metres. */
	double Speed = 9.0;
	int32 InitiativeBonus = 0;
	/** Chance in percent that a hit roll crits (it hits too). */
	int32 CritChance = 5;
	int32 Proficiency = 2;
};

/** A status on a unit. Durations count the affected unit's own turns and tick down when its turn ends. */
struct ADVENTURINGSIM_API FSimStatusInstance
{
	ESimStatus Status = ESimStatus::Count;
	int32 Duration = 1;
	/** Who applied it. Taunted and Marked point at the taunter / marker. */
	int32 SourceId = INDEX_NONE;
	int32 Magnitude = 0;
	/**
	 * Hidden normally lasts until broken. A timed Hidden also wears off when Duration runs out
	 * (the Assassin's re-hide after a kill, tuning pass 13).
	 */
	bool bTimed = false;
	/** Atrophy (Mental Atrophy's Rare): leaps to the nearest enemy of its source within SimFormulas::AtrophySpreadRadius when the unit drops. */
	bool bSpreads = false;
	/** Atrophy (Brain Rot): the unit deals SimFormulas::BrainRotPercent less damage while it lasts. */
	bool bWeakens = false;
};

/** Foretell (Oracle): a heal card banked from hand, already paid for. The rules keep its heal so firing needs no content lookup. */
struct ADVENTURINGSIM_API FSimForetoldHeal
{
	FName CardId;
	/** The card's first Heal effect: its range, and whether it adds the governing modifier. */
	FSimRange Value;
	bool bAddModifier = true;
	/** How far from the Oracle it reaches in metres: the card's range, or its area's radius for a heal around the Oracle. */
	double Range = 0.0;
};

/** One combatant in a fight. Plain data; copied freely with FSimState. */
/** Echo (Phase A): a card that plays again at the start of its player's next turn, at Percent of its power. */
struct ADVENTURINGSIM_API FSimPendingEcho
{
	FName CardId;
	int32 TargetId = INDEX_NONE;
	FSimPos Tile;
	int32 Percent = 50;
};

struct ADVENTURINGSIM_API FSimUnit
{
	int32 Id = INDEX_NONE;
	FName TemplateId;
	FString Name;
	ESimTeam Team = ESimTeam::Enemy;

	bool bHero = false;
	FName Class;
	FName Race;
	ESimTier Tier = ESimTier::Standard;
	ESimSize Size = ESimSize::Medium;
	int32 Level = 1;

	/** Final scores, race bonuses included. */
	FSimAttributes Attributes;
	ESimAttribute GoverningAttribute = ESimAttribute::Might;

	FName MainHand;
	FName OffHand;
	/** The ranged loadout: a bow, crossbow or thrown weapon (SimCombatMath::RangedWeapon). */
	FName Ranged;
	/** Fights with the ranged loadout by default (the Marksman): SimCombatMath::PrimaryLoadout. */
	bool bPreferRanged = false;
	FName Armor;

	TArray<FName> Tags;
	/** Bit per ESimDamageKind, from the "Resist.<Kind>" and "Vulnerable.<Kind>" tags (SimCombatMath::TypedDamage). */
	uint8 ResistKinds = 0;
	uint8 VulnerableKinds = 0;

	FSimDerivedStats Stats;

	/** Where the unit stands: the centre of its footprint, in metres (gridless, Sam 2026-12-01). */
	FSimPos Position;
	/** Footprint radius in metres (SimGeo::RadiusForSize). Ranges are measured from this edge. */
	double Radius = 0.4;
	/**
	 * Facing: a unit vector at any angle, zero = none. Set toward the nearest enemy when combat starts, then
	 * turns along each step the unit walks and toward each unit it attacks (forced moves don't turn it).
	 * Exploit Opening counts attacks from behind as an opening (SimCombatMath::IsBehind).
	 */
	FSimPos Facing;
	int32 HP = 1;
	/** Temporary damage absorption from cards and basic actions. */
	int32 Guard = 0;
	/** The largest single Guard grant since Guard last reset: Guard from every source shares this cap (SimRules::GainGuard). */
	int32 GuardCap = 0;
	/** The round this unit last went down (0 = never). Redemption reaches a hero downed this round or last round. */
	int32 DownedRound = 0;
	/**
	 * Sorcerers (build step 6): the attribute their borrowed deck cards scale with, as written (Wits for the Wild
	 * Sorcerer's Magus cards, Spirit for the Godtouched's Cleric cards). Count = the governing attribute (everyone else).
	 * Sorcerer features (cantrips, surges, Tempt Fate) keep reading Luck. See SimCards (CardAttributeShift).
	 */
	ESimAttribute CardAttribute = ESimAttribute::Count;
	/** Godtouched: a Wild Surge also rolls the holy surge table (SimFormulas::HolySurgeRange). */
	bool bHolySurge = false;
	/** Divine Boost uses left this fight (Mender). Set when combat starts; leftovers boost the after-battle prayers. */
	int32 DivineBoostsLeft = 0;
	/** Warding Prayer uses left this fight (Oracle). Set when combat starts. */
	int32 WardingPrayersLeft = 0;
	/** Foretell (Oracle): heal cards banked from hand, paid for, waiting to fire before an ally would drop. */
	TArray<FSimForetoldHeal> Foretold;
	/** Armor on top of Stats.Armor until the start of this unit's next turn (no source since Iron Hide was cut in tuning pass 9). */
	int32 BonusArmor = 0;

	int32 GetArmor() const;

	/** Shield (Magus reaction): every hit on this unit is cut by this much until the start of its next turn. */
	int32 ShieldWard = 0;

	/** Evasion sets how far the unit's body slips from an incoming blow (SimDelivery::JinkMetres); there is no hit roll. */
	int32 GetEvasion() const { return Stats.Evasion; }

	/** Initiative total rolled at the start of combat. */
	int32 Initiative = 0;
	FSimTurnBudget Budget;

	// ---- Cards ----
	/** The deck list as built (card ids, singleton). */
	TArray<FName> Deck;
	TArray<FName> DrawPile;
	TArray<FName> Hand;
	TArray<FName> DiscardPile;

	/**
	 * The tier a card plays at (0 Common .. 3 Legendary): its rarity. A deck slot above Common holds the
	 * hand-written card for that tier or a generated instance (SimCardGen) with its own rolled values.
	 */
	int32 CardTier(const FSimCardDef& Card) const
	{
		return FMath::Max(0, SimFormulas::RarityTier(Card.Rarity));
	}

	// ---- Resource (Fury, Energy, ...) ----
	FName Resource;
	int32 ResourceCurrent = 0;
	int32 ResourceMax = 0;
	/** -1 = start each fight full. */
	int32 ResourceStart = 0;
	int32 ResourcePerTurn = 0;

	TArray<FSimStatusInstance> Statuses;

	/** Built-in reactions (class basics and path features). Opportunity attacks are implied by a melee weapon. */
	TArray<ESimReaction> Reactions;
	/** Class basic actions (card ids, "pool": "basic"): usable every turn without being in hand. */
	TArray<FName> BasicActions;

	ESimPath Path = ESimPath::None;
	/** Turns started this fight (Stunned turns included). 0 = hasn't acted yet, which gives an opening. */
	int32 TurnsTaken = 0;
	/** Cards drawn since this unit's last turn ended (Reckless Impulse plays these as bonus actions). */
	TArray<FName> FreshDraws;
	/** Resource gained on landing melee damage / on taking damage (Fury). */
	int32 ResourceOnMeleeHit = 0;
	int32 ResourceOnDamaged = 0;
	/**
	 * Faith: gained when this unit or an ally within SimFormulas::FaithAllyRange takes damage (at most
	 * FaithAllyDamagedPerRound times a round), and when one of its cards heals or Guards an ally (once per card).
	 */
	int32 ResourceOnAllyDamaged = 0;
	int32 ResourceOnSupport = 0;
	/** Per-round counters, reset as each round begins: ally-damage Faith gains, and Binding Weave draws. */
	int32 AllyDamageGainsThisRound = 0;
	int32 WeaveGainsThisRound = 0;
	/** Tempt Fate (the Sorcerer's once-a-fight reroll) has been used this fight. */
	bool bTemptFateUsed = false;
	/** Forewarn (Oracle): this round's omens, d20 results banked to swap into attack rolls. Cleared as each round begins. */
	TArray<int32> Omens;
	/** Sleight (Trickster): cards taken from enemies. In hand like any card, cost nothing, and leave the fight once played. */
	TArray<FName> StolenCards;
	/**
	 * Enemy cards this unit took or spoiled this fight: stolen (Filch, Pilfering Strike, any StealCard) or a planned card
	 * broken and locked (Sabotage, Sleight's opening hits). Rob Blind and Sleight scale with it, whoever did the taking.
	 */
	int32 StealsThisFight = 0;
	/** Sleight / Sabotage: a card this unit can't play for the rest of the round (its broken intent). */
	FName LockedCardId;
	/**
	 * An illusion (the Trickster's Decoy Double): never takes a turn, can't be targeted by allies' cards or helped
	 * by their reactions, and doesn't count as a living party member. Fades when IllusionRoundsLeft runs out.
	 */
	bool bIllusion = false;
	int32 IllusionOwnerId = INDEX_NONE;
	int32 IllusionRoundsLeft = 0;
	/** The illusion already survived a killing blow on 1 HP (it does once). */
	bool bIllusionHeldOn = false;
	/** A summoned body (Phase A: a totem, a turret, a spectral ally; an illusion that is no double). None for the rest. */
	FName SummonKind;
	/** Echo (Phase A): cards to play again at the start of this unit's next turn. */
	TArray<FSimPendingEcho> Echoes;

	bool IsAlive() const { return HP > 0; }
	bool IsBloodied() const { return HP * 2 <= Stats.MaxHP; }

	const FSimStatusInstance* FindStatus(ESimStatus Status) const
	{
		return Statuses.FindByPredicate([Status](const FSimStatusInstance& Instance) { return Instance.Status == Status; });
	}
	bool HasStatus(ESimStatus Status) const { return FindStatus(Status) != nullptr; }
	bool HasReaction(ESimReaction Reaction) const { return Reactions.Contains(Reaction); }
	/** Free to react right now: alive, not Stunned, reaction unused this round. */
	bool CanReact() const { return IsAlive() && !Budget.bReactionUsed && !LosesTurns(); }
	/** Stunned, Asleep or Polymorphed: skips its turns and can't react. */
	bool LosesTurns() const { return HasStatus(ESimStatus::Stunned) || HasStatus(ESimStatus::Asleep) || HasStatus(ESimStatus::Polymorphed); }
};

/** The Godtouched Sorcerer (tag Archetype.Godtouched): Cleric pool, Sudden Grace, holy surges. */
ADVENTURINGSIM_API bool SimUnitIsGodtouched(const FSimUnitTemplate& Template);

/** Builds runtime units from templates, applying race, class, gear and the formulas in SimFormulas. */
struct ADVENTURINGSIM_API FSimUnitFactory
{
	/**
	 * @param LevelOverride  Use this level instead of the template's (0 or less = keep the template's).
	 * @return false with messages in OutErrors if the template references unknown content.
	 */
	static bool Build(const FSimContent& Content, const FSimUnitTemplate& Template, int32 LevelOverride,
		FSimUnit& OutUnit, TArray<FString>& OutErrors);

	/**
	 * Puts the deck card in SlotCardId's slot at Tier (0-3), gated by the hero's level: the hand-written card for
	 * that tier if there is one (VariantOf), else a generated instance (SimCardGen) at Quality and Seed. Returns
	 * the card id now in the slot, or None if the card isn't in the deck.
	 */
	static FName SetCardTier(const FSimContent& Content, FSimUnit& Unit, FName SlotCardId, int32 Tier,
		int32 Quality = SimCardGen::QualityStep, int32 Seed = 0);
	/**
	 * Arcane Birthright (Sorcerer, Sam 2026-12-03): puts the deck's distinct cards at the fixed rarities for the unit's
	 * level (SimFormulas::ArcaneBirthrightBudget), at random by Seed, past the level gate. A draft of 25 gets the counts
	 * exactly; a bigger open pool (a fight outside the campaign) gets them in proportion. Every copy of a card gets the
	 * same tier; a card already tiered goes back to its Common first, so a fresh draft rerolls.
	 */
	static void ApplyArcaneBirthright(FSimUnit& Unit, uint64 Seed);
	/** SetCardTier by deck position (slot number - 1), for decks holding two copies of a card (slot mutations). */
	static FName SetSlotTier(const FSimContent& Content, FSimUnit& Unit, int32 Index, int32 Tier,
		int32 Quality = SimCardGen::QualityStep, int32 Seed = 0);

	/**
	 * The creation roll (design doc, Deck system): one drop roll (SimCardGen::RollDrop: tier and quality d20 + Luck,
	 * a rider seed) for each numbered deck card, upgrading it when the tier beats its current one. A drop can
	 * also mutate (SimFormulas::DropMutationPercent): the slot takes a Common from another slot in its band.
	 * Seed it per hero.
	 */
	static void RollDeckTiers(const FSimContent& Content, FSimUnit& Unit, struct FSimRng& Rng);

	/**
	 * The full creation roll: first each slot may roll a different card from its class pool (an alternate with
	 * the same number the hero can use, at SimFormulas::DeckRollKeepWeight to 1 each for keeping the
	 * subclass's card), then RollDeckTiers. Mutated slots keep their card. Seed it per hero.
	 */
	static void RollStartingDeck(const FSimContent& Content, FSimUnit& Unit, struct FSimRng& Rng);

	/**
	 * Test decks at a rarity level (the rarity test matrix, Sam 2026-12-03). Every numbered deck card is set to a tier
	 * drawn by Profile, then gated by the hero's level (SetSlotTier), with a quality roll and a seed from Rng:
	 *   common     all Common
	 *   uncommon   Uncommon-heavy: 3 in 4 Uncommon, the rest Common
	 *   rare       half Rare, half Uncommon (Rares need level 5)
	 *   legendary  1 in 4 Legendary, half Rare, 1 in 4 Uncommon (Legendaries need level 11)
	 * The Sorcerers keep their Arcane Birthright draft (it is their rarity rule). False for an unknown profile.
	 */
	static bool ApplyDeckProfile(const FSimContent& Content, FSimUnit& Unit, FName Profile, struct FSimRng& Rng);
};
