// Adventuring - headless rules core.

#pragma once

#include "CoreMinimal.h"
#include "SimRange.h"
#include "SimTypes.h"

/**
 * Every number formula from the design doc, in one place so tuning passes
 * only touch this file (and SimData). Each function names the doc section it
 * comes from.
 */
namespace SimFormulas
{
	inline constexpr int32 MinLevel = 1;
	inline constexpr int32 MaxLevel = 20;
	inline constexpr int32 BaseEvasion = 10;
	/** Bosses act twice a round: a second turn at this much lower initiative (design doc, Enemies). */
	inline constexpr int32 BossSecondTurnInitiativeOffset = 50;
	/**
	 * Percentages, not a d20 (Sam, 2026-11-30). Every chance is read off a percentile roll (1-100, higher is better).
	 * Ratings (Accuracy, Evasion, initiative and check bonuses, DCs) are worth this many percent a point.
	 */
	inline constexpr int32 PercentPerPoint = 5;
	/** Hit chance: HitPercentBase + PercentPerPoint x (Accuracy - Evasion), clamped to Min..MaxHitPercent. */
	inline constexpr int32 HitPercentBase = 105;
	inline constexpr int32 MinHitPercent = 5;
	inline constexpr int32 MaxHitPercent = 95;
	/** Crit chance before Luck. */
	inline constexpr int32 BaseCritPercent = 5;

	/**
	 * A rating check (a skill check, spotting a hidden way): Bonus against DC passes when the percentile roll lands
	 * in the top CheckPercent, which is HitPercentBase + PercentPerPoint x (Bonus - DC), clamped like a hit.
	 */
	inline int32 CheckPercent(int32 Bonus, int32 DC)
	{
		return FMath::Clamp(HitPercentBase + PercentPerPoint * (Bonus - DC), MinHitPercent, MaxHitPercent);
	}
	inline bool CheckPasses(int32 Roll, int32 Bonus, int32 DC) { return Roll > 100 - CheckPercent(Bonus, DC); }
	/** How far over (positive) or short of the pass line the roll landed, in rating points. */
	inline int32 CheckMargin(int32 Roll, int32 Bonus, int32 DC)
	{
		return FMath::FloorToInt((Roll - 101 + HitPercentBase + PercentPerPoint * (Bonus - DC)) / static_cast<double>(PercentPerPoint));
	}
	/** A crit multiplies the rolled part of the damage (Sam, 2026-11-30: ranges replace dice; was "roll the dice twice"). */
	inline constexpr double CritMultiplier = 2.0;
	/**
	 * Class features still count in steps (a sneak attack of 3 steps). Each step is this range, so 3 sneak steps
	 * roll 3-18. Ranges replaced dice (Sam, 2026-11-30); the step sizes are the old dice.
	 */
	inline const FSimRange SneakStep(1.0, 6.0);
	inline const FSimRange SmiteStep(1.0, 8.0);
	inline constexpr int32 PointBuyBudget = 27;
	inline constexpr int32 PointBuyMinScore = 8;
	inline constexpr int32 PointBuyMaxScore = 15;

	/** Half cover (a low wall next to the target, between it and a ranged attacker): + Evasion. */
	inline constexpr int32 HalfCoverEvasionBonus = 2;
	/** Ranged attack made while an enemy is adjacent to the attacker: - accuracy. Open question in the doc. */
	inline constexpr int32 RangedWhileEngagedPenalty = 2;
	/** Marked: attacks against anyone but the marker take this accuracy penalty. Open question in the Warrior section. */
	inline constexpr int32 MarkedAccuracyPenalty = 2;
	/**
	 * Guardian's zone (Protective Instinct, tuning pass 9): an enemy standing next to a Guardian takes this
	 * penalty to hit anyone but the Guardian, and so does any attack on an ally standing next to the Guardian.
	 * Doesn't stack with Marked; the larger penalty applies.
	 */
	inline constexpr int32 GuardianZonePenalty = 2;
	/** Hidden: the attack that breaks stealth gets this accuracy bonus. */
	inline constexpr int32 HiddenAttackBonus = 2;
	/**
	 * Exploit Opening re-hide after a melee kill (tuning pass 13): lasts this many of the Assassin's turn ends,
	 * so 2 = through the enemies' turns and the Assassin's next turn, then it wears off. Hidden from the start of
	 * the fight still lasts until the Assassin attacks.
	 */
	inline constexpr int32 KillHiddenTurns = 2;
	/** Dodge (Rogue basic reaction): + Evasion against one attack. */
	inline constexpr int32 DodgeEvasionBonus = 2;
	/** Poisoned without a magnitude: damage per turn. */
	inline constexpr int32 DefaultPoisonDamage = 2;

	// ---- Magus and Cleric (milestone 3, first draft numbers) ----
	/** Shield (Magus basic reaction): + Evasion until the start of the Magus's next turn, for this much Mana. */
	inline constexpr int32 ShieldEvasionBonus = 5; // was 4 (tuning pass 14: the Magus died in most Boss fights)
	inline constexpr int32 ShieldManaCost = 1;
	// Distances are metres, edge to edge (gridless, Sam 2026-12-01; one old tile = 1.5 m).
	/** Warding Prayer (Cleric basic reaction): reaches a hit ally this far away. */
	inline constexpr double ShieldOfFaithRange = 1.5;
	/** Body Block (Guardian): how far the Guardian steps to put itself in the line of a blow at an ally. */
	inline constexpr double BodyBlockStepMetres = 2.0;
	/** Cleave with a weapon that isn't Heavy: its arc and its damage, in percent of the heavy version (deck pass default). */
	inline constexpr int32 LightSweepArcPercent = 50;
	inline constexpr int32 LightSweepDamagePercent = 75;

