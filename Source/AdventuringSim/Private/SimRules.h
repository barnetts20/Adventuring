// Adventuring - headless rules core.
// Internal: state-changing rule operations shared by the turn loop (SimCombat) and card resolution (SimCards).

#pragma once

#include "CoreMinimal.h"
#include "SimCardDefs.h"
#include "SimCombatTypes.h"
#include "SimRange.h"

struct FSimContent;
struct FSimState;
struct FSimUnit;

/** Changes on top of a unit's basic weapon attack. Defaults = Strike / Stab. */
struct FSimAttackMods
{
	/** Multiples of the weapon's damage ([W]). */
	double Weapon = 1.0;
	/** Rolled on top of the weapon. */
	FSimRange Extra;
	int32 Accuracy = 0;
	int32 Piercing = 0;
	bool bAddDamageBonus = true;
	bool bHalfDamage = false;
	/** Damage scaled to this percent after everything else (Chain Lightning falloff). */
	int32 DamagePercent = 100;
	/** The extra range adds the damage bonus too, on top of bAddDamageBonus (Backstab). */
	bool bExtraAddsDamageBonus = false;
	/** Twist of Fate (Oracle): when the attacker banks an omen higher than the d20, the best omen replaces it (and is spent). */
	bool bUseOmen = false;
	/** Exploit Opening sneak dice: this many d6 on top, doubled on a crit, never adding the modifier. */
	int32 SneakD6 = 0;
	/** Righteous Smite: this many d8 Holy on top, doubled on a crit, never adding the modifier. */
	int32 SmiteD8 = 0;
	/**
	 * A spell attack (the card has the "Spell" tag): never melee, whatever the caster holds, so no Parry,
	 * Fury, Exploit Opening or Righteous Smite; it can be in cover and takes the ranged-while-engaged penalty.
	 */
	bool bSpell = false;
	/**
	 * A thrown attack (a "Ranged" card that isn't a spell, from someone without a ranged weapon: Javelin, Throwing Knife,
	 * Hurl Weapon): it flies as a throw (traced like a shot, aim error SimFormulas::ThrownSpread), not a swing, and it
	 * isn't a melee blow (no Parry, Fury, sneak damage or Smite).
	 */
	bool bThrown = false;
	/** What the hit counts as for resistances (the card's tags; Righteous Smite dice are always Holy). */
	ESimDamageKind Kind = ESimDamageKind::Weapon;
	/**
	 * Collision combat: the blow already connected (a blast, a pellet, a chain's jump, an area): no swing or shot is
	 * traced, it lands on the target.
	 */
	bool bContact = false;
	/**
	 * Forewarn chose this blow out of several: its crit roll (1-100) and the seed of its damage roll, carried to whoever
	 * the chosen blow struck. 0: roll as usual.
	 */
	int32 ForcedCritRoll = 0;
	uint64 ForcedDamageSeed = 0;
	/** Deck rework: the blow skips Guard (Armor still applies). */
	bool bIgnoreGuard = false;
	/** Deck rework: the blow is a critical hit (Deadeye past its range). */
	bool bForceCrit = false;
	/** Deck rework: a weapon shot's aim error times this (Precise Shot, Power Shot). */
	double SpreadScale = 1.0;
	/** Deck rework: a weapon shot that cover doesn't stop. */
	bool bIgnoreCover = false;
	/** Which weapon loadout makes the blow (Primary: the attacker's usual one). Swings are Melee, shots and throws Ranged. */
	ESimLoadout Loadout = ESimLoadout::Primary;

	/** A weapon attack for the combos (Exposed): not a spell, and its damage counts as Weapon. */
	bool IsWeaponAttack() const { return !bSpell && Kind == ESimDamageKind::Weapon; }
};

struct FSimAttackOutcome
{
	/** The unit the swing or shot actually struck: the target, someone in the way, or INDEX_NONE for a clean miss. */
	int32 StruckId = INDEX_NONE;
	bool bRolled = false;
	bool bHit = false;
	bool bCrit = false;
	int32 Roll = 0;
	int32 HPLost = 0;
	bool bDowned = false;
	/** A killing blow's damage past what dropped it (Phase A, overkill). */
	int32 Overkill = 0;
};

