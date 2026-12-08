// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "Misc/EnumClassFlags.h"

/** The six attributes. Order matters: it is the index into FSimAttributes. */
enum class ESimAttribute : uint8
{
	Might,
	Agility,
	Wits,
	Spirit,
	Presence,
	Luck,

	Count
};

enum class ESimTeam : uint8
{
	Party,
	Enemy,
	Neutral,
};

/** Enemy tiers from the design doc. Heroes have no tier; their HP comes from class. */
enum class ESimTier : uint8
{
	Minion,
	Standard,
	Elite,
	Boss,
};

enum class ESimSize : uint8
{
	Small,
	Medium,
	Large,
};

enum class ESimArmorCategory : uint8
{
	None,
	Light,
	Medium,
	Heavy,
};

/**
 * What a hit's damage counts as, for resistances (design doc, Class fantasy and synergies: specialist threats).
 * A card's kind comes from its tags (SimCards: Holy, Fire, Frost, Lightning, Psychic, then any other Spell = Arcane);
 * everything else, basic attacks included, is Weapon. Righteous Smite dice are Holy whatever the attack.
 * Units resist or are vulnerable to a kind through tags: "Resist.Weapon", "Vulnerable.Holy" and so on.
 */
enum class ESimDamageKind : uint8
{
	Weapon,
	Arcane,
	Holy,
	Fire,
	Frost,
	Lightning,
	/** Enchanter (Mind Spike). */
	Psychic,
	/** Esper (telekinesis): the "Force" tag, and Kinetic Momentum collisions. */
	Force,

	Count
};

/** What a card turns ground into (CreateTerrain): a circle of it, for a while. */
enum class ESimTerrain : uint8
{
	/** Nothing changes. */
	Open,
	/** A solid pillar: blocks movement and line of sight. */
	Wall,
	/** A low ring of rubble: blocks movement, gives half cover, does not block sight. */
	LowWall,
	/** A patch of hard going: passable, costs double movement. */
	Difficult,
};

enum class ESimWeaponTags : uint16
{
	None      = 0,
	Light     = 1 << 0,
	Finesse   = 1 << 1,
	Heavy     = 1 << 2,
	TwoHanded = 1 << 3,
	Versatile = 1 << 4,
	Reach     = 1 << 5,
	Thrown    = 1 << 6,
	Ranged    = 1 << 7,
	Shield    = 1 << 8,
	Loading   = 1 << 9,
};
ENUM_CLASS_FLAGS(ESimWeaponTags);

/**
 * Which of a hero's two weapon loadouts an attack uses (Sam 2026-12-02): melee (main hand + off hand or shield) or
 * ranged (a bow, crossbow or thrown weapon), both carried at once. Primary is the unit's usual one: ranged for a unit
 * that prefers it (the Marksman) or has nothing to swing (casters' foci, archers), melee otherwise.
 */
enum class ESimLoadout : uint8
{
	Primary,
	Melee,
	Ranged,
};

/** Which turn slot a card or basic action uses (design doc, Turn structure). Move is not a card slot. */
enum class ESimCardSlot : uint8
{
	Quick,
	Primary,
	Bonus,
	/** Played on other units' turns, from a reaction window (see ESimReactionWindow). */
	Reaction,
};