	// ---- Phase A mechanics (Sam, 2026-12-03) ----
	/** Bleeding: fresh cuts add to the bleed up to this much a turn. */
	inline constexpr int32 BleedCap = 12;
	/** Ricochet and fork: how far (edge to edge) the next enemy can be from the one struck, and its share of the damage by default. */
	inline constexpr double BounceRangeMetres = 6.0;
	inline constexpr int32 BouncePercent = 50;
	/** Boomerang: the share of the damage the returning weapon deals to an enemy on its way back, and how close to the line it passes. */
	inline constexpr int32 ReturnPercent = 50;
	inline constexpr double ReturnLaneMetres = 0.5;
	/** Primed: when it goes off, the burst reaches the host's friends this far (edge to edge). */
	inline constexpr double DetonateRadius = 2.0;
	/** Overkill: the excess of a killing blow carries to the nearest enemy this close to the fallen (edge to edge). */
	inline constexpr double OverkillRange = 3.0;
	/** Echo: the card plays again at the start of the player's next turn at this percent of its power, unless the card says. */
	inline constexpr int32 EchoPercent = 50;
	/** Momentum: stacks at most, the bonus per stack, a finisher's bonus per stack it spends, and how long the stacks last. */
	inline constexpr int32 MomentumCap = 5;
	inline constexpr int32 MomentumPercentPerStack = 10;
	inline constexpr int32 MomentumFinisherPercentPerStack = 25;
	inline constexpr int32 MomentumTurns = 2;
	/** Counterspelling: how far from the caster (edge to edge) the counterspeller can stop a spell. */
	inline constexpr double CounterspellRange = 9.0;
	/** Walls a card raises: how thick, the clearance kept around bodies, and the shortest piece worth raising. */
	inline constexpr double CardWallThickness = 0.3;
	inline constexpr double CardWallClearance = 0.1;
	inline constexpr double CardWallMinPiece = 0.5;
	/** Answered Prayer (Mender path): reaches a wounded ally this far away. */
	inline constexpr double WardingPrayerRange = 9.0;
	/** Faith: allies within this many metres count when they take damage, at most this many gains a round. */
	inline constexpr double FaithAllyRange = 9.0;
	inline constexpr int32 FaithAllyDamagedPerRound = 3;
	/** Binding Weave (Enchanter path): cards drawn a round at most, one per held enemy turn (Enchanter pass: it was Mana, but the Enchanter sat on full Mana). */
	inline constexpr int32 BindingWeavePerRound = 2;
	/** Righteous Smite heals the most hurt ally within this many metres of the Zealot. */
	inline constexpr double SmiteHealRange = 4.5;
	// ---- Cross-class combos (fourth pass): the backline sets up, the front line cashes in ----
	/** Exposed: weapon attacks by anyone but the source get this to hit and this much Piercing. */
	inline constexpr int32 ExposedAccuracyBonus = 2;
	/** Emboldened (War Cry): to-hit bonus on every attack roll. */
	inline constexpr int32 EmboldenedAccuracyBonus = 2;
	inline constexpr int32 ExposedPiercing = 4;
	/** Exposed lasts this many of the target's turn ends: through its next turn and on to the end of the one after. */
	inline constexpr int32 ExposedDuration = 2;
	/** Held: a Slowed, Rooted or Stunned enemy that someone else on the attacker's team held. Doesn't stack with Exposed's bonus. */
	inline constexpr int32 HeldAccuracyBonus = 2;
	/** Binding Weave: extra cards in the Enchanter's opening hand (its spells are its whole game; draws come every other round). */
	inline constexpr int32 BindingWeaveOpeningCards = 2;
	/** Haste (Enchanter card): extra movement in metres each hasted turn, on top of the extra primary action. */
	inline constexpr double HasteMoveBonus = 3.0;
	/** Turning to face a new direction (ESimCommandType::Face) costs this many metres of movement (playtest 1). */
	inline constexpr double FaceMoveCost = 1.5;
	/** Binding Weave: the Enchanter's spells that hit also Slow for this many turns. */
	inline constexpr int32 BindingSlowTurns = 1;
	/** Reckless Impulse: extra Fury when the Berserker lands a hit on an Exposed or held enemy. */
	inline constexpr int32 BerserkerComboFury = 1;
	/** Righteous Smite on an Exposed or held enemy: the smite's heal adds this many d8. */
	inline constexpr int32 ZealotComboHealD8 = 1;

	/** The Mender's basic heal; Answered Prayer can always cast it. Not a deck card ("pool": "path"). */
	inline const TCHAR* const MendingWordCardId = TEXT("mending_word");

	/** The Enchanter's basic support spell; Binding Weave grants it. Not a deck card ("pool": "path"). */
	inline const TCHAR* const HasteCardId = TEXT("haste");

	/**
	 * The Enchanter's cantrip (a primary basic action, no Mana): 1d4 + Wits Psychic, 2d4 from level 5, 3d4 from 11.
	 * Up to MindSpikeMaxDiscards cards from hand can be discarded into it: each adds d4s equal to its level (its
	 * Mana cost, at least 1) and its rarity's flat bonus.
	 */
	inline const TCHAR* const MindSpikeCardId = TEXT("mind_spike");