namespace SimRules
{
	FSimEvent MakeEvent(const FSimState& State, ESimEventType Type, int32 SourceId = INDEX_NONE, int32 TargetId = INDEX_NONE);

	/**
	 * Opens a reaction window. Returns the chosen option index, or INDEX_NONE for "pass".
	 * If the command carries no answer for this window yet, sets State.bAwaitingDecision
	 * and State.OpenDecision and returns INDEX_NONE: every caller must then stop and
	 * return straight away (SimCombat::ApplyCommandEx rolls the command back).
	 */
	int32 AskReaction(FSimState& State, const FSimDecision& Decision);

	/** Ends the fight when a side has no one standing. Returns true if it is over. */
	bool CheckCombatOver(FSimState& State, TArray<FSimEvent>& OutEvents);

	/** Attack total bonus against Target, with engagement, Marked and Hidden applied. */
	int32 AttackAccuracy(const FSimState& State, const FSimContent& Content, const FSimUnit& Attacker, const FSimUnit& Target, const FSimAttackMods& Mods);

	/**
	 * Rolls one weapon attack and applies its damage. Breaks the attacker's Hidden.
	 * Reaction windows: Dodge and Shield before the roll; Parry, Protective Instinct, Intercept and Warding
	 * Prayer after a hit; Answered Prayer when the hit leaves an ally newly bloodied.
	 * Check State.bAwaitingDecision after calling.
	 */
	FSimAttackOutcome ResolveAttack(FSimState& State, const FSimContent& Content, int32 AttackerId, int32 TargetId,
		const FSimAttackMods& Mods, TArray<FSimEvent>& OutEvents);

	/**
	 * Applies damage that has already been rolled. Armor (less Piercing) applies unless bDirect, which also skips Guard.
	 * Returns the damage that landed (HP lost plus Guard absorbed). Grants the target's on-damaged resource (Fury)
	 * and its allies' on-ally-damaged resource (Faith: within SimFormulas::FaithAllyRange, capped a round).
	 */
	int32 DealDamage(FSimState& State, int32 SourceId, int32 TargetId, int32 Raw, int32 Piercing, bool bDirect, bool bCrit, TArray<FSimEvent>& OutEvents,
		bool bIgnoreGuard = false);

	/**
	 * Heals up to max HP. Redemption: a downed hero the source can redeem (CanRedeem) comes back on the healed HP,
	 * on its tile or the nearest free one (a PathTriggered "Redemption" event).
	 */
	void Heal(FSimState& State, int32 SourceId, int32 TargetId, int32 Amount, TArray<FSimEvent>& OutEvents);
	/** Redemption (Mender): Healer can bring Target back, a hero of its side downed this round or last round. */
	bool CanRedeem(const FSimState& State, const FSimUnit& Healer, const FSimUnit& Target);
	/**
	 * Foretell (Oracle): TargetId is about to take a blow that would drop it. The first Oracle of its side with a banked
	 * heal in reach fires it at the target (dice + governing modifier + Luck modifier), no reaction spent. DealDamage calls it.
	 */
	bool TryForetell(FSimState& State, int32 TargetId, TArray<FSimEvent>& OutEvents);
	/** GiverId (optional) is who granted it: the GuardGained event's TargetId, for stats. Its SourceId is the unit guarded. */
	void GainGuard(FSimState& State, int32 UnitId, int32 Amount, TArray<FSimEvent>& OutEvents, int32 GiverId = INDEX_NONE);

	/** Adds a status, or refreshes it (longer duration, new source) if already present. */
	/** Asleep and Polymorphed: Bosses are immune, Elites capped at 1 turn. Sapped with a magnitude drains that much resource. */
	void ApplyStatus(FSimState& State, int32 TargetId, ESimStatus Status, int32 Duration, int32 SourceId, int32 Magnitude, TArray<FSimEvent>& OutEvents);
	void RemoveStatus(FSimState& State, int32 TargetId, ESimStatus Status, TArray<FSimEvent>& OutEvents);
	/** End of the unit's turn: every status loses a turn; expired ones are removed. */
	void TickStatuses(FSimState& State, int32 UnitId, TArray<FSimEvent>& OutEvents);

