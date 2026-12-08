// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimRange.h"
#include "SimTypes.h"

/**
 * Card content (design doc, Card schema): a frame plus a list of effect
 * primitives, each optionally wrapped in a condition. Loaded from
 * SimData/cards.json. Read-only during a fight.
 */

/** The Condition wrapper. */
struct ADVENTURINGSIM_API FSimCardCondition
{
	ESimConditionType Type = ESimConditionType::Always;
	/** RollAtLeast: the percentile roll needed. TargetWithin: metres from the player, edge to edge. */
	int32 Value = 0;
	/** TargetHasStatus / TargetLacksStatus. */
	ESimStatus Status = ESimStatus::Count;
};

/** Who a lingering zone's effects land on, relative to whoever made it. */
enum class ESimZoneAffects : uint8
{
	Enemies,
	Allies,
	All,
};

/**
 * A lingering zone ("zone" on a CreateZone or Summon effect; Phase A, Sam 2026-12-03): a circle that stays for Rounds
 * rounds. Whoever it affects and starts a turn inside (edge within Radius) takes Damage (the card's damage kind, Armor
 * applies unless bDirect), is healed by Heal, gains Guard and gets Status for StatusDuration turns. A zone carried by a
 * summon moves with it, and with bStrikeNearest it instead strikes the nearest enemy within Radius once at each round's
 * start (a turret, a spectral ally).
 */
struct ADVENTURINGSIM_API FSimZoneSpec
{
	double Radius = 0.0;
	int32 Rounds = 0;
	FSimRange Damage;
	bool bDirect = false;
	FSimRange Heal;
	int32 Guard = 0;
	ESimStatus Status = ESimStatus::Count;
	int32 StatusDuration = 1;
	int32 Magnitude = 0;
	ESimZoneAffects Affects = ESimZoneAffects::Enemies;
	bool bStrikeNearest = false;
	/** Ground it also lays for its rounds (Difficult: mud, ice; Open: none). */
	ESimTerrain Terrain = ESimTerrain::Open;

	bool IsSet() const { return Radius > 0.0 && Rounds > 0; }
};

/** One primitive. Fields a type doesn't use are ignored. */
struct ADVENTURINGSIM_API FSimCardEffect
{
	ESimEffectType Type = ESimEffectType::Attack;
	ESimEffectWho Who = ESimEffectWho::Target;
	/** Area size for the *Near* and Arc groups, in metres from the centre to a unit's edge ("radius"). */
	double Radius = 1.5;
	FSimCardCondition Condition;

	// ---- Attack / Damage / Heal / Guard ----
	/** Attack: multiples of the weapon's damage, written [W] in card text ("weapon"; 1.5 is 1.5[W]). 0 = no weapon damage. */
	double Weapon = 1.0;
	/** Extra range rolled on top ("value"). Damage, Heal and Guard use only this (plus the modifier). */
	FSimRange Value;
	/**
	 * What one step of this effect is ("step"), for everything that scales it in steps: the Uncommon line,
	 * Overchannel, Wild Surge, the Mender and so on add Step once per step. Empty means the whole Value is one
	 * step. (The old "2d6" became value 2-12 with step 1-6.)
	 */
	FSimRange Step;

	FSimRange StepRange() const { return Step.IsZero() ? Value : Step; }
	/** Attack: added to the attack roll. */
	int32 Accuracy = 0;
	/** Attack / Damage: Armor ignored. */
	int32 Piercing = 0;
	/** Attack / Damage: add the player's damage bonus. Heal / Guard: add the governing modifier. */
	bool bAddModifier = true;
	/** Heal / Guard with bAddModifier: this attribute's modifier instead of the governing one ("modifier"; Hold Formation: Presence). */
	ESimAttribute ModifierAttribute = ESimAttribute::Count;
	/** Attack: halve the damage after rolling (Volley). */
	bool bHalfDamage = false;
	/** Attack: the extra range adds the damage bonus a second time ("valueAddModifier"; Backstab, tuning pass 8). */
	bool bValueAddModifier = false;
	/** Attack: the player's best banked omen replaces a lower d20 ("omen"; Twist of Fate, Oracle). */
	bool bUseOmen = false;
	/** Attack: the extra range this many more times for each card the player has stolen this fight, up to
	 *  SimFormulas::RobBlindStealCap steals ("valuePerSteal"; Rob Blind, Trickster). Needs "value". */
	int32 ValuePerSteal = 0;

	// ---- ApplyStatus / RemoveStatus ----
	ESimStatus Status = ESimStatus::Count;
	/** Turns of the affected unit the status lasts. */
	int32 Duration = 1;
	/** Poisoned: damage per turn. */
	int32 Magnitude = 0;