	/** The Sorcerer's cantrip: a spell attack whose damage type is rolled each cast (Arcane, Fire, Frost, Lightning, Psychic). */
	inline const TCHAR* const ChaoticBoltCardId = TEXT("chaotic_bolt");
	/**
	 * Wild Magic: cards manifested at the start of each of the Sorcerer's turns, on top of the usual draws. 0: it draws
	 * like everyone else; the open pool, free casting, Wild Surge and Tempt Fate are its edge.
	 */
	inline constexpr int32 WildMagicManifestPerTurn = 0;
	/**
	 * Wild Surge: a card the Sorcerer plays on the turn it arrived (FSimUnit::FreshDraws) adds its level + 1 in dice
	 * (Mana cost + 1, at least 2) to each damage or healing roll (missiles: that many more missiles) and WildSurgeTurns
	 * to each status it applies. A surged Meteor is the jackpot.
	 */
	inline int32 WildSurgeDice(int32 CardCost) { return CardCost > 1 ? CardCost + 1 : 2; }
	inline constexpr int32 WildSurgeTurns = 1;
	/**
	 * Wild Magic (tuning round 3, 2026-12-03): the Wild Sorcerer's damage spells (not the Godtouched's) get this many more
	 * damage range steps (each adds the spell's own step, usually 1-6), surge or no surge. Its damage per round sat 22-36% under the damage-dealer average.
	 */
	inline constexpr int32 WildMagicDamageDice = 2;
	/** Tempt Fate: once a fight, a quick action. Discard any number of cards and manifest as many (they surge). */
	inline const TCHAR* const TemptFateCardId = TEXT("tempt_fate");
	/**
	 * Wild Magic: copies of each Magus card in the Sorcerer's draw pile. Common 2; Uncommon and Rare 1 + Luck
	 * modifier / 2; Legendary 1 from a Luck modifier of +2. Luck shifts the odds toward rarer spells.
	 */
	inline int32 WildMagicCopies(FName Rarity, int32 LuckModifier)
	{
		const int32 Half = LuckModifier > 0 ? LuckModifier / 2 : 0;
		if (Rarity == FName(TEXT("Legendary"))) { return LuckModifier >= 2 ? 1 : 0; }
		if (Rarity == FName(TEXT("Rare")) || Rarity == FName(TEXT("Uncommon"))) { return 1 + Half; }
		return 2;
	}

	// ---- Deck slots and tiers (design doc, Deck system: 25 numbered slots) ----

	/** Cards in a class base deck, numbered 1 to DeckSlots. */
	inline constexpr int32 DeckSlots = 25;
	/**
	 * Role band of a deck slot: 0 offense (1-10), 1 mobility (11-14), 2 control (15-18), 3 defense and support (19-22),
	 * 4 utility (23-25); -1 outside 1..DeckSlots. A slot mutation stays inside its card's band (Sam, 2026-11-27).
	 */
	inline int32 SlotBand(int32 Slot)
	{
		if (Slot < 1 || Slot > DeckSlots) { return -1; }
		return Slot <= 10 ? 0 : Slot <= 14 ? 1 : Slot <= 18 ? 2 : Slot <= 22 ? 3 : 4;
	}
	/** Rarity names by tier: 0 Common, 1 Uncommon, 2 Rare, 3 Legendary. */
	inline const TCHAR* RarityName(int32 Tier)
	{
		static const TCHAR* const Names[] = { TEXT("Common"), TEXT("Uncommon"), TEXT("Rare"), TEXT("Legendary") };
		return Names[FMath::Clamp(Tier, 0, 3)];
	}
	/** The tier of a rarity name, or -1 if it isn't one. */
	inline int32 RarityTier(FName Rarity)
	{
		for (int32 Tier = 0; Tier <= 3; ++Tier)
		{
			if (Rarity == FName(RarityName(Tier)))
			{
				return Tier;
			}
		}
		return -1;
	}
	/**
	 * Drops: the chance in 100 that a dropped card mutates to another slot of its band (Sam, 2026-11-27: "the deck
	 * slot number has a potential mutation on drops, rare"). In the creation roll it is per slot.
	 */
	inline constexpr int32 DropMutationPercent = 1;
	/**
	 * Creation roll, one per slot: d20 + Luck modifier. 1-9 Common, 10-17 Uncommon, 18-21 Rare, 22+ on a
	 * natural 20 Legendary (so it needs Luck +2 or better).
	 */
	/**
	 * Tier unlocks by hero level (Sam, 2026-11-29): level 1 plays Commons only, the Uncommon line unlocks at 2, the
	 * Rare line at 5, the Legendary line at 11. Rarity stacks (SimCardGen), so a card owned at a higher tier plays
	 * with only the lines the hero has unlocked and grows with them.
	 */
	inline constexpr int32 UncommonUnlockLevel = 2;
	inline constexpr int32 RareUnlockLevel = 5;
	inline constexpr int32 LegendaryUnlockLevel = 11;
	inline int32 MaxCardTier(int32 Level)
	{
		return Level >= LegendaryUnlockLevel ? 3 : (Level >= RareUnlockLevel ? 2 : (Level >= UncommonUnlockLevel ? 1 : 0));
	}
	/**
	 * Arcane Birthright (Sorcerer class feature, Sam 2026-12-03): the Sorcerer's daily draft comes at fixed rarities by
	 * level, past the usual level gate: strong cards before anyone else finds them, at the price of no deckbuilding (the
	 * draft is random and rerolls each long rest). Counts out of ArcaneBirthrightDraft cards; the rest are Common.
	 *   L1 all Common; L2-5 all Uncommon; L6-10 5 Rare, 20 Uncommon; L11-15 10 Uncommon, 10 Rare, 5 Legendary;
	 *   L16-19 5 Uncommon, 10 Rare, 10 Legendary; L20 all Legendary.
	 */
	inline constexpr int32 ArcaneBirthrightDraft = 25;
	inline constexpr int32 BirthrightUncommonLevel = 2;
	inline constexpr int32 BirthrightRareLevel = 6;
	inline constexpr int32 BirthrightLegendaryLevel = 11;
	inline constexpr int32 BirthrightHighLevel = 16;
	inline constexpr int32 BirthrightAllLegendaryLevel = 20;
	inline constexpr int32 BirthrightRareAt6 = 5;
	inline constexpr int32 BirthrightUncommonAt11 = 10;
	inline constexpr int32 BirthrightRareAt11 = 10;
	inline constexpr int32 BirthrightLegendaryAt11 = 5;
	inline constexpr int32 BirthrightUncommonAt16 = 5;
	inline constexpr int32 BirthrightRareAt16 = 10;
	inline constexpr int32 BirthrightLegendaryAt16 = 10;
	/** Arcane Birthright: Uncommon, Rare and Legendary cards in a draft of ArcaneBirthrightDraft at Level. */
	inline void ArcaneBirthrightBudget(int32 Level, int32& OutUncommon, int32& OutRare, int32& OutLegendary)
	{
		OutUncommon = OutRare = OutLegendary = 0;
		if (Level >= BirthrightAllLegendaryLevel) { OutLegendary = ArcaneBirthrightDraft; }
		else if (Level >= BirthrightHighLevel) { OutUncommon = BirthrightUncommonAt16; OutRare = BirthrightRareAt16; OutLegendary = BirthrightLegendaryAt16; }
		else if (Level >= BirthrightLegendaryLevel) { OutUncommon = BirthrightUncommonAt11; OutRare = BirthrightRareAt11; OutLegendary = BirthrightLegendaryAt11; }
		else if (Level >= BirthrightRareLevel) { OutRare = BirthrightRareAt6; OutUncommon = ArcaneBirthrightDraft - BirthrightRareAt6; }
		else if (Level >= BirthrightUncommonLevel) { OutUncommon = ArcaneBirthrightDraft; }
	}
	/** The hero level a tier unlocks at (Common 1). */
	inline int32 TierUnlockLevel(int32 Tier)
	{
		return Tier >= 3 ? LegendaryUnlockLevel : (Tier == 2 ? RareUnlockLevel : (Tier == 1 ? UncommonUnlockLevel : 1));
	}
	/** Creation roll, card choice: the subclass's own card in a slot weighs this much against 1 for each other card for that slot. */
	inline constexpr int32 DeckRollKeepWeight = 2;
	/** Creation roll tier from a percentile roll and Luck: Legendary in the top 5% with Luck +2, Rare at 86+, Uncommon at 46+ (Luck counts PercentPerPoint). */
	inline int32 DeckRollTier(int32 Roll, int32 LuckModifier)
	{
		const int32 Total = Roll + PercentPerPoint * LuckModifier;
		if (Roll > 95 && LuckModifier >= 2) { return 3; }
		if (Total >= 86) { return 2; }
		if (Total >= 46) { return 1; }
		return 0;
	}