/** The prototype's status set (Combat prototype, In scope). Count doubles as "no status". */
enum class ESimStatus : uint8
{
	/** Must attack the status source when it can. */
	Taunted,
	/** Attacks against anyone except the status source take an accuracy penalty. */
	Marked,
	/** Can't be targeted except from an adjacent tile; the next attack gets a bonus, then Hidden ends. */
	Hidden,
	/** Takes Magnitude damage at the start of each of its turns, ignoring Armor and Guard. */
	Poisoned,
	/** Half speed. */
	Slowed,
	/** Can't move on its own (forced movement still works). */
	Rooted,
	/** Loses its next turn and can't react. */
	Stunned,
	/** Can't play cards (basic actions still work). */
	Silenced,
	/**
	 * Cross-class combo setup: weapon attacks from anyone but the source get + accuracy and ignore some Armor
	 * (SimFormulas::Exposed*). Set by the Evoker's damage spells, Steady Aim hits and Exploit Opening hits.
	 */
	Exposed,
	/** Loses its turns and can't react; any damage wakes it. Bosses are immune, Elites sleep 1 turn at most. */
	Asleep,
	/** A harmless critter: loses its turns and can't react, damage doesn't end it. Bosses immune, Elites 1 turn at most. */
	Polymorphed,
	/** Double vision: its attack rolls roll twice and keep the lower. */
	Dazzled,
	/** Gains only half (rounded down) of any resource; applying it drains Magnitude resource at once. */
	Sapped,
	/** Mirror images on an ally: a hit on it strikes one of Magnitude images instead, 1 chance in (images + 1) to find the real one. */
	Images,
	/** Haste: one extra primary action and +SimFormulas::HasteMoveBonus movement at the start of each of its turns. */
	Hasted,
	/** Charmed: on its turns it goes after its nearest ally instead (basic attacks only). Bosses immune, Elites 1 turn. */
	Charmed,
	/** Frostbitten (Blizzard): takes Magnitude Frost damage at the start of each of its turns, ignoring Armor and Guard. */
	Frostbitten,
	/** Confused: each turn it goes after a random creature within its move and reach, friend or foe. Elites and Bosses 1 turn. */
	Confused,
	/** Emboldened (War Cry): attack rolls get +SimFormulas::EmboldenedAccuracyBonus. */
	Emboldened,
	/** Pressed (the Warlord's Press the Attack): its next weapon hit Exposes the target, then Pressed ends. */
	Pressed,
	/** SixthSense (the Oracle): the next attack roll against it rolls twice and keeps the lower, then SixthSense ends. */
	SixthSense,
	/** Covered (the Warlord's Stand Fast): the first attack that hits it hits the source instead. Ends at the source's next turn. */
	Covered,
	/** Braced (Bracing Blow): + Magnitude Armor while it lasts. */
	Braced,
	/**
	 * Damage over time (deck rework, Sam 2026-12-02): Burning takes Magnitude Fire, Atrophy Magnitude Psychic, at the start of
	 * each of its turns, ignoring Armor and Guard (as Frostbitten and Poisoned do). SimRules::DamageOverTimeKind lists them.
	 */
	Burning,
	Atrophy,
	/** Sundered: Magnitude less Armor (never below 0) against everyone while it lasts. */
	Sundered,
	/**
	 * Blinded: Magnitude less accuracy on everything it does (SimFormulas::BlindedDefaultPenalty when 0): a wider aim, and
	 * PercentPerPoint x that of its melee swings go wide. Gentler than Dazzled.
	 */
	Blinded,
	/** Volatile (Pyre): when it drops, it bursts: everyone within SimFormulas::VolatileRadius takes Magnitude Fire. */
	Volatile,
	/**
	 * Reflecting (Mind Shield's Rare, Enchanter): an enemy blow its Guard soaks lashes back, Magnitude Psychic to the
	 * attacker, ignoring Armor and Guard.
	 */
	Reflecting,
	/** Warded (Thought Ward, Enchanter): the next hindering status an enemy puts on it slides off, then Warded ends. */
	Warded,
	/** Mending (Cleric heals over time): heals Magnitude at the start of each of its turns. */
	Mending,
	/** Sheltered (Warding Glyph, Anthem): gains Magnitude Guard at the start of each of its turns. */
	Sheltered,
	/** Seared (Cleric holy fire): takes Magnitude Holy at the start of each of its turns, ignoring Armor and Guard. */
	Seared,
	/** Aegis (Aegis of Fate): the next blow that would hurt it is cancelled outright, then Aegis ends. */
	Aegis,
	/** Destined (Destiny's Gift): its next attack that connects is a critical hit, then Destined ends. */
	Destined,
	/** Doomed (Doom): its next attack's aim is pushed off as Forewarn pushes it, then Doomed ends. */
	Doomed,
	/** Deflecting (Esper's Deflection Field): every shot, throw or ranged spell at it is pushed off its mark as Forewarn pushes it. Not spent. */
	Deflecting,
	/**
	 * Holding (Guardian's Hold the Line): an enemy that moves into the zone stops there and provokes an opportunity attack
	 * (the holder's reaction). Per instance, Magnitude = zone radius x10 in metres (under 10: weapon reach), and a last
	 * digit of 1 means the opportunity attack shoves it back 1.5 m. Several instances combine.
	 */
	Holding,
	/** Spurred (Warlord's Advance!, Esper's Carry): Magnitude more metres of movement at the start of its next turn. */
	Spurred,
	/**
	 * Phase A mechanics (Sam, 2026-12-03). Bleeding: Magnitude damage at the start of each of its turns, ignoring Armor and
	 * Guard; every fresh application adds its Magnitude to the bleed (up to SimFormulas::BleedCap), so repeated cuts grow it.
	 */
	Bleeding,
	/** Primed: a charge set on it. The next blow with a detonator ("detonates") sets it off: Magnitude to it and its friends nearby. */
	Primed,
	/** Momentum: Magnitude stacks (up to SimFormulas::MomentumCap), each SimFormulas::MomentumPercentPerStack more card weapon damage. */
	Momentum,
	/** Riposting (granted reaction): a melee blow at it that misses gets a counter-blow, spending its reaction. */
	Riposting,
	/** Counterspelling (granted reaction): the next spell an enemy casts within SimFormulas::CounterspellRange fizzles, spending its reaction. */
	Counterspelling,
	/** Watchful (granted reaction, Snap Shot): shoots the first enemy that moves into its range each round, spending its reaction. */
	Watchful,