	// ---- Move / Push / Pull / CreateTerrain ----
	/** Move: max metres. Push / Pull: metres ("distance"). */
	double Distance = 1.5;
	/** Move: ignore the path (over obstacles and units) and land on the target tile. */
	bool bJump = false;
	/** Move: leaving reach doesn't provoke opportunity attacks. */
	bool bNoProvoke = false;
	ESimTerrain Terrain = ESimTerrain::Difficult;

	// ---- Deck rework (collision combat, Sam 2026-12-02) ----
	/** Attack / Damage / Missiles: the blow skips Guard ("ignoreGuard"; Armor still applies). */
	bool bIgnoreGuard = false;
	/** Missiles: a missile whose target is gone flies on to the weakest other enemy in range ("retarget"). Otherwise it fizzles. */
	bool bRetarget = true;
	/** Missiles: each dart that lands sends SimFormulas::MissileSplitPercent of it to the nearest other enemy ("split"). */
	bool bSplit = false;
	/** Chain: a jump may go back to a unit it struck before, just not the one it is leaving ("revisit"). */
	bool bRevisit = false;
	/** Push / Pull: from where the card's blast landed, not from the player ("from": "Impact"). */
	bool bFromImpact = false;
	/** Push: a target that slams into something (falls short by a quarter metre or more) gets this status ("slamStatus"). */
	ESimStatus SlamStatus = ESimStatus::Count;
	/** Push: turns of SlamStatus ("slamDuration"). */
	int32 SlamDuration = 1;
	/**
	 * Push: damage per 1.5 m it falls short when it slams into something, to it and to what it hit ("slamDamage"; Fling).
	 * The card's damage kind. Kinetic Momentum (the Esper) adds its own on top.
	 */
	FSimRange SlamDamage;
	/** ApplyStatus: the status's source is the card's picked ally, not the player ("sourcePick"; Trick Shot's taunt). */
	bool bSourcePick = false;
	/** CreateTerrain: centred on the player where it stands when the effect resolves ("atSelf"). */
	bool bAtSelf = false;
	/** Attack on a card with several shots: each earlier shot of this card on the same target adds this many percent ("stackPercent"). */
	int32 StackPercent = 0;
	/** Attack: a target farther than this many metres (edge to edge) takes a critical hit ("critBeyond"). 0 = off. */
	double CritBeyond = 0.0;
	/** Attack: every hit is a critical one (the Rogue's finishing Legendaries) ("alwaysCrit"). */
	bool bAlwaysCrit = false;
	/**
	 * Attack: the step this many more times for each hindering status already on the target, up to
	 * SimFormulas::MindShatterStatusCap ("valuePerStatus"; Mind Shatter, Enchanter).
	 */
	int32 ValuePerStatus = 0;
	/** ApplyStatus (Atrophy): when the unit drops with it, it leaps to the nearest enemy of the source ("spreads"; Mental Atrophy's Rare). */
	bool bSpreads = false;
	/** ApplyStatus (Atrophy): while it lasts, the unit deals SimFormulas::BrainRotPercent less damage ("weakens"; Brain Rot). */
	bool bWeakens = false;

	// ---- Phase A mechanics (Sam, 2026-12-03) ----
	/** Attack: a hit bounces on to the nearest enemy it hasn't struck within BounceRange of the last one, this many times ("ricochet"). */
	int32 Ricochet = 0;
	/** Attack: a hit splits off this many more strikes at the nearest other enemies within BounceRange of it ("fork"). */
	int32 Fork = 0;
	/** Ricochet and fork: metres from the struck enemy, edge to edge ("bounceRange"), and the share of the damage each bounce deals ("bouncePercent"). */
	double BounceRange = 0.0;
	int32 BouncePercent = 0;
	/** Attack (a throw): the weapon comes back, striking the first enemy near its way back at ReturnPercent ("returns"). */
	bool bReturns = false;
	int32 ReturnPercent = 0;
	/** Attack / Damage: a hit on a Primed target sets it off ("detonates"). */
	bool bDetonates = false;
	/** Attack / Damage: the excess of a killing blow carries to the nearest enemy within SimFormulas::OverkillRange ("overkill"). */
	bool bOverkill = false;
	/** Attack: a hit builds this many Momentum stacks on the player ("momentum"). */
	int32 MomentumGain = 0;
	/** Attack: spends every Momentum stack for SimFormulas::MomentumFinisherPercentPerStack each instead ("finisher"). */
	bool bMomentumFinisher = false;
	/** CreateZone / Summon: the zone it leaves ("zone"). */
	FSimZoneSpec Zone;
	/** Summon: what the body is called and looks like ("summon": "totem", "turret", "spectral_ally"). */
	FName SummonKind;