	/** Extra chain jumps and missiles with level, on the same breakpoints as extra attacks: +1 at 5, +1 at 11. */
	inline int32 SpellLevelSteps(int32 Level) { return (Level >= 5 ? 1 : 0) + (Level >= 11 ? 1 : 0) + (Level >= 17 ? 1 : 0); }
	/** Chain Lightning loses this share of its damage at each jump. */
	inline constexpr int32 ChainFalloffPercent = 25;

	// ---- Collision combat (Sam, 2026-12-01): no hit roll; what a shot or swing touches takes the blow ----
	/**
	 * Aim: a shooter's accuracy sets its aim error. The error is chosen so that a straight shot at a medium target
	 * (AimReferenceRadius) AimReferenceDistance away lands HitChancePercent(Accuracy, AimReferenceEvasion) of the time:
	 * the old hit chance against an average defender, now only at that distance and size.
	 */
	inline constexpr double AimReferenceDistance = 6.0;
	inline constexpr double AimReferenceRadius = 0.4;
	inline constexpr int32 AimReferenceEvasion = 12;
	/**
	 * A long weapon is steadier: a bow or crossbow is as sure at this fraction of its range as a short one is at
	 * AimReferenceDistance (a longbow's 18 m: as sure at 9 m as a shortbow at 6 m). Never less steady than the reference.
	 */
	inline constexpr double AimSteadyRangeFraction = 0.5;
	/**
	 * Evasion's jink (Sam, 2026-12-01): as a blow comes in, its target slips its body a random way, a uniform distance up
	 * to this many metres for each point of Evasion above JinkFloorEvasion. The blow meets the body where it went.
	 */
	inline constexpr double JinkMetresPerPoint = 0.1;
	/**
	 * Steady (the Marksman's basic action, Sam 2026-12-01): before moving, give up the turn's movement to steady the
	 * aim. Every shot and aimed card this turn flies with its aim error times this (until it moves after all).
	 */
	inline constexpr double SteadiedSpreadScale = 0.4;
	/**
	 * Shooter AI (collision combat): it walks to a better shot when the shot there is worth AIShooterMoveGain times
	 * the best from where it stands (AIShooterSteadyMoveGain times the Steadied shot, if it could Steady) plus
	 * AIShooterMoveMargin expected HP, never ending
	 * nearer the nearest enemy than AIShooterKeepAway metres (unless it already stands nearer).
	 */
	inline constexpr double AIShooterMoveGain = 1.2;
	inline constexpr double AIShooterSteadyMoveGain = 1.6;
	/** A thrown attack's aim error against a shortbow's (collision combat: a knife or javelin is harder to place). */
	inline constexpr double ThrownSpread = 1.25;
	/**
	 * An aimed bolt or spray: the unit whose body is within this many metres of the aim point (the nearest) is the one
	 * it was aimed at, and jinks as it comes in.
	 */
	inline constexpr double AimedJinkReach = 0.75;
	inline constexpr double AIShooterMoveMargin = 0.5;
	inline constexpr double AIShooterKeepAway = 6.0;
	inline const TCHAR* const SteadyCardId = TEXT("steady");
	inline constexpr int32 JinkFloorEvasion = 8;
	/** Dazzled (double vision): aim error times this. */
	inline constexpr double DazzledSpreadScale = 2.0;
	/** Dazzled: this share of melee swings go wide. */
	inline constexpr int32 DazzledSwingMissPercent = 33;
	/** A missed shot flies this many times the attack's range before it falls. */
	inline constexpr double ShotOvershoot = 1.5;
	/** A shot that crosses cover (a low wall close to whoever it is about to strike) hits the cover this often. */
	inline constexpr int32 LowCoverBlockPercent = 50;
	/** A blast: units past half its radius take this share of the damage. */
	inline constexpr int32 BurstEdgePercent = 50;
	/** A fragment of shrapnel deals this share of the card's damage. */
	inline constexpr int32 ShrapnelPercent = 33;
	/**
	 * Melee precision: every point of situational accuracy (cards, Emboldened, Exposed, Marked, the Guardian's zone ...)
	 * changes a melee hit's damage by this many percent, between MeleePrecisionMin and MaxPercent. Ranged precision
	 * changes the aim error instead.
	 */
	inline constexpr int32 MeleePrecisionPercentPerPoint = 5;
	inline constexpr int32 MeleePrecisionMinPercent = 50;
	inline constexpr int32 MeleePrecisionMaxPercent = 150;
	/** Dodge (Rogue basic reaction): a hit is cut by proficiency + Agility modifier + this. */
	inline constexpr int32 DodgeFlatReduction = 1;
	/** Shield (Magus basic reaction): every hit until the Magus's next turn is cut by proficiency + Wits modifier + this. */
	inline constexpr int32 ShieldFlatReduction = 2;
	/** Read the Field (Warlord): a revealed intent's blow on the hero it named is cut by this. */
	inline constexpr int32 ReadTheFieldReduction = 3;
	/** The AI weighs damage to its own side this many times as heavily as damage to the enemy. */
	inline constexpr double FriendlyFireWeight = 1.5;
	/** How many casts the AI and the aim preview sample to judge an aimed card. */
	inline constexpr int32 AIPreviewCasts = 24;
	inline constexpr int32 UIPreviewCasts = 200;
	inline constexpr int32 MindSpikeMaxDiscards = 2;
	inline int32 CantripDice(int32 Level) { return 1 + (Level >= 5 ? 1 : 0) + (Level >= 11 ? 1 : 0); }
	inline int32 MindSpikeCardDice(int32 CardCost) { return CardCost > 1 ? CardCost : 1; }
	/** Uncommon +2, Rare +4, Legendary +6. */
	inline int32 MindSpikeTierBonus(int32 Tier) { return 2 * FMath::Clamp(Tier, 0, 3); }
	inline int32 MindSpikeRarityBonus(FName Rarity) { return MindSpikeTierBonus(RarityTier(Rarity)); }