	Count
};

/** Who or what a card is aimed at when played. */
enum class ESimCardTarget : uint8
{
	/** No choice: the card acts on its player (and areas around it). */
	Self,
	Enemy,
	Ally,
	AllyOrSelf,
	/** A grid tile: movement destinations and areas. */
	Tile,
	/**
	 * Any living unit, friend or foe (Sudden Grace). Helpful effects (Heal, Guard) skip enemies and harmful ones
	 * (Attack, Damage) skip allies.
	 */
	Any,
};

/**
 * A second choice some cards make when played (deck rework, Sam 2026-12-02), carried in FSimCommand::TargetIds and,
 * for Point, FSimCommand::TargetPos.
 */
enum class ESimCardPick : uint8
{
	None,
	/** One enemy per missile or arrow, in order (Magic Missile, Rapid Fire); a short list repeats the main target. */
	Enemies,
	/** An ally, besides the enemy target (Trick Shot: the enemy is Taunted toward it). */
	Ally,
	/** A point to leap to first (Disengaging Shot): TargetPos; the target enemy is shot from there. */
	Point,
};

/** How a card's range is measured. */
enum class ESimCardRange : uint8
{
	/** The equipped weapon's reach or range, with the usual sight rules. */
	Weapon,
	/** Melee reach only (1, or 2 with a Reach weapon), even when holding a bow. */
	Melee,
	/** A fixed number of tiles with line of sight. */
	Fixed,
};

/**
 * How an aimed card travels (collision spells, Sam 2026-12-01). A card with a delivery is aimed at a point; the shot
 * leaves with a random aim error and strikes whatever it touches first, friend or foe. See SimDelivery.
 */