	// ---- Draw / GainResource ----
	int32 Amount = 1;
	/** GainResource: Amount for each other living ally within Radius of the player ("perAllyNear"; Hold Formation). */
	bool bPerAllyNear = false;
	/** GainResource with bPerAllyNear: at most this much (0 = no cap; "maxAmount"). */
	int32 MaxAmount = 0;
};

/**
 * How an aimed card's shot travels ("delivery" in cards.json; collision spells, Sam 2026-12-01). The card is aimed at a
 * point within its range; the shot leaves with an aim error and strikes what it touches, friend or foe. On an aimed
 * card, effects whose who is Target land on every unit the shot struck (once per strike for Attack and Damage, once
 * per unit for everything else), and a Chain starts from the first unit struck. See SimDelivery.
 */
struct ADVENTURINGSIM_API FSimCardDelivery
{
	ESimDeliveryKind Kind = ESimDeliveryKind::None;
	/** Multiplies the aim error ("spread"): 2 is twice as wild, 0.5 twice as steady. */
	double Spread = 1.0;
	/** Spray: pellets per cast ("pellets"). */
	int32 Pellets = 1;
	/** Spray: the cone the pellets fan across, in degrees, edge to edge ("cone"). */
	double Cone = 0.0;
	/**
	 * Explodes where it lands or strikes ("burst", metres): every unit within this of the blast, with a clear line from
	 * it, is struck. Units past half the radius take SimFormulas::BurstEdgePercent of the damage. 0 = no blast.
	 */
	double Burst = 0.0;
	/** Bolt: carries on through this many units after the first ("pierce"). */
	int32 Pierce = 0;
	/** Bolt and Spray: percent of the damage lost per metre the shot flew before it struck ("falloff"). */
	double Falloff = 0.0;
	/** Burst: fragments thrown out evenly from the blast ("shrapnel"), each traced like a pellet. */
	int32 Shrapnel = 0;
	/** How far the fragments fly, metres ("shrapnelRange"). 0 = twice the burst radius. */
	double ShrapnelRange = 0.0;
	/** Drop: how many strikes come down ("strikes"), each landing somewhere in Area. */
	int32 Strikes = 1;
	/** Drop: a storm's area ("area", metres): each strike lands uniformly within this of where the storm settled. 0 = all on the one spot. */
	double Area = 0.0;
	/** Sweep: the arc it sweeps, degrees ("arc"). 0 = the weapon's own swing arc. */
	double Arc = 0.0;
	/**
	 * Strikes only the caster's enemies ("selective": holy light, a war cry): the caster's own side neither takes it
	 * nor stops it. Without it, whatever the delivery meets takes it, friend or foe.
	 */
	bool bSelective = false;
	/**
	 * Sweep: built for a heavy weapon ("heavySweep": Cleave). Any other melee weapon sweeps a narrower arc for less damage
	 * (SimFormulas::LightSweepArcPercent and LightSweepDamagePercent).
	 */
	bool bHeavySweep = false;
	/** Bolt and Spray: percent of the damage gained per metre the shot flew before it struck ("ramp"; Sniper Shot). */
	double Ramp = 0.0;
	/** Bolt and Spray with pierce: percent of the damage lost for each body it has already passed through ("pierceLoss"). */
	double PierceLoss = 0.0;
	/** Bolt, Spray and weapon shots: cover never stops it ("ignoreCover"). */
	bool bIgnoreCover = false;
	/** Bolt and Spray: walls and solids don't stop it; it flies its full length ("throughWalls"; Rail Shot). Drop: no line of sight needed to call it down (Lightning Bolt). */
	bool bThroughWalls = false;

	bool HasDelivery() const { return Kind != ESimDeliveryKind::None; }
	/** Swing, Shot and Throw: the rules trace them as the card's attack (SimRules::ResolveAttack), as a basic attack is. */
	bool IsWeaponDirect() const { return Kind == ESimDeliveryKind::Swing || Kind == ESimDeliveryKind::Shot || Kind == ESimDeliveryKind::Throw; }
};

/**
 * One rules line a rarity tier adds to a card (design doc, Deck system: stacked rarity). A generated Legendary
 * shows four lines: its Common's text, then the Uncommon, Rare and Legendary lines, each tagged with its tier.
 */