	/** Attributes: modifier = (score - 10) / 2, rounded down. 8 -> -1, 9 -> -1, 10 -> 0, 17 -> +3. */
	ADVENTURINGSIM_API int32 AttributeModifier(int32 Score);

	/** Scaling by level / Accuracy: +2 at L1 rising to +6 at L17-20 (steps at 5, 9, 13, 17). */
	ADVENTURINGSIM_API int32 ProficiencyBonus(int32 Level);

	/** Heroes' power milestones (design doc, Level-ups): the basic attack makes 1 swing, +1 at levels 5, 11 and 17. */
	ADVENTURINGSIM_API int32 AttacksPerAction(int32 Level);

	/**
	 * Path bonus in weapon dice, once per turn: Steady Aim +2[W] at every level (tuning pass 4 cut it to +1[W]: the
	 * level 11 Marksman out-damaged every other hero by 40% or more; pass 14 put it back to +2[W] so a backliner is
	 * worth its slot against a fourth front-liner). Exploit Opening uses sneak dice instead: 0 here.
	 */
	ADVENTURINGSIM_API int32 PathBonusWeaponDice(ESimPath Path, int32 Level);
	/** Steady Aim's path bonus in weapon dice (deck-pass tuning round 2: 2 -> 1, Marksman damage per round +40-55% over the damage-dealer average). */
	inline constexpr int32 SteadyAimWeaponDice = 1;

	/**
	 * Exploit Opening sneak dice (tuning pass 10, replaced +1[W] / +2[W]): d6s added once per turn to a
	 * melee attack with an opening. 2d6, 3d6 from level 5, 4d6 from level 11 (playtest 1: back from pass 14's
	 * 3 / 4 / 5, when the opening shot erased a bandit and the kill hid the Assassin again).
	 * An ambush from Hidden adds 1d6 more.
	 * (Pass 10 first tried 1d6 / 2d6 / 3d6: at level 1 that equalled the shortsword's 1[W] and changed nothing.)
	 */
	ADVENTURINGSIM_API int32 SneakDice(int32 Level);
	/** Stalwart: the Guardian's extra HP, GuardianBonusHPBase + GuardianBonusHPPerLevel a level (playtest 1). */
	inline constexpr int32 GuardianBonusHPBase = 3;
	inline constexpr int32 GuardianBonusHPPerLevel = 1;
	inline int32 GuardianBonusHP(int32 Level) { return GuardianBonusHPBase + GuardianBonusHPPerLevel * Level; }
	/** Stalwart: the Guardian's extra Armor on top of its gear. */
	inline constexpr int32 GuardianBonusArmor = 1;
	/** Exploit Opening: a melee kill hides the Assassin (tuning pass 5). Off from playtest 1: Vanish is the card for it. */
	inline constexpr bool bKillHides = false;

	/**
	 * Righteous Smite: the most Faith one smite can take, one die per point. 1, 2 from level 5, 3 from
	 * level 11 (tuning batch 3: was 2 / 3 / 4; the Zealot sat near 90% of a pure DPS).
	 */
	ADVENTURINGSIM_API int32 PathEmpowerCap(int32 Level);
	/**
	 * Overchannel: the most extra Mana one damage spell can take, one die per point. 2, 3 from level 5,
	 * 4 from level 11 (an earlier pass cut 2 / 3 / 4 to 1 / 2 / 3 when the Evoker out-damaged every other damage path
	 * by 25 to 45%; pass 14 restored it, because a fourth front-liner beat the Magus it replaced in every swap).
	 */
	ADVENTURINGSIM_API int32 OverchannelCap(int32 Level);

	/**
	 * Answered Prayer (Mender): extra dice on every heal the Mender casts, of the heal's own die. 1, 2 from level 5,
	 * 3 from level 11 (the sneak dice steps). Tuning, 16-party run: the Mender healed less than the Zealot
	 * (1.7 against 2.0 a round in Boss fights) and Mender parties won 56% of Boss fights against 81%.
	 */
	ADVENTURINGSIM_API int32 MenderHealDice(int32 Level);