enum class ESimDeliveryKind : uint8
{
	/** Not aimed: the card picks its targets the usual way. */
	None,
	/** A straight shot from the caster: stops at the first unit or wall it touches (Pierce: carries on through units). */
	Bolt,
	/** Thrown in an arc over units and low walls: lands near the aim point (or against a wall on the way). */
	Lob,
	/** Pellets fanned across a cone, each a Bolt of its own (Ice Spray). */
	Spray,
	/**
	 * A strike from above (Column of Light): comes straight down near the aim point, over everything in between (walls,
	 * cover and bodies don't stop it), and strikes whoever stands where it lands, or bursts there. With strikes and an
	 * area it is a storm (Ice Storm): that many strikes, each somewhere in the area around where the storm settled.
	 */
	Drop,
	/** A melee weapon blow (the default for a melee attack card): the swing the rules trace, first body the blade meets. */
	Swing,
	/** A ranged weapon's shot (the default for a bow card): traced by the rules like a basic shot. */
	Shot,
	/** A thrown weapon (Javelin, Throwing Knife): traced by the rules as a throw. */
	Throw,
	/**
	 * Homes in on the unit it is cast at (Magic Missile, Command Halt): it can't miss a target the caster can see, and
	 * bodies in between don't stop it. With a burst it blooms on the target (Sleep, Slow).
	 */
	Seek,
	/** Bursts out from the caster (Holy Nova, Thunderwave): everyone within the burst radius (or weapon reach) with a clear line. */
	Nova,
	/** A weapon swept through every body in its arc within reach (Cleave): not just the first the blade meets. */
	Sweep,
};

/** The shape a Traced event records (collision combat): what the greybox draws for an attack. */
enum class ESimTraceKind : uint8
{
	/** A straight shot: an arrow, bolt or spell. From the shooter to where it stopped. */
	Shot,
	/** One pellet of a Spray. */
	Pellet,
	/** A thrown arc (Fireball): from the thrower to where it came down. */
	Lob,
	/** One fragment thrown out by a blast. */
	Shrapnel,
	/** A melee sweep: centre From, reach Metres, from angle ArcFrom to ArcTo (degrees). To: where the blade met someone. */
	Swing,
	/** A melee thrust (spears): a straight line From to To. */
	Thrust,
	/** A jump between two units (Chain Lightning) or a homing missile. */
	Arc,
	/** A blast or an area: centre To, radius Metres. */
	Burst,
	/** Evasion's jink: a body slipping from a blow. From where it stood to where the blow met (or missed) it. */
	Jink,
	/** A thrown weapon (Javelin, Throwing Knife): a straight line From to To, like a shot. */
	Throw,
	/** A strike from above (a Drop delivery): it came down at To (From is the same point). */
	Drop,
};