	/** Shuffles the deck into a fresh draw pile and clears hand and discard. */
	void ResetDeck(FSimState& State, int32 UnitId);
	/** Draws Count cards, reshuffling the discard pile when the draw pile runs out. Full hand: the card is burned. */
	void DrawCards(FSimState& State, int32 UnitId, int32 Count, TArray<FSimEvent>& OutEvents);

	/** Adds Delta to the unit's resource, clamped to [0, max]. */
	void ChangeResource(FSimState& State, int32 UnitId, int32 Delta, TArray<FSimEvent>& OutEvents);

	/**
	 * Walks the unit along Path (waypoints in metres), in short steps (SimRules::MoveStep) so reach and range are
	 * checked as it goes. Leaving a melee enemy's reach offers it an opportunity attack when bProvoke; entering an
	 * enemy's range offers Overwatch.
	 * bSpendMovement takes the cost from the turn's movement. The path must already be
	 * validated. Stops early if the unit goes down. Check State.bAwaitingDecision after calling.
	 */
	void MoveAlongPath(FSimState& State, const FSimContent& Content, int32 MoverId, const TArray<FSimPos>& Path,
		bool bSpendMovement, bool bProvoke, TArray<FSimEvent>& OutEvents);

	/** Longest single step MoveAlongPath takes, in metres. */
	inline constexpr double MoveStep = 0.5;

	/** Places the unit at a point without walking (jumps, pushes, pulls). Emits ForcedMove. */
	void PlaceUnit(FSimState& State, int32 SourceId, int32 UnitId, const FSimPos& To, TArray<FSimEvent>& OutEvents);

	/**
	 * Sleight / Sabotage: breaks Target's pending intent (it is Abandoned). A planned card is locked: the unit can't
	 * play it for the rest of the round (FSimUnit::LockedCardId). Either way the unit is Dazzled for
	 * SimFormulas::SleightDazzleTurns, one more on a boss so it covers both its turns. False if it had no pending intent.
	 */
	bool BreakIntent(FSimState& State, int32 TargetId, int32 SourceId, TArray<FSimEvent>& OutEvents);

	/**
	 * Filch / Pilfering Strike: a random card from Victim's hand goes to Thief's hand as a stolen card (FSimUnit::StolenCards:
	 * it costs nothing and leaves the fight once played), or to Victim's discard pile if Thief's hand is full. Taking the
	 * card a pending intent planned to play breaks that intent. False if Victim's hand was empty.
	 */
	bool StealCard(FSimState& State, int32 ThiefId, int32 VictimId, TArray<FSimEvent>& OutEvents);

	/**
	 * Decoy Double (Trickster): an illusory copy of Owner appears on the free spot next to it with the most enemies
	 * within Radius (FindIllusionSpot). It has HP hit points, Owner's defenses plus SimFormulas::IllusionEvasionBonus
	 * Evasion, no cards, reactions or turns, and fades after Rounds rounds (FSimUnit::bIllusion). The first blow that would
	 * destroy it leaves it on 1 HP instead (a PathTriggered "DecoyHolds" event). Every enemy within
	 * Radius of it is Taunted by it for 1 turn (a boss 2). A new double replaces the old one. Returns its id, or
	 * INDEX_NONE if there is no free spot.
	 */
	int32 SummonIllusion(FSimState& State, int32 OwnerId, int32 HP, int32 Rounds, double Radius, TArray<FSimEvent>& OutEvents);
	/** The spot SummonIllusion would use (a free one a step from the owner), and how many enemies (a boss counts 2) its taunt would reach. */
	bool FindIllusionSpot(const FSimState& State, const FSimUnit& Owner, double Radius, FSimPos& OutTile, int32& OutEnemies);
	/** An illusion's time is up (or its caster fell): it vanishes (HP 0, a UnitSummoned event with Value 0). */
	void FadeIllusion(FSimState& State, int32 IllusionId, TArray<FSimEvent>& OutEvents);