	/** Point buy: cost of one score (8:0 ... 14:7, 15:9). Returns -1 outside 8..15. */
	ADVENTURINGSIM_API int32 PointBuyCost(int32 Score);

	/** Hero HP: class base + 3 x Might modifier at L1, then growth + Might modifier per level. Never below 1. */
	ADVENTURINGSIM_API int32 HeroMaxHP(int32 ClassBaseHP, int32 ClassGrowth, int32 MightModifier, int32 Level);

	/**
	 * Enemy tiers: HP by tier and level, interpolated between the doc's L1 / L10 / L20 anchors. Minions are always 1.
	 * Boss anchors cut to 60 / 165 / 300 in tuning pass 6 (the level 1 captain fight averaged 14 rounds), then
	 * raised 20% to 72 / 198 / 360 in pass 10 (the Guardian's zone and Taunting Throw took Boss wins to 90%).
	 * Standard anchors raised to 15 / 37 / 62 in pass 17 (was the doc's 12 / 30 / 50): Haste and the Evoker's area
	 * spells ended Standard fights in 3.7 rounds.
	 */
	ADVENTURINGSIM_API int32 TierMaxHP(ESimTier Tier, int32 Level);

	/**
	 * Enemy damage scaling (tuning pass 1): monsters add this to every damage roll on top of their
	 * governing modifier, so their threat keeps pace with hero HP growth.
	 * Minion: (L-1)/2. Standard: 4 + (L-1) (pass 17; pass 16 made it 3, pass 14 2, from 1 + (L-1)). Elite: 2 + 5(L-1)/4 (pass 17; 1 from tuning passes 3 and 6).
	 * Boss: 9 + 5(L-1)/4 (pass 18, the Evoker's big spells became Rare and Legendary; pass 17 had 10 after Haste, Charm and those spells: 8 gave 82% Mix Boss wins). Before that 8 + 5(L-1)/4 (pass 15, after the cross-class combos: 6 gave 80% Boss wins; pass 14 after the backline pass: 4 gave 84%). Before that 4 + 5(L-1)/4 (passes 12 and 13 went to 5 + 5(L-1)/4 for the old Warrior and Rogue parties: Boss wins
	 * sat at 88 to 90% after the Guardian's zone and Taunting Throw. The one-of-each Magus and Cleric parties won
	 * only 56% at +5, so it went back to +3; the Mender's heal dice took that to 76%, so +4). Placeholder numbers.
	 */
	ADVENTURINGSIM_API int32 TierDamageBonus(ESimTier Tier, int32 Level);

	/** Armor and Evasion: Evasion = 10 + Agility modifier + armor adjustment (+ shield or other bonuses). */
	ADVENTURINGSIM_API int32 Evasion(int32 AgilityModifier, int32 ArmorEvasionAdjust, int32 OtherBonus = 0);

	/** Accuracy: proficiency + governing attribute modifier + gear. */
	ADVENTURINGSIM_API int32 Accuracy(int32 Level, int32 GoverningModifier, int32 GearBonus = 0);

	/** Tempo (Agility meta bonus): speed in metres = base + 1.5 m per 2 points of Agility modifier - armor penalty, at least 1.5 m. */
	ADVENTURINGSIM_API double Speed(double BaseSpeed, int32 AgilityModifier, double ArmorMovePenalty);

	/** Tempo: initiative bonus = Agility modifier - armor penalty. Initiative itself is d20 + this. */
	ADVENTURINGSIM_API int32 InitiativeBonus(int32 AgilityModifier, int32 ArmorInitiativePenalty);

	/** Fortune (Luck meta bonus): lowest natural roll that crits. 20 by default, 19 at Luck +2, 18 at Luck +4. */
	/** Crit chance in percent: BaseCritPercent, +PercentPerPoint for every 2 points of positive Luck. */
	ADVENTURINGSIM_API int32 CritChance(int32 LuckModifier);

	/** Warrior Fury actions (tuning pass 7): Fury spent. */
	constexpr int32 FuryActionCost = 4; // was 3: Fury income paid for a Fury action nearly every round (tuning pass 8)
	/** Stand Fast (the Warlord's Fury action) costs more (tuning batch 3: the Warlord out-survived the Guardian by 2-3 fights at L5). */
	constexpr int32 StandFastFuryCost = 5;
	inline int32 FuryActionCostFor(ESimPath Path) { return Path == ESimPath::BattleCommand ? StandFastFuryCost : FuryActionCost; }
	/**
	 * Protective Instinct's Fury action (tuning pass 9, replaced Iron Hide): plays this card's effects at
	 * an enemy without using a hand card or an action slot.
	 */
	inline const TCHAR* const TauntingThrowCardId = TEXT("taunting_throw");