/** Card effect primitives (design doc, Card schema). */
enum class ESimEffectType : uint8
{
	/** Weapon attack: to-hit roll, then [W] dice + extra dice, Armor applies. */
	Attack,
	/** Automatic damage, no to-hit roll. Armor applies. */
	Damage,
	Heal,
	Guard,
	ApplyStatus,
	RemoveStatus,
	/** The player moves to the chosen tile (walk, or jump with Jump). */
	Move,
	/** Target is pushed directly away from the player. */
	Push,
	/** Target is pulled toward the player. */
	Pull,
	Draw,
	GainResource,
	CreateTerrain,
	/**
	 * Chain (Chain Lightning): an attack on the target, then it jumps to the nearest enemy within Radius of the last
	 * one it reached that it hasn't hit yet, Amount jumps (+1 at level 5, +1 at 11), losing SimFormulas::ChainFalloffPercent
	 * of its damage per jump.
	 */
	Chain,
	/**
	 * Missiles (Magic Missile): Amount missiles (+1 at level 5, +1 at 11), each Dice of automatic damage at the target
	 * until it drops, then at the weakest other enemy within the card's range.
	 */
	Missiles,
	/**
	 * Warlord (Coordinated Assault): every ally of the player within Radius of the target (1 by default), the player
	 * excluded, makes a basic attack on it if it can from where it stands.
	 */
	AllyStrike,
	/** Trickster (Filch, Pilfering Strike): take a random card from the target's hand into the player's (SimRules::StealCard). */
	StealCard,
	/** Trickster (Sabotage): breaks the target's committed intent (SimRules::BreakIntent). */
	BreakIntent,
	/** Oracle (Augury): the player banks Amount more omens, up to SimFormulas::OmenMax (SimRules::GainOmens). */
	GainOmen,
	/**
	 * Trickster (Decoy Double): an illusory copy of the player appears on a free tile next to it (SimRules::SummonIllusion).
	 * Amount is its HP, Duration the rounds it lasts, Radius how far its taunt reaches.
	 */
	SummonIllusion,
	/** Strips the target's Guard (Exposing Shot's Rare). */
	StripGuard,
	/** The player gains Distance metres of movement this turn (Flurry). */
	GainMovement,
	/**
	 * The player and the target trade places (Displacement, Enchanter), neither provoking. A unit that doesn't fit
	 * where it lands (a Large one in a Medium one's spot) is nudged to the nearest spot it can stand.
	 */
	Swap,
	/**
	 * Phase A: a lingering zone (a cloud, fire, ice, a storm, consecrated ground) at the blast, the target or the player
	 * (atSelf), for Zone.Rounds rounds; whoever starts a turn inside takes its effects (FSimZoneSpec).
	 */
	CreateZone,
	/**
	 * Phase A: a summoned body (a totem, a turret, a spectral ally) near the target point, Amount HP, lasting Duration rounds.
	 * It takes no turns of its own; its Zone (if any) travels with it and acts at each round's start (strikeNearest: a turret).
	 */
	Summon,
	/**
	 * Phase A: a short wall across the line from the player to the target point, Distance metres long, for Duration rounds.
	 * Terrain Wall blocks shots and movement; LowWall blocks movement and gives half cover. Gaps open where bodies stand.
	 */
	CreateWall,
	/** Phase A: strips up to Amount helpful statuses off the target (0 = all of them), and its Guard when Magnitude > 0. */
	Purge,
};

/** Which units an effect lands on, relative to the card's target and player. */
enum class ESimEffectWho : uint8
{
	/** The chosen target unit. */
	Target,
	/** The card's player. */
	Self,
	/** Every enemy of the player within Radius of the target (unit or tile). */
	EnemiesNearTarget,
	/** Every enemy within Radius of the player. */
	EnemiesNearSelf,
	/** Every ally within Radius of the player, the player included. */
	AlliesNearSelf,
	/** Enemies adjacent to both the player and the target (Cleave's arc), the target included. */
	Arc,
	/** The unit the player picked as the card's second target (Trick Shot's ally). */
	Pick,
};

/** The Condition wrapper: an effect only applies when this holds. */
enum class ESimConditionType : uint8
{
	Always,
	/** The card's attack on this target hit (for Self effects: any attack of the card hit). */
	OnHit,
	OnMiss,
	OnCrit,
	/** The attack's percentile roll was at least Value (81: the top 20% of rolls). */
	RollAtLeast,
	TargetHasStatus,
	TargetLacksStatus,
	/** Target is at or below half its max HP. */
	TargetBloodied,
	/** Target is within Value metres of the player, edge to edge. */
	TargetWithin,
};