struct ADVENTURINGSIM_API FSimCardTierLine
{
	/** 1 Uncommon, 2 Rare, 3 Legendary. */
	int32 Tier = 1;
	FString Text;
	/** The Rare or Legendary modifier's name ("Keen", "Sweeping"); "Numbers" for the Uncommon line. */
	FString Modifier;
	/** The modifier rolled its stronger value (Rare and Legendary only). */
	bool bStrong = false;
};

struct ADVENTURINGSIM_API FSimCardDef
{
	FName Id;
	FString Name;
	/** Rules text of the card itself (for a generated tier: its Common's, or the hand-written tier it builds on). */
	FString Text;
	/** Lines the generated rarity tiers add on top of Text, lowest tier first. Empty for hand-written cards. */
	TArray<FSimCardTierLine> TierLines;
	/** Optional flavor text ("flavor"); generated Legendaries get one from their Legendary modifier. */
	FString Flavor;

	/** Text and every tier line, one per line, for logs, tooltips and search. */
	FString FullText() const
	{
		FString Out = Text;
		for (const FSimCardTierLine& Line : TierLines)
		{
			Out += TEXT("\n") + Line.Text;
		}
		return Out;
	}
	/** Archetype pool: warrior, rogue, magus, cleric, monster or global (path: Fury action effects, never dealt). */
	FName Pool;
	/**
	 * Common, Uncommon, Rare or Legendary. A hand-written tier of another card names it in VariantOf
	 * (Challenging Roar is Provoke's Uncommon); deck building swaps it in when the slot rolls that tier.
	 */
	FName Rarity = FName(TEXT("Common"));
	/** Hand-written tiers: the Common card this is a stronger version of. None for base cards and alternates. */
	FName VariantOf;
	/** Deck slot, 1 to SimFormulas::DeckSlots, for class cards ("number"). 0 = not a slot card (monsters, basics). */
	int32 Number = 0;
	ESimCardSlot Slot = ESimCardSlot::Primary;

	/** Resource paid when played. Empty with Cost 0 for free cards. */
	FName Resource;
	int32 Cost = 0;

	ESimCardTarget Target = ESimCardTarget::Enemy;
	ESimCardRange RangeKind = ESimCardRange::Weapon;
	/** Metres, edge to edge, for Fixed range. */
	double Range = 1.5;

	/** Equipped gear must carry one of these tags (main or off hand), e.g. Heavy for Cleave, Shield for Shield Wall. */
	ESimWeaponTags RequiresWeapon = ESimWeaponTags::None;

	/**
	 * How the card reaches what it hits (collision combat): every attack card names one. Kind None only for cards that
	 * reach nobody (buffs on yourself, movement, heals and support on allies).
	 */
	FSimCardDelivery Delivery;
	/**
	 * The card is cast (SimDelivery::Cast) and its Target effects land on what it struck: every delivery but the weapon
	 * ones (Swing, Shot, Throw) and a plain Bolt at an enemy, which the rules trace as the card's attack.
	 */
	bool IsAimed() const
	{
		if (!Delivery.HasDelivery() || Delivery.IsWeaponDirect())
		{
			return false;
		}
		const bool bPlainBolt = Delivery.Kind == ESimDeliveryKind::Bolt && Delivery.Pierce == 0 && Delivery.Burst <= 0.0 && Delivery.Falloff <= 0.0
			&& Delivery.Ramp <= 0.0 && !Delivery.bSelective && !Delivery.bThroughWalls && !Delivery.bIgnoreCover;
		return !(bPlainBolt && Target == ESimCardTarget::Enemy);
	}

	/** A second choice the card makes when played ("picks": Enemies, Ally, Point). */
	ESimCardPick PickKind = ESimCardPick::None;
	/** Weapon cards: how many shots the card's Target effects fire ("shots"; Rapid Fire), each at the next pick. */
	int32 Shots = 1;

	/**
	 * Echo ("echo", percent; Phase A): the card plays again at the start of its player's next turn, at the same target or
	 * point, at this percent of its damage, healing and Guard. 0 = no echo.
	 */
	int32 EchoPercent = 0;

	/** Reaction cards: which reaction rule the card triggers. Its Attack effect, if any, shapes the shot (Overwatch). */
	ESimReaction Reaction = ESimReaction::None;

	/** Keyword tags such as "Attack", "Melee", "Defense". The AI and deck tools read these. */
	TArray<FName> Tags;
	TArray<FSimCardEffect> Effects;

	bool HasEffect(ESimEffectType Type) const
	{
		return Effects.ContainsByPredicate([Type](const FSimCardEffect& Effect) { return Effect.Type == Type; });
	}
	/** Cards that roll attacks count as attacks for Taunted and Hidden. */
	bool IsAttack() const { return HasEffect(ESimEffectType::Attack); }
};