	// ---- Third subclasses (design doc, Third subclasses: Warlord, Trickster, Oracle) ----
	/** Battle Command: how far the commanded ally can be from the Warlord, in metres. */
	inline constexpr double BattleCommandRange = 6.0;
	/** Battle Command: the commanded swing gets the ally's path bonus (sneak dice, Steady Aim). Off from tuning batch 3:
	 *  with Stand Fast the Warlord out-survived the Guardian by 2-3 fights at L5. */
	inline constexpr bool bBattleCommandPathBonus = false;
	/** Read the Field: enemies within this many metres of a Warlord commit their intents revealed. */
	inline constexpr double ReadTheFieldRange = 9.0;
	/** Read the Field: Evasion the hero a revealed intent aims at gets against that attack. */
	inline constexpr int32 ReadTheFieldEvasion = 2;
	/** The Warlord's Fury action (an Ally card, "pool": "path"): Emboldened and Pressed for the ally's next turn. */
	inline const TCHAR* const PressTheAttackCardId = TEXT("press_the_attack");
	/** Sleight (batch 5): the Trickster opens every fight Hidden, like the Assassin. */
	inline constexpr bool bTricksterStartsHidden = true;
	/** Sleight (batch 5): the Trickster's AI keeps level with the front line until it engages, like the Assassin's. */
	inline constexpr bool bTricksterKeepsBack = true;
	/** The Trickster's basic action: steal a card from an adjacent enemy's hand. */
	inline const TCHAR* const FilchCardId = TEXT("filch");
	/** Sleight: d6s the Trickster's first weapon hit on an enemy each turn adds. The Assassin's sneak dice (without its
	 *  Hidden or set-up extras) when the hit breaks a plan, one fewer (at least 1) when the enemy has already acted. */
	inline constexpr int32 SleightDiceCut = 1; // batch 5: with the Trickster no longer dying on round 1 it out-damaged the Assassin
	inline int32 SleightDice(int32 Level, bool bBreaksPlan) { return FMath::Max(1, (bBreaksPlan ? SneakDice(Level) : SneakDice(Level) - 1) - SleightDiceCut); }
	/** Decoy Double: Evasion it gets on top of the Trickster's, and extra turns of Taunted a boss gets (both its turns). */
	inline constexpr int32 IllusionEvasionBonus = 2;
	/** Rob Blind and Sleight: the most steals their extra dice count (1d6 per steal this fight). */
	inline constexpr int32 RobBlindStealCap = 3;
	/** A broken plan (Sleight, Sabotage): turns of Dazzled (a boss gets one more, for its second turn). */
	inline constexpr int32 SleightDazzleTurns = 1;
	// ---- Class roles rework (class roles doc, build step 4) ----
	/** Initiative shifts: the Mender acts after the damage (responsive), the Oracle before it (preventive). */
	inline constexpr int32 MenderInitiativeShift = -2;
	inline constexpr int32 OracleInitiativeShift = 2;
	/** Uses per fight on the extra-attack steps: 1 at L1, 2 at L5, 3 at L11, 4 at L17. Divine Boost and Warding Prayer. */
	inline int32 LevelStepUses(int32 Level) { return 1 + (Level >= 5 ? 1 : 0) + (Level >= 11 ? 1 : 0) + (Level >= 17 ? 1 : 0); }
	inline int32 DivineBoostUses(int32 Level) { return LevelStepUses(Level); }
	inline int32 WardingPrayerUses(int32 Level) { return LevelStepUses(Level); }
	/**
	 * Divine Boost (Mender): spent on a heal whose target is missing at least this share (percent) of the boosted
	 * heal's average, or on any Redemption. Leftover uses double the dice of the Mender's after-battle prayers.
	 */
	inline constexpr int32 DivineBoostMinUsePercent = 90;
	/** The Mender draws (reveals) this many more cards in the after-battle recovery phase. */
	inline constexpr int32 MenderRecoveryExtraCards = 2;
	/** Foretell (Oracle basic action, a primary): bank a heal card from hand. 1 banked, 2 from level 5. */
	inline const TCHAR* const ForetellCardId = TEXT("foretell");
	inline int32 ForetellMax(int32 Level) { return 2; } // 2 from L1 (batch 5; was 1, 2 from L5)
	/** A foretold heal rolls its dice this many times (batch 5: 2; the doc's single roll left the Oracle far behind the Mender). */
	inline constexpr int32 ForetellDiceRolls = 2; // Sam, 2026-11-29: back to 2 (batch 6 had 3)
	/** Warding Prayer (Oracle): its heal adds proficiency + Spirit on top of the card (batch 5). */
	inline constexpr bool bWardingPrayerBonus = true;
	/** The AI foretells only while no ally is below this percent of max HP (below it, it heals now instead). */
	inline constexpr int32 ForetellAIHealthyPercent = 75; // batch 5: was 60, bank more often
	/** Premonition (Oracle): extra cards in the opening hand, to cover cards banked by Foretell that may never fire. */
	inline constexpr int32 PremonitionOpeningCards = 1; // Sam, 2026-11-29: +1 (batch 5 tried +2); per-turn draws are not allowed
	/** Stand Fast (Warlord Fury action): enemies next to the covered ally are Taunted toward the Warlord if it is this close to the ally. */
	inline const TCHAR* const StandFastCardId = TEXT("stand_fast");
	inline constexpr double StandFastTauntRange = 4.5;
	/** Zealot: a Holy weapon hit heals the most wounded ally within this many metres for ZealotHolyHealPercent of the Holy damage, once per turn. */
	inline constexpr double ZealotHolyHealRange = 6.0;
	/** Deck-pass tuning round 3: 50 -> 100 (Zealot healer cells sat 4 fights under the Mender's at level 5). */
	inline constexpr int32 ZealotHolyHealPercent = 100;