/** Reactions (design doc, Turn structure): one per round, used on other units' turns. */
enum class ESimReaction : uint8
{
	None,
	/** Everyone with a melee weapon: attack an enemy leaving your reach. */
	OpportunityAttack,
	/** Warrior basic reaction: reduce one incoming melee hit by proficiency + Might. */
	Parry,
	/** Rogue basic reaction: +2 Evasion against one attack, chosen before the roll. */
	Dodge,
	/**
	 * Guardian path: roll against an attack on you or an adjacent ally, or a ranged attack whose line of fire passes
	 * next to you; on a win take it at half damage and counter (if the attacker is in reach).
	 */
	ProtectiveInstinct,
	/** Card: take a hit meant for an adjacent ally; the attacker is Taunted for 2 turns. */
	Intercept,
	/** Card: shoot an enemy that moves into your range and sight, mid-move. */
	Overwatch,
	/** Magus basic reaction: spend 1 Mana for +5 Evasion until the start of its next turn, chosen before an attack's roll. */
	Shield,
	/** Cleric basic reaction: you or an adjacent ally is hit; reduce the damage by proficiency + Spirit (SimFormulas::ShieldOfFaithRange). */
	ShieldOfFaith,
	/**
	 * Oracle (class roles rework, moved from the Mender's Answered Prayer): an ally within SimFormulas::WardingPrayerRange
	 * drops to half HP or below; cast a heal card from hand at it. Spends the reaction (so no Forewarn swap that round),
	 * SimFormulas::WardingPrayerUses times a fight.
	 */
	WardingPrayer,
	/**
	 * Oracle path: an attack roll within SimFormulas::ForewarnRange was just rolled; replace its d20 with one of the
	 * Oracle's omens (FSimReactionOption::Value). Only omens that change the outcome (hit, miss or crit) are offered.
	 * Spends the round's reaction. (Was Portent.)
	 */
	Forewarn,
	/**
	 * Card (Guardian's Body Block): an ally within SimFormulas::BodyBlockStepMetres (plus reach) is hit; step up to that far
	 * into the line between it and the attacker and take the blow. The card's ApplyStatus effects land as you block (Self:
	 * you, Target: the ally); a Sixth Sense you hold then halves the blow.
	 */
	BodyBlock,
};

/** Class paths (design doc, Paths): chosen at creation, each bends one core rule. */
enum class ESimPath : uint8
{
	None,
	/** Berserker: on the first turn, and with freshly drawn cards, a primary card can be played as a bonus action. */
	RecklessImpulse,
	/** Guardian: the Protective Instinct reaction. */
	ProtectiveInstinct,
	/** Assassin: once per turn, a melee hit on an enemy with an opening (an ally next to it, Hidden, behind it, it hasn't acted, Rooted or Stunned) adds sneak dice. */
	ExploitOpening,
	/** Marksman: once per turn, a ranged hit deals +1[W] if you haven't moved this turn, stand higher than the target, or the target is Marked or Slowed. */
	SteadyAim,
	/** Evoker: once per turn, a damage spell can take extra Mana (FSimCommand::Empower), one more damage die each. */
	Overchannel,
	/**
	 * Enchanter: draw a card when an enemy starts its turn under one of your control statuses (2 a round at most),
	 * and start each fight with 2 extra cards. Spells that hit also Slow (cross-class combos).
	 */
	BindingWeave,
	/**
	 * Mender (class roles rework; was Answered Prayer): its heals (cards and Mending Word) can target an ally downed this
	 * round or last round and bring it back (SimRules::CanRedeem). Mender Heal Dice on every heal, Divine Boost
	 * (SimFormulas::DivineBoostUses a fight) doubles one heal's dice.
	 */
	Redemption,
	/** Zealot: once per turn, a melee hit can spend Faith (FSimCommand::Empower) for 1d8 Holy each; the most hurt ally nearby heals half. */
	RighteousSmite,
	/**
	 * Sorcerer: no deck building. Its draw pile is the whole Magus pool ("pool": "magus"), each card in copies by rarity
	 * and Luck (SimFormulas::WildMagicCopies); cards cost it nothing.
	 * Wild Surge: a card played the turn it arrived is stronger (SimFormulas::WildSurgeDice). Tempt Fate: once a fight,
	 * discard any number of cards to manifest as many.
	 */
	WildMagic,
	/**
	 * Warlord: once per turn, a melee hit on its own turn gives Battle Command: the best-placed other ally within
	 * SimFormulas::BattleCommandRange makes a free basic attack on the same target, with its own path bonus available
	 * (sneak dice, Steady Aim) whether or not it used it already. Never another Warlord. Read the Field: enemies within
	 * SimFormulas::ReadTheFieldRange commit their intents revealed, and the hero they mean to attack gets
	 * +SimFormulas::ReadTheFieldEvasion against that attack. Fury action: Press the Attack.
	 */
	BattleCommand,
	/**
	 * Trickster: once per turn, a weapon hit on an enemy adds SimFormulas::SleightDice d6, plus 1d6 per card stolen
	 * this fight (up to SimFormulas::RobBlindStealCap). If the enemy still has a plan
	 * this round, the hit also breaks its committed intent (SimRules::BreakIntent): a planned card can't be played for the rest of the round,
	 * and it is Dazzled for its turns left this round (1, a boss 2). Grants the Filch
	 * basic action (steal a card from an adjacent enemy's hand; a stolen card costs nothing and is gone once played).
	 */
	Sleight,
	/**
	 * Oracle: at the start of each round, roll SimFormulas::ForewarnOmens d20s and bank them as omens (lost at the end of
	 * the round). Forewarn swaps one in for any attack roll within SimFormulas::ForewarnRange, spending the reaction.
	 * Grants the Augury basic action (bank one more omen), Foretell (bank a heal card that fires before an ally would
	 * drop), Warding Prayer, and Premonition (+1 card in the opening hand). (Was Portent.)
	 */
	Forewarn,
	/**
	 * Esper (build step 5): a target the Esper pushes into a wall, an obstacle or another unit takes
	 * SimFormulas::KineticMomentumDie Force per tile it couldn't move, and in a collision so does the unit it hit.
	 * Grants the Hurl cantrip.
	 */
	KineticMomentum,
};