	/** Forewarn: rolls Count percentile omens into the unit's omens, up to SimFormulas::OmenMax. A PathTriggered event per omen. */
	void GainOmens(FSimState& State, int32 UnitId, int32 Count, TArray<FSimEvent>& OutEvents);

	/**
	 * Lays a circle of Type, Radius metres round Center, for Duration rounds: a difficult patch, or a pillar (Wall) or ring
	 * of rubble (LowWall) that shrinks to keep clear of every body so nobody is walled in.
	 */
	void CreateTerrain(FSimState& State, int32 SourceId, const FSimPos& Center, double Radius, ESimTerrain Type, int32 Duration, TArray<FSimEvent>& OutEvents);
	/** Restores terrain whose time is up (start of round). */
	void ExpireTerrain(FSimState& State, TArray<FSimEvent>& OutEvents);

	// ---- Phase A mechanics (Sam, 2026-12-03) ----

	/** Lays a lingering zone (CreateZone, a summon's aura); its Terrain, if any, goes down for its rounds too. Returns the zone id. */
	int32 CreateZone(FSimState& State, int32 OwnerId, FName CardId, const FSimPos& Center, int32 AnchorId, const FSimZoneSpec& Spec,
		ESimDamageKind Kind, TArray<FSimEvent>& OutEvents);
	/** Start of UnitId's turn: every zone that covers it and affects it acts on it. False if it dropped. */
	bool TickZonesOn(FSimState& State, int32 UnitId, TArray<FSimEvent>& OutEvents);
	/** Start of a round: strike-nearest zones (a turret, a spectral ally) strike once. */
	void PulseZones(FSimState& State, const FSimContent& Content, TArray<FSimEvent>& OutEvents);
	/** Start of a round: zones whose rounds ran out, or whose anchor fell, go. */
	void ExpireZones(FSimState& State, TArray<FSimEvent>& OutEvents);
	/**
	 * A summoned body (a totem, a turret, a spectral ally) on the free spot nearest Near: HP hit points, the owner's
	 * defenses, no turns or cards, gone after Rounds rounds or when its owner falls. A new one of the same kind from the
	 * same owner replaces the old. Returns its id.
	 */
	int32 SummonBody(FSimState& State, int32 OwnerId, FName Kind, int32 HP, int32 Rounds, const FSimPos& Near, TArray<FSimEvent>& OutEvents);
	/** A short wall Length metres long across the line From -> Center, for Rounds rounds, with gaps where bodies stand. */
	void CreateWall(FSimState& State, int32 SourceId, const FSimPos& From, const FSimPos& Center, double Length, bool bLow, int32 Rounds,
		TArray<FSimEvent>& OutEvents);
	/** Strips up to Count helpful statuses off the target (0 = all), and its Guard if bGuard. Returns how many statuses went. */
	int32 Purge(FSimState& State, int32 SourceId, int32 TargetId, int32 Count, bool bGuard, TArray<FSimEvent>& OutEvents);
	/** Sets off a Primed target: its Magnitude to it and every friend of it within SimFormulas::DetonateRadius. False if it wasn't Primed. */
	bool Detonate(FSimState& State, int32 SourceId, int32 TargetId, ESimDamageKind Kind, TArray<FSimEvent>& OutEvents);
	/** Overkill: Excess damage to the nearest friend of the fallen unit within SimFormulas::OverkillRange. */
	void CarryOverkill(FSimState& State, int32 SourceId, int32 FallenId, int32 Excess, TArray<FSimEvent>& OutEvents);
	/** A spell by CasterId: an enemy of it holding Counterspelling within range, free to react, stops it. True if it was stopped. */
	bool TryCounterspell(FSimState& State, int32 CasterId, TArray<FSimEvent>& OutEvents);
}