	// ---- Esper and Godtouched (class roles doc, build steps 5 and 6) ----
	/** Kinetic Momentum: the top of the Force range per 1.5 m a pushed unit couldn't move. (Tuning batch 3 tried d8 with Hurl 1d10:
	 *  no change in median fights, so the doc's numbers stand; the Esper's gap is structural, see the batch 3 report.) */
	inline constexpr int32 KineticMomentumDie = 8;
	/**
	 * Kinetic Momentum's always-on payoff (batch 4, the Overchannel / Binding Weave slot): every Force spell the Esper
	 * lands that doesn't push already pushes its target EsperForcePush metres, so collisions happen, and a unit Kinetic
	 * Momentum hurts is Exposed for EsperSlamExposeTurns turns. Its Force spells also add EsperForceDicePerStep dice at
	 * levels 5, 11 and 17 (SpellLevelSteps): it has no Mana sink, and its 1-attack spells fell behind the 2-swing basic
	 * attack at level 5.
	 */
	inline constexpr double EsperForcePush = 1.5;
	inline constexpr int32 EsperSlamExposeTurns = 1;
	inline constexpr int32 EsperForceDicePerStep = 2;
	/** The Esper's Force spell hits Expose like the Evoker's damage spells (batch 4 tuning: without it the Esper matched the
	 *  Evoker's damage but not its party's, since Exposed is what pays the front line). */
	inline constexpr bool bEsperForceExposes = true;
	/** The Esper's cantrip: spell attack, 1d10 + Wits Force within 5 (CantripDice: 2d10 at 5, 3d10 at 11; batch 7 raised the d8), push 1 on a hit. */
	inline const TCHAR* const HurlCardId = TEXT("hurl");
	/** The Godtouched's cantrip (replaces Chaotic Bolt): heal an ally or smite an enemy within 4; SuddenGraceBothPercent
	 *  of the time it does both (the other half lands on the nearest enemy / most wounded ally in reach). */
	inline const TCHAR* const SuddenGraceCardId = TEXT("sudden_grace");
	inline constexpr int32 SuddenGraceBothPercent = 33;
	/** Godtouched: extra copies of each ally-healing Cleric card in its draw pile. 0: batch 3 tried 2 with no change in
	 *  median fights; kept as a lever. */
	inline constexpr int32 GodtouchedHealCopies = 0;
	inline constexpr double SuddenGraceRange = 6.0;
	/** Holy surge (Godtouched, on a Wild Surge): heal the most wounded ally, grant Guard, cleanse a condition, or a Holy
	 *  burst around the caster, each 1-6 + Spirit, within this many metres (the burst: HolySurgeBurstRadius). */
	inline constexpr double HolySurgeRange = 6.0;
	inline constexpr double HolySurgeBurstRadius = 1.5;

	/** The Oracle's basic action: bank another omen. */
	inline const TCHAR* const AuguryCardId = TEXT("augury");
	/** Forewarn: omens rolled at the start of each round, the most an Oracle can hold, and how far its reaction reaches. */
	/** 1 a round (Sam, 2026-11-28; was 2). Spending one on Forewarn costs the Oracle's reaction (SimRules). */
	inline constexpr int32 ForewarnOmens = 1;
	inline constexpr int32 OmenMax = 3;
	inline constexpr double ForewarnRange = 9.0;
	/**
	 * Forewarn (Sam, 2026-12-01): the Oracle commits an omen before a blow is made, enemy or ally. The whole blow (the
	 * target's jink, the swing or shot, the crit roll and the damage roll) is then made this many extra times, and the
	 * one worst for the enemy is kept: the miss, or else the lowest damage on an enemy's blow; the hardest hit on an
	 * ally's. 1 extra at levels 1-5, 2 at 6-10, 3 from 11.
	 */
	ADVENTURINGSIM_API int32 ForewarnExtraRolls(int32 OracleLevel);
	/**
	 * Forewarn redesign (Sam, 2026-12-03): the Oracle spends an omen as its reaction when an enemy attacks one of its
	 * side, and the blow's aim is pushed off. A swing lands as if the ally had sidestepped this far; a shot or throw
	 * veers this many degrees. The blow can still find someone else in the line. (ForewarnExtraRolls is no longer used.)
	 */
	inline constexpr double ForewarnSidestepMetres = 1.0;
	inline constexpr double ForewarnVeerDegrees = 10.0;
	/** The random stream a kept blow's damage is rolled on (its seed is drawn when the blow is made). */
	inline constexpr uint64 ForewarnDamageStream = 29;

	/** Brace (basic quick action): Guard gained. */
	ADVENTURINGSIM_API int32 BraceGuard(int32 Proficiency);

	/**
	 * Hit and damage: damage after Armor (reduced by Piercing), at least 1 on a hit. Armor stops at most two thirds
	 * of a hit (tuning pass 8: armored duels such as a lone Guardian against the captain ground past 30 rounds).
	 */
	ADVENTURINGSIM_API int32 MitigatedDamage(int32 RawDamage, int32 Armor, int32 Piercing);

	/** Default speed by size when a race or template doesn't set one. */
	ADVENTURINGSIM_API double DefaultSpeedForSize(ESimSize Size);

	// ---- Deck rework for collision combat (Sam, 2026-12-02): statuses and card mechanics ----

	/** Blinded with no magnitude: this many points less accuracy. */
	inline constexpr int32 BlindedDefaultPenalty = 3;
	/** Volatile (Pyre): a unit that drops while Volatile bursts, Magnitude Fire to everyone within this, friends too. */
	inline constexpr double VolatileRadius = 3.0;

	// ---- Enchanter cards (Sam, 2026-12-02) ----

	/** Mind Shatter: at most this many hindering statuses on the target add to its damage. */
	inline constexpr int32 MindShatterStatusCap = 3;
	/** Mental Atrophy's Rare: the rot leaps to the nearest enemy of its source within this (edge to edge) when its host drops. */
	inline constexpr double AtrophySpreadRadius = 3.0;
	/** Brain Rot: a unit with a weakening Atrophy deals this many percent less damage. */
	inline constexpr int32 BrainRotPercent = 25;
	/** Displacement: a swapped unit that doesn't fit where it lands is nudged at most this far to a spot it can stand. */
	inline constexpr double SwapNudgeMetres = 1.5;
	/** Magic Missile: a target that can slip blows (FSimUnit jink) slips a dart this often per metre of jink, at most MissileEvadeMaxPercent. */
	inline constexpr int32 MissileEvadePercentPerMetre = 40;
	inline constexpr int32 MissileEvadeMaxPercent = 40;
	/** Missiles "split": each dart that lands sends this share of its damage on to the nearest other enemy within SplitRadius. */
	inline constexpr int32 MissileSplitPercent = 50;
	inline constexpr double MissileSplitRadius = 3.0;
	/** Blinded: percent of melee swings that go wide per point of its penalty. */
	inline constexpr int32 BlindedSwingMissPercentPerPoint = 5;
	/** Sundered with no magnitude given: Armor lost. */
	inline constexpr int32 SunderedDefaultArmor = 2;
	/** Push (slam): falling this far short of the push counts as slamming into something. */
	inline constexpr double SlamShortfall = 0.25;
}