/** Where in the rules a reaction can be offered. */
enum class ESimReactionWindow : uint8
{
	/** An attack is about to be rolled against the target (Dodge). */
	AttackDeclared,
	/** An attack hit and damage is about to be rolled (Parry, Protective Instinct, Intercept). */
	AttackHit,
	/** A moving unit is about to leave the reactor's melee reach (opportunity attack). */
	LeavingReach,
	/** A moving unit just entered the reactor's range and sight (Overwatch). */
	EnteredRange,
	/** An attack just dropped one of the reactor's allies below half HP (Answered Prayer). TargetId: the wounded ally. */
	AllyWounded,
	/**
	 * An attack's percentile was just rolled, before hit or miss is settled (Forewarn). Roll: the roll. HitChance: the
	 * chance it needed. Against: the Evasion. CritChance: the attacker's crit chance.
	 */
	AttackRolled,
};

/** String conversion for enums, used by the JSON loader and debug output. Parsing is case-insensitive. */
namespace SimEnums
{
	ADVENTURINGSIM_API const TCHAR* ToString(ESimAttribute Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimTeam Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimTier Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimSize Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimArmorCategory Value);
	ADVENTURINGSIM_API FString ToString(ESimWeaponTags Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimTerrain Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimCardSlot Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimStatus Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimCardTarget Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimCardPick Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimCardRange Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimEffectType Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimEffectWho Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimConditionType Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimReaction Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimReactionWindow Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimPath Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimDeliveryKind Value);
	ADVENTURINGSIM_API const TCHAR* ToString(ESimTraceKind Value);

	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimAttribute& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimTeam& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimTier& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimSize& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimArmorCategory& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimTerrain& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimCardSlot& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimStatus& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimCardTarget& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimCardPick& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimCardRange& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimEffectType& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimEffectWho& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimConditionType& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimReaction& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimPath& OutValue);
	ADVENTURINGSIM_API bool Parse(const FString& Text, ESimDeliveryKind& OutValue);
	/** Parses a single weapon tag name such as "Finesse" or "TwoHanded". */
	ADVENTURINGSIM_API bool ParseWeaponTag(const FString& Text, ESimWeaponTags& OutValue);
}
