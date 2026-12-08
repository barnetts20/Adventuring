// Adventuring - headless rules core.

#include "SimCards.h"

#include "Misc/ScopeExit.h"

#include "SimCardDefs.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimDelivery.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimPathfinding.h"
#include "SimRules.h"
#include "SimState.h"
#include "SimUnit.h"

namespace SimCards
{
	ESimLoadout CardLoadout(const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card)
	{
		if (Card.Tags.Contains(FName(TEXT("Spell"))))
		{
			return ESimLoadout::Primary;
		}
		const FSimWeaponDef* Ranged = SimCombatMath::RangedWeapon(Content, Actor);
		const bool bHasMelee = SimCombatMath::MeleeWeapon(Content, Actor) != nullptr;
		if (EnumHasAnyFlags(Card.RequiresWeapon, ESimWeaponTags::Ranged))
		{
			return Ranged && Ranged->IsRanged() ? ESimLoadout::Ranged : ESimLoadout::Primary; // CanPlayNow refuses it without a bow
		}
		if (Card.Delivery.Kind == ESimDeliveryKind::Shot || (!Card.Delivery.HasDelivery() && Card.Tags.Contains(FName(TEXT("Ranged")))))
		{
			// A ranged card that doesn't insist on a bow: a bow or a javelin both serve; without either it is thrown
			// from the hand as before (FSimAttackMods::bThrown).
			return Ranged ? ESimLoadout::Ranged : ESimLoadout::Primary;
		}
		const bool bThrowCard = Card.Delivery.Kind == ESimDeliveryKind::Throw || EnumHasAnyFlags(Card.RequiresWeapon, ESimWeaponTags::Thrown);
		if (bThrowCard)
		{
			if (Ranged && !Ranged->IsRanged() && Ranged->HasTag(ESimWeaponTags::Thrown))
			{
				return ESimLoadout::Ranged;
			}
			return bHasMelee ? ESimLoadout::Melee : ESimLoadout::Primary;
		}
		if (Card.Delivery.Kind == ESimDeliveryKind::Swing || Card.RangeKind == ESimCardRange::Melee
			|| EnumHasAnyFlags(Card.RequiresWeapon, ESimWeaponTags::Shield | ESimWeaponTags::Light | ESimWeaponTags::Heavy | ESimWeaponTags::Reach | ESimWeaponTags::Finesse))
		{
			return bHasMelee ? ESimLoadout::Melee : ESimLoadout::Primary;
		}
		return ESimLoadout::Primary;
	}
}

namespace
{
	/** What earlier Attack effects of the card did to one target. */
	struct FSimCardHitContext
	{
		bool bAttacked = false;
		bool bHit = false;
		bool bCrit = false;
		int32 Roll = 0;
	};

	bool CardIsEnemyOf(const FSimUnit& Actor, const FSimUnit& Other)
	{
		return Other.Team != Actor.Team && Other.Team != ESimTeam::Neutral;
	}

	/** Effects aimed at the player or its allies read the card's combined attack results. */
	bool CardEffectUsesCombinedContext(const FSimCardEffect& Effect)
	{
		return Effect.Who == ESimEffectWho::Self || Effect.Who == ESimEffectWho::AlliesNearSelf;
	}

	double CardReach(const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card)
	{
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Actor, SimCards::CardLoadout(Content, Actor, Card));
		switch (Card.RangeKind)
		{
		case ESimCardRange::Weapon: return Profile.IsValid() ? Profile.Range : SimGeo::MeleeReach;
		case ESimCardRange::Melee:  return (Profile.IsValid() && !Profile.bRanged) ? Profile.Range : SimGeo::MeleeReach;
		case ESimCardRange::Fixed:  return Card.Range;
		default:                    return SimGeo::MeleeReach;
		}
	}

	/**
	 * How far Unit is from an area's centre: edge to edge from the centre unit when the area is on a unit, else from
	 * Unit's edge to the point.
	 */
	double CardAreaGap(const FSimUnit* CentreUnit, const FSimPos& Point, const FSimUnit& Unit)
	{
		return CentreUnit ? SimGeo::Gap(*CentreUnit, Unit) : SimGeo::GapToPoint(Unit, Point);
	}

	bool CardUnitInRange(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card, const FSimUnit& Target)
	{
		// A downed hero is only in reach of a Redemption heal (ValidateTarget checks that before asking).
		if (!Target.IsAlive() && !SimRules::CanRedeem(State, Actor, Target))
		{
			return false;
		}
		if (Card.Target == ESimCardTarget::Enemy && Card.IsAttack() && Card.RangeKind == ESimCardRange::Weapon)
		{
			return SimCombatMath::CanAttackFrom(State, SimCombatMath::GetAttackProfile(Content, Actor, SimCards::CardLoadout(Content, Actor, Card)), Actor, Actor.Position, Target);
		}

		const double Gap = SimGeo::Gap(Actor, Target);
		if (!SimGeo::Within(Gap, CardReach(Content, Actor, Card)))
		{
			return false;
		}
		const bool bAdjacent = SimGeo::Within(Gap, SimGeo::MeleeReach);
		if (!bAdjacent && !SimCombatMath::HasLineOfSight(State.Grid, Actor.Position, Target.Position))
		{
			return false;
		}
		if (CardIsEnemyOf(Actor, Target) && Target.HasStatus(ESimStatus::Hidden) && !bAdjacent)
		{
			return false;
		}
		return true;
	}

	const FSimCardEffect* CardFindMoveEffect(const FSimCardDef& Card)
	{
		return Card.Effects.FindByPredicate([](const FSimCardEffect& Effect) { return Effect.Type == ESimEffectType::Move; });
	}

	bool CardValidateMoveDestination(const FSimState& State, const FSimUnit& Actor, const FSimCardEffect& Move, const FSimPos& Tile, FString& OutError)
	{
		if (Actor.HasStatus(ESimStatus::Rooted))
		{
			OutError = FString::Printf(TEXT("%s is Rooted"), *Actor.Name);
			return false;
		}
		if (Tile == Actor.Position)
		{
			OutError = TEXT("already standing there");
			return false;
		}
		if (!SimPathfinding::CanEndOn(State, Actor, Tile))
		{
			OutError = FString::Printf(TEXT("can't end at %s"), *Tile.ToString());
			return false;
		}
		if (Move.bJump)
		{
			if (SimGeo::Distance(Actor.Position, Tile) > Move.Distance + SimGeo::Epsilon)
			{
				OutError = FString::Printf(TEXT("jump is limited to %s"), *SimGeo::Metres(Move.Distance));
				return false;
			}
			return true;
		}

		FSimPathMap Map;
		SimPathfinding::BuildPathMap(State, Actor, Move.Distance, Map);
		if (!Map.IsReachable(Tile))
		{
			OutError = FString::Printf(TEXT("%s is not reachable within %s"), *Tile.ToString(), *SimGeo::Metres(Move.Distance));
			return false;
		}
		return true;
	}

	/** Where an aimed card is aimed: its tile, its target unit's centre, or (Self: a Nova) the caster. */
	FSimPos CardAimPoint(const FSimState& State, const FSimUnit& Actor, const FSimCardDef& Card, int32 TargetId, const FSimPos& Tile)
	{
		if (Card.Target == ESimCardTarget::Tile)
		{
			return Tile;
		}
		if (Card.Target == ESimCardTarget::Self)
		{
			return Actor.Position;
		}
		const FSimUnit* Target = State.FindUnit(TargetId);
		return Target ? Target->Position : (Tile.IsSet() ? Tile : Actor.Position);
	}

	FSimPos CardCenter(const FSimState& State, int32 TargetId, const FSimPos& Tile)
	{
		const FSimUnit* Target = State.FindUnit(TargetId);
		return Target ? Target->Position : Tile;
	}

	bool CardConditionHolds(const FSimCardCondition& Condition, const FSimCardHitContext& Context, const FSimUnit* Target,
		const FSimUnit* Actor = nullptr)
	{
		switch (Condition.Type)
		{
		case ESimConditionType::TargetWithin:      return Target && Actor && SimGeo::Within(SimGeo::Gap(*Actor, *Target), double(Condition.Value));
		case ESimConditionType::Always:            return true;
		case ESimConditionType::OnHit:             return Context.bHit;
		case ESimConditionType::OnMiss:            return Context.bAttacked && !Context.bHit;
		case ESimConditionType::OnCrit:            return Context.bCrit;
		case ESimConditionType::RollAtLeast:       return Context.bAttacked && Context.Roll >= Condition.Value;
		case ESimConditionType::TargetHasStatus:   return Target && Target->HasStatus(Condition.Status);
		case ESimConditionType::TargetLacksStatus: return Target && !Target->HasStatus(Condition.Status);
		case ESimConditionType::TargetBloodied:    return Target && Target->IsAlive() && Target->IsBloodied();
		default:                                   return false;
		}
	}

	bool CardIsSpell(const FSimCardDef& Card)
	{
		return Card.Tags.Contains(FName(TEXT("Spell")));
	}

	/** A heal aimed at one ally (Cure Wounds, Mending Word): what Redemption can bring a downed hero back with. */
	bool IsSingleTargetHeal(const FSimCardDef& Card)
	{
		if ((Card.Target != ESimCardTarget::Ally && Card.Target != ESimCardTarget::AllyOrSelf)
			|| Card.HasEffect(ESimEffectType::Attack) || Card.HasEffect(ESimEffectType::Damage))
		{
			return false;
		}
		return Card.Effects.ContainsByPredicate([](const FSimCardEffect& Effect) { return Effect.Type == ESimEffectType::Heal && Effect.Who == ESimEffectWho::Target; });
	}

	int32 CardAlliesNear(const FSimState& State, const FSimUnit& Actor, double Radius);

	/** A GainResource effect's amount: per ally near (Hold Formation), capped by MaxAmount. */
	int32 CardResourceGain(const FSimState& State, const FSimUnit& Actor, const FSimCardEffect& Effect)
	{
		int32 Gain = Effect.bPerAllyNear ? Effect.Amount * CardAlliesNear(State, Actor, Effect.Radius) : Effect.Amount;
		return Effect.MaxAmount > 0 ? FMath::Min(Gain, Effect.MaxAmount) : Gain;
	}

	/** Other living allies (not illusions) within Radius of Actor: Hold Formation's Fury. */
	int32 CardAlliesNear(const FSimState& State, const FSimUnit& Actor, double Radius)
	{
		int32 Count = 0;
		for (const FSimUnit& Unit : State.Units)
		{
			Count += Unit.Id != Actor.Id && Unit.Team == Actor.Team && Unit.IsAlive() && !Unit.bIllusion
				&& SimGeo::Within(SimGeo::Gap(Unit, Actor), Radius) ? 1 : 0;
		}
		return Count;
	}

	/** Holy, Fire, Frost or Lightning by tag, else Arcane for a spell, else Weapon. */
	ESimDamageKind CardDamageKind(const FSimCardDef& Card)
	{
		static const FName Holy(TEXT("Holy")), Fire(TEXT("Fire")), Frost(TEXT("Frost")), Lightning(TEXT("Lightning")), Psychic(TEXT("Psychic"));
		if (Card.Tags.Contains(Holy))      { return ESimDamageKind::Holy; }
		if (Card.Tags.Contains(Fire))      { return ESimDamageKind::Fire; }
		if (Card.Tags.Contains(Frost))     { return ESimDamageKind::Frost; }
		if (Card.Tags.Contains(Lightning)) { return ESimDamageKind::Lightning; }
		if (Card.Tags.Contains(Psychic))   { return ESimDamageKind::Psychic; }
		if (Card.Tags.Contains(FName(TEXT("Force")))) { return ESimDamageKind::Force; }
		return CardIsSpell(Card) ? ESimDamageKind::Arcane : ESimDamageKind::Weapon;
	}

	bool CardIsEnemyControl(ESimStatus Status)
	{
		return Status == ESimStatus::Slowed || Status == ESimStatus::Rooted || Status == ESimStatus::Stunned
			|| Status == ESimStatus::Silenced || Status == ESimStatus::Marked || Status == ESimStatus::Asleep
			|| Status == ESimStatus::Polymorphed || Status == ESimStatus::Dazzled || Status == ESimStatus::Sapped
			|| Status == ESimStatus::Charmed || Status == ESimStatus::Confused || Status == ESimStatus::Blinded
			|| Status == ESimStatus::Sundered;
	}

	/** Statuses a unit wants on itself (the rest hurt or hinder it). */
	bool CardIsHelpfulStatus(ESimStatus Status)
	{
		return Status == ESimStatus::Hidden || Status == ESimStatus::Images || Status == ESimStatus::Hasted || Status == ESimStatus::Emboldened
			|| Status == ESimStatus::Pressed || Status == ESimStatus::SixthSense || Status == ESimStatus::Covered || Status == ESimStatus::Braced
			|| Status == ESimStatus::Reflecting || Status == ESimStatus::Warded || Status == ESimStatus::Mending || Status == ESimStatus::Sheltered
			|| Status == ESimStatus::Aegis || Status == ESimStatus::Destined || Status == ESimStatus::Deflecting
			|| Status == ESimStatus::Holding || Status == ESimStatus::Spurred || Status == ESimStatus::Momentum
			|| Status == ESimStatus::Riposting || Status == ESimStatus::Counterspelling || Status == ESimStatus::Watchful;
	}

	/** Rob Blind: extra dice from the actor's steals this fight. */
	int32 CardStealDice(const FSimUnit& Actor, const FSimCardEffect& Effect)
	{
		return Effect.ValuePerSteal * FMath::Min(Actor.StealsThisFight, SimFormulas::RobBlindStealCap);
	}

	/** Mind Shatter: extra steps for each hindering status already on the target. */
	int32 CardStatusDice(const FSimCardEffect& Effect, const FSimUnit& Target)
	{
		if (Effect.ValuePerStatus <= 0)
		{
			return 0;
		}
		int32 Hindering = 0;
		for (const FSimStatusInstance& Instance : Target.Statuses)
		{
			Hindering += CardIsHelpfulStatus(Instance.Status) ? 0 : 1;
		}
		return Effect.ValuePerStatus * FMath::Min(Hindering, SimFormulas::MindShatterStatusCap);
	}

	/** Enemies of Side within melee reach of a unit of Radius standing at Pos, leaving out two units (the swappers). */
	int32 CardFoesInReach(const FSimState& State, ESimTeam Side, const FSimPos& Pos, double Radius, int32 SkipA, int32 SkipB)
	{
		int32 Count = 0;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.Id != SkipA && Unit.Id != SkipB && Unit.IsAlive() && !Unit.LosesTurns() && Unit.Team != Side && Unit.Team != ESimTeam::Neutral
				&& SimGeo::Within(SimGeo::Gap(Pos, Radius, Unit.Position, Unit.Radius), SimGeo::MeleeReach))
			{
				++Count;
			}
		}
		return Count;
	}


	FSimAttackMods CardAttackMods(const FSimCardDef& Card, const FSimCardEffect& Effect, int32 ExtraSteps = 0)
	{
		FSimAttackMods Mods;
		Mods.bSpell = CardIsSpell(Card);
		Mods.bThrown = Card.Delivery.Kind == ESimDeliveryKind::Throw
			|| (!Card.Delivery.HasDelivery() && !Mods.bSpell && Card.Tags.Contains(FName(TEXT("Ranged"))));
		Mods.Kind = CardDamageKind(Card);
		Mods.Weapon = Effect.Weapon;
		Mods.Extra = Effect.Value;
		Mods.Accuracy = Effect.Accuracy;
		Mods.Piercing = Effect.Piercing;
		Mods.bAddDamageBonus = Effect.bAddModifier;
		Mods.bHalfDamage = Effect.bHalfDamage;
		Mods.bExtraAddsDamageBonus = Effect.bValueAddModifier;
		Mods.bUseOmen = Effect.bUseOmen;
		Mods.bIgnoreGuard = Effect.bIgnoreGuard;
		// A weapon shot card's own steadiness (Precise Shot 0.3, Power Shot 1.5) and its disregard for cover.
		Mods.SpreadScale = Card.Delivery.IsWeaponDirect() ? Card.Delivery.Spread : 1.0;
		Mods.bIgnoreCover = Card.Delivery.bIgnoreCover;
		// Collision combat: an area (a blast, a cleave's arc, everything around you) already reached who it lands on.
		Mods.bContact = Effect.Who != ESimEffectWho::Target && Effect.Who != ESimEffectWho::Self;
		if (ExtraSteps > 0 && Mods.Extra.IsRolled())
		{
			Mods.Extra += Effect.StepRange() * ExtraSteps;
		}
		return Mods;
	}

	/** A push or pull too short to count as a slam: rounding, not a wall. */
	constexpr double CardSlamThreshold = 0.25;

	/**
	 * Slides Target straight away from (push) or toward (pull) the actor, up to Distance metres, stopping where its
	 * footprint would touch a wall, a low wall or another unit (the actor included). Returns where it stops and the
	 * metres it falls short; OutBlockerId is the unit it ran into, if any.
	 */
	FSimPos CardSlide(const FSimState& State, const FSimUnit& Actor, const FSimUnit& Target, double Distance, bool bPush,
		double& OutShortfall, int32& OutBlockerId, const FSimPos& Origin = FSimPos::Unset())
	{
		OutShortfall = 0.0;
		OutBlockerId = INDEX_NONE;
		// Away from the actor, or from where a blast went off (Meteor).
		FSimPos Direction = SimGeo::Direction(Origin.IsSet() ? Origin : Actor.Position, Target.Position);
		if (Direction.IsZero())
		{
			Direction = Actor.Facing.IsZero() ? FSimPos(1.0, 0.0) : Actor.Facing.Normal();
		}
		if (!bPush)
		{
			Direction = -Direction;
		}
		const FSimPos Start = Target.Position;
		const FSimPos End = Start + Direction * Distance;
		const int32 Count = SimGeo::SampleCount(Start, End, 0.05);
		FSimPos Position = Start;
		for (int32 Index = 1; Index <= Count; ++Index)
		{
			const FSimPos Next = SimGeo::Lerp(Start, End, double(Index) / Count);
			bool bBlocked = !State.Grid.IsCircleClear(Next, Target.Radius);
			if (!bBlocked)
			{
				for (const FSimUnit& Other : State.Units)
				{
					if (Other.Id != Target.Id && Other.IsAlive() && SimGeo::Overlaps(Next, Target.Radius, Other.Position, Other.Radius))
					{
						bBlocked = true;
						OutBlockerId = Other.Id;
						break;
					}
				}
			}
			if (bBlocked)
			{
				OutShortfall = Distance - SimGeo::Distance(Start, Position);
				return Position;
			}
			Position = Next;
		}
		return End;
	}

	/** Push (straight away) or pull (toward the actor), stopping at walls, units and the actor. */
	void CardForcedStep(FSimState& State, int32 ActorId, int32 TargetId, double Distance, bool bPush, TArray<FSimEvent>& OutEvents,
		const FSimPos& Origin = FSimPos::Unset(), ESimStatus SlamStatus = ESimStatus::Count, int32 SlamDuration = 1,
		const FSimRange& SlamDamage = FSimRange(), ESimDamageKind SlamKind = ESimDamageKind::Force)
	{
		const FSimUnit* Actor = State.FindUnit(ActorId);
		const FSimUnit* Target = State.FindUnit(TargetId);
		if (!Actor || !Target || !Target->IsAlive() || TargetId == ActorId || Distance <= 0.0)
		{
			return;
		}

		double Shortfall = 0.0;
		int32 BlockerId = INDEX_NONE;
		const FSimPos Position = CardSlide(State, *Actor, *Target, Distance, bPush, Shortfall, BlockerId, Origin);
		if (Shortfall < CardSlamThreshold)
		{
			BlockerId = INDEX_NONE;
		}
		const bool bMomentum = bPush && Actor->Path == ESimPath::KineticMomentum && Shortfall >= CardSlamThreshold;
		SimRules::PlaceUnit(State, ActorId, TargetId, Position, OutEvents);
		// Pinned (Ballista Bolt, Pinning Shot's Rare): slammed into something, it is held there.
		if (SlamStatus != ESimStatus::Count && Shortfall >= SimFormulas::SlamShortfall)
		{
			const FSimUnit* Slammed = State.FindUnit(TargetId);
			if (Slammed && Slammed->IsAlive())
			{
				SimRules::ApplyStatus(State, TargetId, SlamStatus, SlamDuration, ActorId, 0, OutEvents);
			}
			Actor = State.FindUnit(ActorId);
			if (!Actor)
			{
				return;
			}
		}
		const double BlockedSteps = Shortfall / SimGeo::TileSize;
		// The card's own slam (Fling): its damage per 1.5 m short, to it and to what it hit, for anyone who plays it.
		if (bPush && SlamDamage.IsPositive() && Shortfall >= CardSlamThreshold)
		{
			const int32 SlamIds[] = { TargetId, BlockerId };
			for (const int32 HitId : SlamIds)
			{
				const FSimUnit* Hit = State.FindUnit(HitId);
				if (Hit && Hit->IsAlive() && !State.bCombatOver)
				{
					const int32 Raw = SimCombatMath::TypedDamage(*Hit, SlamKind, (SlamDamage * BlockedSteps).RollWhole(State.CombatRng));
					SimRules::DealDamage(State, ActorId, HitId, Raw, 0, false, false, OutEvents);
				}
			}
			Actor = State.FindUnit(ActorId);
			if (!Actor)
			{
				return;
			}
		}
		if (!bMomentum)
		{
			return;
		}
		// Kinetic Momentum (Esper): 1-8 Force per 1.5 m it couldn't move (fractions count), to it and to the unit it slammed into.
		FSimEvent Slam = SimRules::MakeEvent(State, ESimEventType::PathTriggered, ActorId, TargetId);
		Slam.Name = FName(SimEnums::ToString(ESimPath::KineticMomentum));
		Slam.Value = FMath::Max(1, FMath::RoundToInt(BlockedSteps));
		Slam.Metres = Shortfall;
		OutEvents.Add(Slam);
		const int32 HitIds[] = { TargetId, BlockerId };
		for (const int32 HitId : HitIds)
		{
			const FSimUnit* Hit = State.FindUnit(HitId);
			if (Hit && Hit->IsAlive() && !State.bCombatOver)
			{
				const int32 Raw = SimCombatMath::TypedDamage(*Hit, ESimDamageKind::Force, (FSimRange(1.0, SimFormulas::KineticMomentumDie) * BlockedSteps).RollWhole(State.CombatRng));
				const bool bFoe = Hit->Team != Actor->Team;
				SimRules::DealDamage(State, ActorId, HitId, Raw, 0, false, false, OutEvents);
				const FSimUnit* After = State.FindUnit(HitId);
				if (bFoe && After && After->IsAlive() && SimFormulas::EsperSlamExposeTurns > 0)
				{
					SimRules::ApplyStatus(State, HitId, ESimStatus::Exposed, SimFormulas::EsperSlamExposeTurns, ActorId, 0, OutEvents);
				}
				Actor = State.FindUnit(ActorId);
				if (!Actor)
				{
					return;
				}
			}
		}
	}

	/** Kinetic Momentum: a Force spell of the Esper's that doesn't push on its own (it gets the EsperForcePush shove). */
	bool CardIsEsperShove(const FSimUnit& Actor, const FSimCardDef& Card)
	{
		return Actor.Path == ESimPath::KineticMomentum && Card.Tags.Contains(FName(TEXT("Force"))) && Card.Tags.Contains(FName(TEXT("Spell")))
			&& !Card.HasEffect(ESimEffectType::Push) && SimFormulas::EsperForcePush > 0.0;
	}

	/** Kinetic Momentum: extra dice on the Esper's Force spells by level. */
	int32 CardEsperForceDice(const FSimUnit& Actor, const FSimCardDef& Card)
	{
		return Actor.Path == ESimPath::KineticMomentum && Card.Pool != FName(TEXT("path")) && Card.Tags.Contains(FName(TEXT("Force"))) && Card.Tags.Contains(FName(TEXT("Spell")))
			? SimFormulas::EsperForceDicePerStep * SimFormulas::SpellLevelSteps(Actor.Level) : 0;
	}

	/** Metres a push of Distance on Target would fall short by (0 if it moves the whole way), and the unit in the way if any. */
	double CardPushShortfall(const FSimState& State, const FSimUnit& Actor, const FSimUnit& Target, double Distance, const FSimUnit*& OutBlocker)
	{
		double Shortfall = 0.0;
		int32 BlockerId = INDEX_NONE;
		CardSlide(State, Actor, Target, Distance, true, Shortfall, BlockerId);
		if (Shortfall < CardSlamThreshold)
		{
			OutBlocker = nullptr;
			return 0.0;
		}
		OutBlocker = State.FindUnit(BlockerId);
		return Shortfall;
	}

	/**
	 * Sorcerers (build step 6): borrowed deck cards scale with their written attribute (FSimUnit::CardAttribute), not
	 * the Sorcerer's Luck. Returns that attribute's modifier less the governing one, for deck cards; 0 for basic actions.
	 */
	int32 CardAttributeShift(const FSimUnit& Actor, const FSimCardDef& Card)
	{
		if (Actor.CardAttribute == ESimAttribute::Count || Actor.BasicActions.Contains(Card.Id) || Card.Pool == FName(TEXT("path")))
		{
			return 0;
		}
		return Actor.Attributes.Modifier(Actor.CardAttribute) - Actor.Attributes.Modifier(Actor.GoverningAttribute);
	}

	/** The most wounded living ally of Actor's (itself included) within Range, or null. */
	const FSimUnit* CardMostWoundedAlly(const FSimState& State, const FSimUnit& Actor, double Range)
	{
		const FSimUnit* Best = nullptr;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.IsAlive() && Unit.Team == Actor.Team && !Unit.bIllusion && SimGeo::Within(SimGeo::Gap(Unit, Actor), Range)
				&& Unit.HP < Unit.Stats.MaxHP && (!Best || Unit.Stats.MaxHP - Unit.HP > Best->Stats.MaxHP - Best->HP))
			{
				Best = &Unit;
			}
		}
		return Best;
	}

	/** Sudden Grace's other half: SuddenGraceBothPercent of the time a heal also smites the nearest enemy in reach, a smite also heals. */
	void CardSuddenGraceRider(FSimState& State, int32 ActorId, int32 TargetId, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Actor = State.FindUnit(ActorId);
		const FSimUnit* Target = State.FindUnit(TargetId);
		if (!Actor || !Target)
		{
			return;
		}
		const int32 Roll = State.CombatRng.RollPercent();
		if (Roll <= 100 - SimFormulas::SuddenGraceBothPercent)
		{
			return;
		}
		const bool bHealedFirst = Actor->Team == Target->Team;
		const int32 Amount = FMath::Max(1, FSimRange::Steps(SimFormulas::CantripDice(Actor->Level), 6).RollWhole(State.CombatRng) + Actor->Attributes.Modifier(ESimAttribute::Spirit));
		FSimEvent Both = SimRules::MakeEvent(State, ESimEventType::PathTriggered, ActorId, TargetId);
		Both.Name = FName(TEXT("SuddenGrace"));
		Both.Roll = Roll;
		OutEvents.Add(Both);
		if (bHealedFirst)
		{
			const FSimUnit* Nearest = nullptr;
			for (const FSimUnit& Unit : State.Units)
			{
				const double Gap = SimGeo::Gap(Unit, *Actor);
				if (Unit.IsAlive() && CardIsEnemyOf(*Actor, Unit) && SimGeo::Within(Gap, SimFormulas::SuddenGraceRange)
					&& (!Nearest || Gap < SimGeo::Gap(*Nearest, *Actor) - SimGeo::Epsilon))
				{
					Nearest = &Unit;
				}
			}
			if (Nearest)
			{
				SimRules::DealDamage(State, ActorId, Nearest->Id, SimCombatMath::TypedDamage(*Nearest, ESimDamageKind::Holy, Amount), 0, false, false, OutEvents);
			}
		}
		else if (const FSimUnit* Wounded = CardMostWoundedAlly(State, *Actor, SimFormulas::SuddenGraceRange))
		{
			SimRules::Heal(State, ActorId, Wounded->Id, Amount, OutEvents);
		}
	}

	/** Holy surge (Godtouched): one of four at random: heal the most wounded ally, Guard it, cleanse it, or a Holy burst, each 1-6 + Spirit. */
	void CardHolySurge(FSimState& State, int32 ActorId, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Actor = State.FindUnit(ActorId);
		if (!Actor)
		{
			return;
		}
		const int32 Roll = State.CombatRng.RangeInclusive(1, 4);
		const int32 Amount = FMath::Max(1, FSimRange(1.0, 6.0).RollWhole(State.CombatRng) + Actor->Attributes.Modifier(ESimAttribute::Spirit));
		FSimEvent Surge = SimRules::MakeEvent(State, ESimEventType::PathTriggered, ActorId, ActorId);
		Surge.Name = FName(TEXT("HolySurge"));
		Surge.Roll = Roll;
		OutEvents.Add(Surge);
		const FSimUnit* Wounded = CardMostWoundedAlly(State, *Actor, SimFormulas::HolySurgeRange);
		switch (Roll)
		{
		case 1:
			if (Wounded) { SimRules::Heal(State, ActorId, Wounded->Id, Amount, OutEvents); }
			break;
		case 2:
			SimRules::GainGuard(State, Wounded ? Wounded->Id : ActorId, Amount, OutEvents, ActorId);
			break;
		case 3:
		{
			static const ESimStatus Harmful[] = { ESimStatus::Stunned, ESimStatus::Asleep, ESimStatus::Charmed, ESimStatus::Confused,
				ESimStatus::Silenced, ESimStatus::Rooted, ESimStatus::Poisoned, ESimStatus::Frostbitten, ESimStatus::Slowed,
				ESimStatus::Dazzled, ESimStatus::Sapped, ESimStatus::Marked, ESimStatus::Exposed, ESimStatus::Burning, ESimStatus::Atrophy,
				ESimStatus::Sundered, ESimStatus::Blinded };
			for (const ESimStatus Status : Harmful)
			{
				for (const FSimUnit& Unit : State.Units)
				{
					if (Unit.IsAlive() && Unit.Team == Actor->Team && SimGeo::Within(SimGeo::Gap(Unit, *Actor), SimFormulas::HolySurgeRange)
						&& Unit.HasStatus(Status))
					{
						SimRules::RemoveStatus(State, Unit.Id, Status, OutEvents);
						return;
					}
				}
			}
			if (Wounded) { SimRules::Heal(State, ActorId, Wounded->Id, Amount, OutEvents); } // nothing to cleanse
			break;
		}
		default:
		{
			TArray<int32> Burned;
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.IsAlive() && CardIsEnemyOf(*Actor, Unit) && SimGeo::Within(SimGeo::Gap(Unit, *Actor), SimFormulas::HolySurgeBurstRadius))
				{
					Burned.Add(Unit.Id);
				}
			}
			for (const int32 Id : Burned)
			{
				if (const FSimUnit* Unit = State.FindUnit(Id))
				{
					SimRules::DealDamage(State, ActorId, Id, SimCombatMath::TypedDamage(*Unit, ESimDamageKind::Holy, Amount), 0, false, false, OutEvents);
				}
			}
			break;
		}
		}
	}

	/** Any-target cards (Sudden Grace): helpful effects skip enemies, harmful ones skip allies. */
	bool CardSkipsForAnyTarget(const FSimCardDef& Card, const FSimCardEffect& Effect, bool bEnemy)
	{
		if (Card.Target != ESimCardTarget::Any)
		{
			return false;
		}
		const bool bStatus = Effect.Type == ESimEffectType::ApplyStatus;
		const ESimEffectType Type = Effect.Type;
		const bool bHelpful = Type == ESimEffectType::Heal || Type == ESimEffectType::Guard || Type == ESimEffectType::Draw
			|| Type == ESimEffectType::GainResource || Type == ESimEffectType::GainOmen
			|| (Type == ESimEffectType::RemoveStatus && !CardIsHelpfulStatus(Effect.Status))
			|| (bStatus && CardIsHelpfulStatus(Effect.Status));
		const bool bHarmful = Type == ESimEffectType::Attack || Type == ESimEffectType::Damage || Type == ESimEffectType::StealCard
			|| Type == ESimEffectType::BreakIntent || Type == ESimEffectType::Purge || Type == ESimEffectType::StripGuard
			|| (Type == ESimEffectType::RemoveStatus && CardIsHelpfulStatus(Effect.Status))
			|| (bStatus && !CardIsHelpfulStatus(Effect.Status));
		return (bHelpful && bEnemy) || (bHarmful && !bEnemy);
	}

	double CardAverageAttackDamage(const FSimContent& Content, const FSimUnit& Actor, const FSimUnit& Target, const FSimAttackMods& Mods)
	{
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Actor, Mods.Loadout);
		const double WeaponAverage = Mods.Weapon > 0.0 ? Profile.Damage.Average() * Mods.Weapon : 0.0;
		double Raw = (WeaponAverage + Mods.Extra.Average() + (Mods.bAddDamageBonus ? Profile.DamageBonus : 0)
			+ (Mods.bExtraAddsDamageBonus && Mods.Extra.IsPositive() ? Profile.DamageBonus : 0))
			* SimCombatMath::DamageKindScale(Target, Mods.Kind);
		if (Mods.bHalfDamage)
		{
			Raw *= 0.5;
		}
		Raw *= Mods.DamagePercent / 100.0;
		const int32 ExposedPiercing = SimCombatMath::IsExposedFor(Actor, Target, Mods.IsWeaponAttack()) ? SimFormulas::ExposedPiercing : 0;
		const int32 ArmorLeft = FMath::Max(0, Target.GetArmor() - Profile.Piercing - Mods.Piercing - ExposedPiercing);
		return FMath::Max(1.0, FMath::Max(Raw - ArmorLeft, Raw / 3.0)); // Armor stops at most two thirds
	}

	/**
	 * Collision combat: the chance Actor's swing or shot at Target lands on it, and whether one of Actor's own side
	 * stands in the way (the blow would land on them instead). Melee: the swing meets Target unless someone else is in
	 * the sweep (Dazzled sends some wide). Ranged: the aim error against Target's size and distance, halved by cover,
	 * mostly lost when someone stands on the line. A blow that already connected (bContact) always lands.
	 */
	double CardContactChance(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimUnit& Target,
		const FSimAttackMods& Mods, bool& bOutOwnSideInWay)
	{
		bOutOwnSideInWay = false;
		if (Mods.bContact)
		{
			return 1.0;
		}
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Actor, Mods.Loadout);
		const bool bMelee = !Profile.bRanged && !Mods.bSpell && !Mods.bThrown;
		// A target can't slip a blow from someone it can't see (Hidden).
		const bool bCanSlip = !Actor.HasStatus(ESimStatus::Hidden);
		if (bMelee)
		{
			const double Arc = Profile.Weapon ? Profile.Weapon->SwingDegrees() : 90.0;
			const double Dazzle = Actor.HasStatus(ESimStatus::Dazzled) ? 1.0 - SimFormulas::DazzledSwingMissPercent / 100.0 : 1.0;
			if (!bCanSlip)
			{
				const FSimSwingResult Swing = SimDelivery::Swing(State, Actor, Target, Profile.Range, Arc);
				if (Swing.StruckId != Target.Id)
				{
					const FSimUnit* Struck = State.FindUnit(Swing.StruckId);
					bOutOwnSideInWay = Struck && Struck->Team == Actor.Team;
					return 0.0;
				}
				return Dazzle;
			}
			double OwnSide = 0.0;
			const double Chance = SimDelivery::SwingChance(State, Actor, Target, Profile.Range, Arc, &OwnSide);
			bOutOwnSideInWay = OwnSide > 0.0;
			return Chance * Dazzle;
		}
		const int32 Accuracy = SimRules::AttackAccuracy(State, Content, Actor, Target, Mods);
		const double Spread = SimDelivery::AttackSpread(Profile, Mods.bThrown) * SimDelivery::ShooterSpread(Actor);
		const double Distance = SimGeo::Distance(Actor.Position, Target.Position);
		const double Error = SimDelivery::ErrorWithJink(SimDelivery::AimErrorRadians(Accuracy, Spread, Actor.HasStatus(ESimStatus::Dazzled)),
			bCanSlip ? SimDelivery::JinkMetres(Target) : 0.0, Distance);
		double Chance = SimDelivery::ShotChance(Error, Distance, Target.Radius);
		if (SimCombatMath::HasCover(State.Grid, Actor.Position, Target.Position))
		{
			Chance *= 1.0 - SimFormulas::LowCoverBlockPercent / 100.0;
		}
		// Someone standing on the line takes most of what was meant for Target.
		for (const FSimUnit& Unit : State.Units)
		{
			if (!Unit.IsAlive() || Unit.Id == Actor.Id || Unit.Id == Target.Id)
			{
				continue;
			}
			const FSimPos ToUnit = Unit.Position - Actor.Position;
			const FSimPos ToTarget = Target.Position - Actor.Position;
			if (ToUnit.Dot(ToTarget) <= 0.0 || ToUnit.SizeSquared() >= ToTarget.SizeSquared())
			{
				continue;
			}
			if (SimGeo::DistanceToSegment(Unit.Position, Actor.Position, Target.Position) < Unit.Radius + 0.15)
			{
				Chance *= 0.25;
				bOutOwnSideInWay |= Unit.Team == Actor.Team;
			}
		}
		return Chance;
	}

	/** Expected HP lost, crits included, capped at the target's HP, plus a bonus for a likely kill. */
	double CardExpectedAttackValue(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimUnit& Target,
		const FSimAttackMods& Mods, double& OutHitChance)
	{
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Actor, Mods.Loadout);
		if (!Profile.IsValid())
		{
			OutHitChance = 0.0;
			return 0.0;
		}
		bool bOwnSideInWay = false;
		OutHitChance = CardContactChance(State, Content, Actor, Target, Mods, bOwnSideInWay);
		if (const FSimStatusInstance* Images = Target.FindStatus(ESimStatus::Images))
		{
			OutHitChance /= (FMath::Max(0, Images->Magnitude) + 1);
		}
		const double CritChance = SimCombatMath::CritChance(Profile.CritChance) * OutHitChance;

		double Hit = CardAverageAttackDamage(Content, Actor, Target, Mods);
		// Melee precision (SimRules::ResolveAttack): situational accuracy scales a melee blow.
		if (!Profile.bRanged && !Mods.bSpell && !Mods.bThrown)
		{
			const int32 Situational = SimRules::AttackAccuracy(State, Content, Actor, Target, Mods) - Profile.Accuracy;
			Hit *= FMath::Clamp(100 + SimFormulas::MeleePrecisionPercentPerPoint * Situational,
				SimFormulas::MeleePrecisionMinPercent, SimFormulas::MeleePrecisionMaxPercent) / 100.0;
		}
		if (bOwnSideInWay)
		{
			// The blow would likely land on a friend.
			return -SimFormulas::FriendlyFireWeight * Hit * (1.0 - OutHitChance);
		}
		// A crit multiplies the rolled parts (flat parts stay).
		const double CritExtra = ((Mods.Weapon > 0.0 && Profile.Damage.IsRolled() ? Profile.Damage.Average() * Mods.Weapon : 0.0)
			+ (Mods.Extra.IsRolled() ? Mods.Extra.Average() : 0.0)) * (Profile.CritMultiplier - 1.0);
		const double Expected = OutHitChance * Hit + CritChance * CritExtra * (Mods.bHalfDamage ? 0.5 : 1.0);

		double Value = FMath::Min(Expected, static_cast<double>(Target.HP));
		if (Hit >= Target.HP)
		{
			Value += 2.0 * OutHitChance; // finishing someone removes their next turn
		}
		return Value;
	}

	double CardStatusWeightRaw(ESimStatus Status, const FSimUnit& Target, int32 Duration, int32 Magnitude);

	/** About what one of Target's turns is worth to take away: the damage it would deal, more for elites and bosses. */
	double CardLostTurnValue(const FSimUnit& Target)
	{
		const double Base = 5.0 + 0.5 * Target.Level;
		switch (Target.Tier)
		{
		case ESimTier::Minion: return 0.5 * Base;
		case ESimTier::Elite:  return 1.5 * Base;
		case ESimTier::Boss:   return 2.0 * Base;
		default:               return Base;
		}
	}

	/** About what one extra primary action is worth to Target: a round of its own damage. */
	double CardExtraActionValue(const FSimUnit& Target)
	{
		const double PerAttack = 5.0 + Target.Stats.DamageBonus + 0.5 * Target.Level;
		return 0.6 * PerAttack * (Target.bHero ? SimFormulas::AttacksPerAction(Target.Level) : 1);
	}

	/** Holding a minion (1 HP, one hit from gone) is worth little. */
	double CardStatusWeight(ESimStatus Status, const FSimUnit& Target, int32 Duration, int32 Magnitude)
	{
		const double Weight = CardStatusWeightRaw(Status, Target, Duration, Magnitude);
		const bool bDenial = Status == ESimStatus::Asleep || Status == ESimStatus::Polymorphed || Status == ESimStatus::Dazzled
			|| Status == ESimStatus::Sapped || Status == ESimStatus::Stunned || Status == ESimStatus::Charmed || Status == ESimStatus::Confused;
		return (bDenial && Target.Tier == ESimTier::Minion) ? 0.25 * Weight : Weight;
	}

	double CardStatusWeightRaw(ESimStatus Status, const FSimUnit& Target, int32 Duration, int32 Magnitude)
	{
		switch (Status)
		{
		case ESimStatus::Stunned:  return 6.0;
		case ESimStatus::Taunted:  return 2.0 * Duration;
		case ESimStatus::Marked:   return 1.0 * Duration;
		case ESimStatus::Rooted:   return 1.5 * Duration;
		case ESimStatus::Slowed:   return 1.0 * Duration;
		case ESimStatus::Silenced: return (0.5 + 0.5 * Target.Hand.Num()) * Duration;
		case ESimStatus::Poisoned: return 0.8 * Duration * (Magnitude > 0 ? Magnitude : SimFormulas::DefaultPoisonDamage);
		case ESimStatus::Frostbitten: return 0.8 * Duration * FMath::Max(1, Magnitude);
		case ESimStatus::Hidden:   return 2.0;
		// Enchanter (action denial). A sleeper usually wakes within a round or so: allies hit it.
		case ESimStatus::Asleep:      return Target.Tier == ESimTier::Boss ? 0.0 : CardLostTurnValue(Target) * FMath::Min(Duration, Target.Tier == ESimTier::Elite ? 1.0 : 1.5);
		case ESimStatus::Polymorphed: return CardLostTurnValue(Target) * (Target.Tier == ESimTier::Elite ? 1 : FMath::Min(Duration, 2)) * (Target.Tier == ESimTier::Boss ? 0.5 : 1.0);
		case ESimStatus::Dazzled:     return 0.3 * CardLostTurnValue(Target) * Duration;
		case ESimStatus::Sapped:      return 0.5 * Duration + 0.6 * FMath::Min(Magnitude, Target.ResourceCurrent);
		case ESimStatus::Images:      return 1.2 * Magnitude;
		case ESimStatus::Hasted:      return CardExtraActionValue(Target) * Duration;
		// +2 to hit is about a tenth of a hit more per attack.
		case ESimStatus::Emboldened:  return 0.1 * (5.0 + Target.Stats.DamageBonus) * (Target.bHero ? SimFormulas::AttacksPerAction(Target.Level) : 1) * Duration;
		// A charmed enemy loses its turns and spends them on its friends; a confused one about half the time.
		case ESimStatus::Charmed:     return Target.Tier == ESimTier::Boss ? 0.0 : 1.5 * CardLostTurnValue(Target) * FMath::Min(Duration, Target.Tier == ESimTier::Elite ? 1 : 2);
		case ESimStatus::Confused:    return 0.8 * CardLostTurnValue(Target) * FMath::Min(Duration, Target.Tier >= ESimTier::Elite ? 1 : 2);
		// Pressed: one weapon hit Exposes, worth a few points of the party's damage after it.
		case ESimStatus::Pressed:     return Target.bHero ? 2.0 : 0.0;
		// SixthSense: the next attack on it rolls twice, keeping the lower: roughly a quarter of a hit.
		case ESimStatus::SixthSense:  return 0.25 * (5.0 + 0.5 * Target.Level);
		// Covered (Stand Fast): one hit taken off the ally, worth more the softer it is.
		case ESimStatus::Covered:     return Target.bHero ? (5.0 + 0.5 * Target.Level) * (Target.IsBloodied() ? 1.0 : 0.6) : 0.0;
		// Braced: Armor stops about that much of each hit while it lasts.
		case ESimStatus::Braced:      return 0.5 * FMath::Max(1, Magnitude) * Duration;
		// Deck rework: DoTs as Frostbitten; Sundered as the hits it opens up; Blinded about a sixth of its attacks.
		case ESimStatus::Burning:
		case ESimStatus::Atrophy:     return 0.8 * Duration * FMath::Max(1, Magnitude);
		case ESimStatus::Sundered:    return 0.5 * (Magnitude > 0 ? Magnitude : SimFormulas::SunderedDefaultArmor) * Duration;
		case ESimStatus::Blinded:     return 0.15 * CardLostTurnValue(Target) * Duration;
		case ESimStatus::Volatile:    return 0.3 * FMath::Max(1, Magnitude);
		// Enchanter: a lash back on the blows its Guard soaks (about one a turn); one hindering status shrugged off.
		case ESimStatus::Reflecting:  return 0.5 * FMath::Max(1, Magnitude) * Duration;
		case ESimStatus::Warded:      return 2.0;
		// Cleric: heal / Guard over time (worth more on a hurt or engaged unit), holy fire, a cancelled blow, a sure crit, a blow astray.
		case ESimStatus::Mending:     return (Target.IsBloodied() ? 0.8 : 0.4) * FMath::Max(1, Magnitude) * Duration;
		case ESimStatus::Sheltered:   return 0.4 * FMath::Max(1, Magnitude) * Duration;
		case ESimStatus::Seared:      return 0.8 * Duration * FMath::Max(1, Magnitude);
		case ESimStatus::Aegis:       return Target.bHero ? 5.0 + 0.5 * Target.Level : 0.0;
		case ESimStatus::Destined:    return Target.bHero ? 0.5 * (5.0 + Target.Stats.DamageBonus) : 0.0;
		case ESimStatus::Doomed:      return 0.4 * CardLostTurnValue(Target);
		// Esper: shots at it veer (worth about a third of a ranged blow a turn on a hero).
		case ESimStatus::Deflecting:  return Target.bHero ? 1.5 * Duration : 0.0;
		// Guardian: a free blow on whatever walks in, and a body that stops there (worth more with enemies about).
		case ESimStatus::Holding:     return 2.0 * Duration;
		case ESimStatus::Spurred:     return Target.bHero ? 0.3 * FMath::Max(1, Magnitude) : 0.0;
		// Phase A: a bleed as the other DoTs (it grows with more cuts); a charge worth part of its burst; stacks of momentum;
		// a granted reaction about a blow (riposte, snap shot) or a spell stopped once.
		case ESimStatus::Bleeding:    return 0.8 * Duration * FMath::Max(1, Magnitude);
		case ESimStatus::Primed:      return 0.5 * FMath::Max(1, Magnitude);
		case ESimStatus::Momentum:    return Target.bHero ? 0.5 * FMath::Max(1, Magnitude) : 0.0;
		case ESimStatus::Riposting:   return Target.bHero ? 0.6 * (5.0 + Target.Stats.DamageBonus) * FMath::Min(Duration, 2) : 0.0;
		case ESimStatus::Counterspelling: return Target.bHero ? 4.0 : 0.0;
		case ESimStatus::Watchful:    return Target.bHero ? 0.6 * (5.0 + Target.Stats.DamageBonus) * FMath::Min(Duration, 2) : 0.0;
		default:                   return 0.0;
		}
	}

	/**
	 * Taunt / Mark AI value: the damage Enemy's pending intent means to deal to one of Actor's allies,
	 * in full when that ally is softer than Actor (less Armor, or bloodied), else half. 0 when the
	 * intent is already on Actor, is spent, or has no unit target.
	 */
	double CardRedirectValue(const FSimState& State, const FSimUnit& Actor, const FSimUnit& Enemy)
	{
		const FSimIntent* Intent = State.FindIntent(Enemy.Id);
		if (!Intent || !Intent->IsPending() || Intent->TargetId == Actor.Id)
		{
			return 0.0;
		}
		const FSimUnit* Victim = State.FindUnit(Intent->TargetId);
		if (!Victim || !Victim->IsAlive() || Victim->Team != Actor.Team)
		{
			return 0.0;
		}
		const bool bSofter = Victim->GetArmor() < Actor.GetArmor() || Victim->IsBloodied();
		return FMath::Max(0.0, static_cast<double>(Intent->Value)) * (bSofter ? 1.0 : 0.5);
	}

	bool CardCanAttackAnyoneFrom(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimPos& From)
	{
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Actor);
		for (const FSimUnit& Other : State.Units)
		{
			if (SimCombatMath::CanAttackFrom(State, Profile, Actor, From, Other))
			{
				return true;
			}
		}
		return false;
	}

	/** AI worth of getting a shooter or caster out of melee (a movement card, or a push off them). */
	constexpr double CardEscapeValue = 2.5;
	/** AI worth of one point of resource that fits under the cap. */
	constexpr double CardResourceValue = 0.8;

	/**
	 * Displacement (Swap): what trading places with Other is worth. A shooter or caster gets out of melee (or walks into
	 * it); an ally in trouble gets pulled clear; an enemy gets dragged off our side's soft ones.
	 */
	double CardSwapValue(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimUnit& Other)
	{
		if (Other.Id == Actor.Id || !Other.IsAlive())
		{
			return 0.0;
		}
		double Value = 0.0;
		const bool bRanged = SimCombatMath::GetAttackProfile(Content, Actor).bRanged;
		const int32 MineNow = CardFoesInReach(State, Actor.Team, Actor.Position, Actor.Radius, Actor.Id, Other.Id);
		const int32 MineAfter = CardFoesInReach(State, Actor.Team, Other.Position, Actor.Radius, Actor.Id, Other.Id);
		if (bRanged)
		{
			Value += MineNow > 0 && MineAfter == 0 ? CardEscapeValue : (MineNow == 0 && MineAfter > 0 ? -CardEscapeValue : 0.0);
		}
		if (Other.Team == Actor.Team)
		{
			const int32 TheirsNow = CardFoesInReach(State, Other.Team, Other.Position, Other.Radius, Actor.Id, Other.Id);
			const int32 TheirsAfter = CardFoesInReach(State, Other.Team, Actor.Position, Other.Radius, Actor.Id, Other.Id);
			if (Other.IsBloodied() && TheirsNow > TheirsAfter)
			{
				Value += CardEscapeValue * (TheirsAfter == 0 ? 1.0 : 0.5);
			}
		}
		else if (CardIsEnemyOf(Actor, Other))
		{
			// Our side it is in reach of now, against where it lands (the soft and the bloodied count double).
			auto Victims = [&State, &Actor, &Other](const FSimPos& Pos)
			{
				double Weight = 0.0;
				for (const FSimUnit& Ally : State.Units)
				{
					if (Ally.Id != Actor.Id && Ally.IsAlive() && Ally.Team == Actor.Team && !Ally.bIllusion
						&& SimGeo::Within(SimGeo::Gap(Pos, Other.Radius, Ally.Position, Ally.Radius), SimGeo::MeleeReach))
					{
						Weight += Ally.IsBloodied() ? 2.0 : 1.0;
					}
				}
				return Weight;
			};
			Value += 1.0 * (Victims(Other.Position) - Victims(Actor.Position));
		}
		return Value;
	}

	/** True when Enemy stands next to the actor or one of its allies who fights at range (a bow, a focus). */
	bool CardPushFreesShooter(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimUnit& Enemy)
	{
		for (const FSimUnit& Ally : State.Units)
		{
			if (Ally.IsAlive() && Ally.Team == Actor.Team && SimGeo::Adjacent(Ally, Enemy)
				&& SimCombatMath::GetAttackProfile(Content, Ally).bRanged)
			{
				return true;
			}
		}
		return false;
	}

	/** Ricochet and fork (Phase A): the nearest enemy of the actor within Range of a point that the blow hasn't struck yet. */
	int32 CardBounceTarget(const FSimState& State, const FSimUnit& Actor, const FSimPos& At, double AtRadius, double Range, const TArray<int32>& Struck)
	{
		int32 Best = INDEX_NONE;
		double Nearest = 0.0;
		for (const FSimUnit& Unit : State.Units)
		{
			if (!Unit.IsAlive() || !CardIsEnemyOf(Actor, Unit) || Struck.Contains(Unit.Id))
			{
				continue;
			}
			const double Gap = SimGeo::Gap(Unit.Position, Unit.Radius, At, AtRadius);
			if (SimGeo::Within(Gap, Range) && (Best == INDEX_NONE || Gap < Nearest))
			{
				Best = Unit.Id;
				Nearest = Gap;
			}
		}
		return Best;
	}

	/** One bounce: a trace from At to the next unit, then the blow lands on it. */
	void CardBounceStrike(FSimState& State, const FSimContent& Content, int32 ActorId, FName CardId, const FSimPos& At, int32 NextId,
		const FSimAttackMods& Mods, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Next = State.FindUnit(NextId);
		if (!Next)
		{
			return;
		}
		FSimTrace Trace;
		Trace.Kind = ESimTraceKind::Shot;
		Trace.From = At;
		Trace.To = Next->Position;
		Trace.UnitId = NextId;
		Trace.Metres = SimGeo::Distance(At, Next->Position);
		OutEvents.Add(Trace.ToEvent(State.Round, ActorId, CardId));
		SimRules::ResolveAttack(State, Content, ActorId, NextId, Mods, OutEvents);
	}

	/**
	 * Phase A riders on a blow of an Attack effect that struck FirstId: forks (more strikes off it at once), ricochets (a
	 * chain on from it) and a thrown weapon's return. Each lands at its share of BaseMods' damage.
	 */
	void CardAfterBlow(FSimState& State, const FSimContent& Content, int32 ActorId, const FSimCardDef& Card, const FSimCardEffect& Effect,
		const FSimAttackMods& BaseMods, int32 FirstId, bool bHit, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* First = State.FindUnit(FirstId);
		const FSimUnit* Actor = State.FindUnit(ActorId);
		if (!First || !Actor || State.bCombatOver)
		{
			return;
		}
		const double Range = Effect.BounceRange > 0.0 ? Effect.BounceRange : SimFormulas::BounceRangeMetres;
		FSimAttackMods Bounce = BaseMods;
		Bounce.bContact = true;
		Bounce.DamagePercent = BaseMods.DamagePercent * (Effect.BouncePercent > 0 ? Effect.BouncePercent : SimFormulas::BouncePercent) / 100;
		const FSimPos FirstAt = First->Position;
		const double FirstRadius = First->Radius;
		TArray<int32> Struck = { FirstId };
		if (bHit)
		{
			for (int32 Split = 0; Split < Effect.Fork && !State.bCombatOver; ++Split)
			{
				const int32 NextId = CardBounceTarget(State, *State.FindUnit(ActorId), FirstAt, FirstRadius, Range, Struck);
				if (NextId == INDEX_NONE)
				{
					break;
				}
				Struck.Add(NextId);
				CardBounceStrike(State, Content, ActorId, Card.Id, FirstAt, NextId, Bounce, OutEvents);
				if (State.bAwaitingDecision)
				{
					return;
				}
			}
			FSimPos At = FirstAt;
			double AtRadius = FirstRadius;
			for (int32 Hop = 0; Hop < Effect.Ricochet && !State.bCombatOver; ++Hop)
			{
				const int32 NextId = CardBounceTarget(State, *State.FindUnit(ActorId), At, AtRadius, Range, Struck);
				if (NextId == INDEX_NONE)
				{
					break;
				}
				Struck.Add(NextId);
				const FSimUnit* Next = State.FindUnit(NextId);
				const FSimPos NextAt = Next->Position;
				const double NextRadius = Next->Radius;
				CardBounceStrike(State, Content, ActorId, Card.Id, At, NextId, Bounce, OutEvents);
				if (State.bAwaitingDecision)
				{
					return;
				}
				At = NextAt;
				AtRadius = NextRadius;
			}
		}
		// Boomerang: hit or miss, the weapon comes back past the first enemy near its way home.
		if (Effect.bReturns && !State.bCombatOver)
		{
			Actor = State.FindUnit(ActorId);
			if (!Actor || !Actor->IsAlive())
			{
				return;
			}
			const FSimPos Home = Actor->Position;
			const FSimPos Way = Home - FirstAt;
			const double Length = SimGeo::Distance(Home, FirstAt);
			int32 Caught = INDEX_NONE;
			double Closest = 0.0;
			for (const FSimUnit& Unit : State.Units)
			{
				if (!Unit.IsAlive() || !CardIsEnemyOf(*Actor, Unit) || Unit.Id == FirstId || Length <= SimGeo::Epsilon)
				{
					continue;
				}
				const FSimPos Rel = Unit.Position - FirstAt;
				const double T = FMath::Clamp((Rel.X * Way.X + Rel.Y * Way.Y) / (Length * Length), 0.0, 1.0);
				const FSimPos Foot = FirstAt + Way * T;
				if (SimGeo::Distance(Foot, Unit.Position) <= Unit.Radius + SimFormulas::ReturnLaneMetres && (Caught == INDEX_NONE || T < Closest))
				{
					Caught = Unit.Id;
					Closest = T;
				}
			}
			FSimTrace Trace;
			Trace.Kind = ESimTraceKind::Throw;
			Trace.From = FirstAt;
			Trace.To = Home;
			Trace.UnitId = Caught;
			Trace.Metres = Length;
			OutEvents.Add(Trace.ToEvent(State.Round, ActorId, Card.Id));
			if (Caught != INDEX_NONE)
			{
				FSimAttackMods Back = BaseMods;
				Back.bContact = true;
				Back.DamagePercent = BaseMods.DamagePercent * (Effect.ReturnPercent > 0 ? Effect.ReturnPercent : SimFormulas::ReturnPercent) / 100;
				SimRules::ResolveAttack(State, Content, ActorId, Caught, Back, OutEvents);
			}
		}
	}


	/**
	 * What a lingering zone at At is worth to the AI (Phase A): each round, what it would do now to everyone it covers,
	 * fading by a third a round as they move. A strike-nearest zone hits one unit a round.
	 */
	double CardZoneValue(const FSimState& State, const FSimUnit& Actor, const FSimZoneSpec& Spec, const FSimPos& At, ESimDamageKind Kind)
	{
		if (!Spec.IsSet())
		{
			return 0.0;
		}
		double PerRound = 0.0;
		double Strongest = 0.0;
		for (const FSimUnit& Unit : State.Units)
		{
			if (!Unit.IsAlive() || Unit.Id == Actor.Id || !SimGeo::Within(SimGeo::GapToPoint(Unit, At), Spec.Radius))
			{
				continue;
			}
			const bool bEnemy = CardIsEnemyOf(Actor, Unit);
			const bool bAlly = Unit.Team == Actor.Team;
			const bool bAffected = Spec.Affects == ESimZoneAffects::All || (Spec.Affects == ESimZoneAffects::Enemies ? bEnemy : bAlly);
			if (!bAffected)
			{
				continue;
			}
			double Value = 0.0;
			if (Spec.Damage.IsPositive())
			{
				const double Raw = Spec.Damage.Average() * SimCombatMath::DamageKindScale(Unit, Kind);
				const double Dealt = Spec.bDirect ? Raw : FMath::Max(Raw / 3.0, Raw - Unit.GetArmor());
				Value += (bEnemy ? 1.0 : -SimFormulas::FriendlyFireWeight) * FMath::Min(Dealt, static_cast<double>(Unit.HP));
			}
			if (Spec.Heal.IsPositive() && bAlly)
			{
				Value += FMath::Min(Spec.Heal.Average(), static_cast<double>(Unit.Stats.MaxHP - Unit.HP)) * (Unit.IsBloodied() ? 1.0 : 0.4) + 0.3 * Spec.Heal.Average();
			}
			if (Spec.Guard > 0 && bAlly)
			{
				Value += Spec.Guard * (SimCombatMath::IsEngaged(State, Unit) ? 0.6 : 0.2);
			}
			if (Spec.Status != ESimStatus::Count)
			{
				const bool bHelpful = CardIsHelpfulStatus(Spec.Status);
				const double Weight = CardStatusWeightRaw(Spec.Status, Unit, Spec.StatusDuration, Spec.Magnitude);
				Value += (bHelpful == bAlly ? 1.0 : (bEnemy && !bHelpful ? 1.0 : -0.5)) * Weight;
			}
			PerRound += Value;
			Strongest = FMath::Max(Strongest, Value);
		}
		if (Spec.bStrikeNearest)
		{
			PerRound = Strongest;
		}
		double Total = 0.0;
		double Keep = 1.0;
		for (int32 Round = 0; Round < Spec.Rounds; ++Round)
		{
			Total += PerRound * Keep;
			Keep *= 0.67;
		}
		return Total;
	}

}

namespace SimCards
{
	bool CanPlayAsBonus(const FSimUnit& Actor, const FSimCardDef& Card)
	{
		return Actor.Path == ESimPath::RecklessImpulse && Card.Slot == ESimCardSlot::Primary
			&& (Actor.TurnsTaken <= 1 || Actor.FreshDraws.Contains(Card.Id));
	}

	bool IsDamageSpell(const FSimCardDef& Card)
	{
		if (!CardIsSpell(Card))
		{
			return false;
		}
		for (const FSimCardEffect& Effect : Card.Effects)
		{
			if ((Effect.Type == ESimEffectType::Attack || Effect.Type == ESimEffectType::Damage || Effect.Type == ESimEffectType::Chain
				|| Effect.Type == ESimEffectType::Missiles) && Effect.Value.IsRolled())
			{
				return true;
			}
		}
		return false;
	}

	int32 OverchannelDice(const FSimState& State, const FSimUnit& Actor, const FSimCardDef& Card, int32 Empower, bool bCostPaid)
	{
		if (Empower <= 0 || Actor.Path != ESimPath::Overchannel || Actor.Budget.bPathBonusUsed || !IsDamageSpell(Card))
		{
			return 0;
		}
		const int32 ManaLeft = Actor.ResourceCurrent - (bCostPaid ? 0 : FMath::Max(0, Card.Cost));
		return FMath::Max(0, FMath::Min3(Empower, SimFormulas::OverchannelCap(Actor.Level), ManaLeft));
	}

	namespace
	{
		/** Slot free, cost affordable, gear requirement met: what cards in hand and basic actions share. */
		bool CardSlotCostGearOk(const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card, FString& OutError);

		/** Marks the card's action slot used (Reckless Impulse: an eligible primary card can take the bonus slot). */
		void CardUseSlot(FSimUnit& Actor, const FSimCardDef& Card)
		{
			switch (Card.Slot)
			{
			case ESimCardSlot::Quick:   Actor.Budget.bQuickUsed = true; break;
			case ESimCardSlot::Primary:
				if (Actor.Budget.bPrimaryUsed && CanPlayAsBonus(Actor, Card))
				{
					Actor.Budget.bBonusUsed = true;
				}
				else
				{
					Actor.Budget.SpendPrimary();
				}
				break;
			case ESimCardSlot::Bonus:   Actor.Budget.bBonusUsed = true; break;
			default: break;
			}
		}
	}

	bool CanPlayNow(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card, FString& OutError)
	{
		if (!Actor.Hand.Contains(Card.Id))
		{
			OutError = FString::Printf(TEXT("'%s' is not in %s's hand"), *Card.Id.ToString(), *Actor.Name);
			return false;
		}
		if (Actor.HasStatus(ESimStatus::Silenced))
		{
			OutError = FString::Printf(TEXT("%s is Silenced"), *Actor.Name);
			return false;
		}
		if (!Actor.LockedCardId.IsNone() && Actor.LockedCardId == Card.Id)
		{
			OutError = FString::Printf(TEXT("%s's plan with '%s' was thrown off this turn"), *Actor.Name, *Card.Id.ToString());
			return false;
		}
		return CardSlotCostGearOk(Content, Actor, Card, OutError);
	}

	bool CanUseBasicAction(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card, FString& OutError)
	{
		if (!Actor.BasicActions.Contains(Card.Id))
		{
			OutError = FString::Printf(TEXT("%s has no basic action '%s'"), *Actor.Name, *Card.Id.ToString());
			return false;
		}
		if (Actor.HasStatus(ESimStatus::Silenced) && CardIsSpell(Card))
		{
			OutError = FString::Printf(TEXT("%s is Silenced"), *Actor.Name);
			return false;
		}
		if (Card.Id == FName(SimFormulas::TemptFateCardId) && Actor.bTemptFateUsed)
		{
			OutError = TEXT("Tempt Fate is once a fight");
			return false;
		}
		if (Card.Id == FName(SimFormulas::SteadyCardId))
		{
			// Steady costs the turn's movement, not an action slot: only before moving, and once.
			if (Actor.Budget.bSteadied)
			{
				OutError = TEXT("already steady");
				return false;
			}
			if (Actor.Budget.bMovedThisTurn || Actor.Budget.MoveLeft <= SimGeo::Epsilon)
			{
				OutError = TEXT("Steady gives up the turn's movement: only before moving");
				return false;
			}
			// No slot to check: ask as if the quick slot were free.
			FSimUnit Probe = Actor;
			Probe.Budget.bQuickUsed = false;
			return CardSlotCostGearOk(Content, Probe, Card, OutError);
		}
		return CardSlotCostGearOk(Content, Actor, Card, OutError);
	}

	void ResolveBasicAction(FSimState& State, const FSimContent& Content, int32 ActorId, const FSimCardDef& Card,
		int32 TargetId, const FSimPos& Tile, TArray<FSimEvent>& OutEvents, int32 BonusDice, int32 BonusFlat)
	{
		FSimUnit* Actor = State.FindUnit(ActorId);
		if (!Actor)
		{
			return;
		}
		if (Card.Id == FName(SimFormulas::SteadyCardId))
		{
			// Steady: the movement goes, the aim steadies for the rest of the turn.
			Actor->Budget.MoveLeft = 0.0;
			Actor->Budget.bSteadied = true;
		}
		else
		{
			CardUseSlot(*Actor, Card);
		}
		if (Card.Cost > 0)
		{
			SimRules::ChangeResource(State, ActorId, -Card.Cost, OutEvents);
		}
		FSimEvent Used = SimRules::MakeEvent(State, ESimEventType::BasicActionUsed, ActorId, Card.Target == ESimCardTarget::Self ? ActorId : TargetId);
		Used.Name = Card.Id;
		Used.Value = Card.Cost;
		OutEvents.Add(Used);
		Resolve(State, Content, ActorId, Card, TargetId, Tile, OutEvents, false, BonusDice, BonusFlat);
	}

	namespace
	{
	bool CardSlotCostGearOk(const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card, FString& OutError)
	{
		switch (Card.Slot)
		{
		case ESimCardSlot::Quick:
			if (Actor.Budget.bQuickUsed) { OutError = TEXT("quick action already used"); return false; }
			break;
		case ESimCardSlot::Primary:
			if (Actor.Budget.bPrimaryUsed && !(SimCards::CanPlayAsBonus(Actor, Card) && !Actor.Budget.bBonusUsed))
			{
				OutError = TEXT("primary action already used");
				return false;
			}
			break;
		case ESimCardSlot::Bonus:
			if (Actor.Budget.bBonusUsed) { OutError = TEXT("bonus action already used"); return false; }
			break;
		case ESimCardSlot::Reaction:
		default:
			OutError = TEXT("reaction cards are played from reaction windows, not on your turn");
			return false;
		}

		// Wild Magic: spells cost the Sorcerer nothing. Sleight: neither do stolen cards.
		if (Card.Cost > 0 && Actor.Path != ESimPath::WildMagic && !Actor.StolenCards.Contains(Card.Id))
		{
			if (Card.Resource != Actor.Resource)
			{
				OutError = FString::Printf(TEXT("'%s' costs %s, which %s doesn't have"), *Card.Id.ToString(), *Card.Resource.ToString(), *Actor.Name);
				return false;
			}
			if (Actor.ResourceCurrent < Card.Cost)
			{
				OutError = FString::Printf(TEXT("'%s' costs %d %s, %s has %d"), *Card.Id.ToString(), Card.Cost, *Card.Resource.ToString(), *Actor.Name, Actor.ResourceCurrent);
				return false;
			}
		}

		if (Card.RequiresWeapon != ESimWeaponTags::None)
		{
			// Both loadouts count: a Marksman's bow rides in the ranged slot beside its shortsword.
			const ESimWeaponTags Gear = SimCombatMath::GearTags(Content, Actor);
			if (!EnumHasAnyFlags(Gear, Card.RequiresWeapon))
			{
				OutError = FString::Printf(TEXT("'%s' needs a %s weapon equipped"), *Card.Id.ToString(), *SimEnums::ToString(Card.RequiresWeapon));
				return false;
			}
		}
		return true;
	}
	}

	bool ValidateTarget(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card,
		int32 TargetId, const FSimPos& Tile, FString& OutError)
	{
		if (Card.Target == ESimCardTarget::Self)
		{
			return true;
		}

		// Haste doesn't fold back on its weavers: an Enchanter (anyone with Haste) can't be Hasted, itself included.
		// Four Enchanters kept each other Hasted (2026-11-28); with a mixed party Haste goes to the others anyway.
		if (Card.Id == FName(SimFormulas::HasteCardId))
		{
			const FSimUnit* HasteTarget = State.FindUnit(TargetId);
			if (HasteTarget && HasteTarget->BasicActions.Contains(FName(SimFormulas::HasteCardId)))
			{
				OutError = FString::Printf(TEXT("%s weaves Haste and can't be Hasted"), *HasteTarget->Name);
				return false;
			}
		}

		if (Card.Target == ESimCardTarget::Tile)
		{
			if (!State.Grid.IsInBounds(Tile))
			{
				OutError = FString::Printf(TEXT("%s is off the map"), *Tile.ToString());
				return false;
			}
			if (const FSimCardEffect* Move = CardFindMoveEffect(Card))
			{
				return CardValidateMoveDestination(State, Actor, *Move, Tile, OutError);
			}
			const double Gap = SimGeo::GapToPoint(Actor, Tile);
			if (!SimGeo::Within(Gap, CardReach(Content, Actor, Card)))
			{
				OutError = FString::Printf(TEXT("%s is out of range"), *Tile.ToString());
				return false;
			}
			// A strike from the sky through anything (Lightning Bolt: a Drop with throughWalls) needs no line of sight.
			const bool bFromAbove = Card.Delivery.Kind == ESimDeliveryKind::Drop && Card.Delivery.bThroughWalls;
			if (!bFromAbove && !SimGeo::Within(Gap, SimGeo::MeleeReach) && !SimCombatMath::HasLineOfSight(State.Grid, Actor.Position, Tile))
			{
				OutError = FString::Printf(TEXT("no line of sight to %s"), *Tile.ToString());
				return false;
			}
			return true;
		}

		const FSimUnit* Target = State.FindUnit(TargetId);
		// Redemption (Mender): a single-target heal can reach an ally downed this round or last round.
		const bool bRedeemable = Target && !Target->IsAlive() && IsSingleTargetHeal(Card) && SimRules::CanRedeem(State, Actor, *Target);
		if (!Target || (!Target->IsAlive() && !bRedeemable))
		{
			OutError = FString::Printf(TEXT("unit #%d is not a living target"), TargetId);
			return false;
		}

		switch (Card.Target)
		{
		case ESimCardTarget::Enemy:
			if (!CardIsEnemyOf(Actor, *Target)) { OutError = TEXT("needs an enemy target"); return false; }
			break;
		case ESimCardTarget::Ally:
			if (Target->Team != Actor.Team || Target->Id == Actor.Id) { OutError = TEXT("needs an ally target"); return false; }
			if (Target->bIllusion) { OutError = TEXT("an illusion can't be helped"); return false; }
			break;
		case ESimCardTarget::AllyOrSelf:
			if (Target->Team != Actor.Team) { OutError = TEXT("needs an ally or self target"); return false; }
			if (Target->bIllusion) { OutError = TEXT("an illusion can't be helped"); return false; }
			break;
		case ESimCardTarget::Any:
			if (Target->Team == Actor.Team && Target->bIllusion) { OutError = TEXT("an illusion can't be helped"); return false; }
			if (Target->Team == ESimTeam::Neutral) { OutError = TEXT("needs an ally or an enemy"); return false; }
			if (Target->Id == Actor.Id && Card.HasEffect(ESimEffectType::Swap)) { OutError = TEXT("needs someone else to swap with"); return false; }
			break;
		default:
			break;
		}

		// A point pick (Disengaging Shot): it leaps there first and shoots from where it lands.
		TOptional<FSimUnit> Landed;
		if (Card.PickKind == ESimCardPick::Point)
		{
			if (!Tile.IsSet())
			{
				OutError = TEXT("needs a point to leap to");
				return false;
			}
			if (const FSimCardEffect* Leap = CardFindMoveEffect(Card))
			{
				if (!CardValidateMoveDestination(State, Actor, *Leap, Tile, OutError))
				{
					return false;
				}
			}
			Landed.Emplace(Actor);
			Landed->Position = Tile;
		}
		const FSimUnit& Shooter = Landed.IsSet() ? Landed.GetValue() : Actor;

		if (Target->Id != Actor.Id && !CardUnitInRange(State, Content, Shooter, Card, *Target))
		{
			OutError = FString::Printf(TEXT("%s is out of range or sight"), *Target->Name);
			return false;
		}

		if (Card.Target == ESimCardTarget::Enemy && Card.IsAttack())
		{
			const int32 TauntSourceId = SimCombatMath::GetTauntSourceId(State, Actor);
			const FSimUnit* TauntSource = State.FindUnit(TauntSourceId);
			if (TauntSource && TauntSourceId != Target->Id && CardUnitInRange(State, Content, Shooter, Card, *TauntSource))
			{
				OutError = FString::Printf(TEXT("%s is Taunted and must attack %s"), *Actor.Name, *TauntSource->Name);
				return false;
			}
		}
		return true;
	}

	double GetReach(const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card)
	{
		return CardReach(Content, Actor, Card);
	}

	void ListTargets(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card,
		TArray<FSimCardTargetOption>& OutOptions)
	{
		OutOptions.Reset();
		FString Ignored;

		if (Card.Target == ESimCardTarget::Self)
		{
			FSimCardTargetOption Option;
			Option.TargetId = Actor.Id;
			OutOptions.Add(Option);
			return;
		}

		if (Card.IsAimed() && Card.Target == ESimCardTarget::Tile)
		{
			// Aim points: each enemy (its centre, or its near edge when the centre is out of reach), and for blasts and
			// sprays the midpoint of two enemies close enough to catch both.
			TArray<FSimPos> Points;
			TArray<const FSimUnit*> Enemies;
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.IsAlive() && CardIsEnemyOf(Actor, Unit))
				{
					Enemies.Add(&Unit);
					const FSimPos Toward = (Unit.Position - Actor.Position).Normal();
					const FSimPos NearEdge = Unit.Position - Toward * (Unit.Radius * 0.9);
					Points.Add(ValidateTarget(State, Content, Actor, Card, INDEX_NONE, Unit.Position, Ignored) ? Unit.Position : NearEdge);
				}
			}
			const double Pair = FMath::Max(Card.Delivery.Burst > 0.0 ? 2.0 * Card.Delivery.Burst
				: (Card.Delivery.Kind == ESimDeliveryKind::Spray ? CardReach(Content, Actor, Card) : 0.0), 2.0 * Card.Delivery.Area);
			for (int32 A = 0; A < Enemies.Num(); ++A)
			{
				for (int32 B = A + 1; B < Enemies.Num(); ++B)
				{
					if (Pair > 0.0 && SimGeo::Distance(Enemies[A]->Position, Enemies[B]->Position) <= Pair)
					{
						Points.Add((Enemies[A]->Position + Enemies[B]->Position) * 0.5);
					}
				}
			}
			TArray<FSimPos> Taken;
			for (const FSimPos& Point : Points)
			{
				if (!Taken.Contains(Point) && ValidateTarget(State, Content, Actor, Card, INDEX_NONE, Point, Ignored))
				{
					Taken.Add(Point);
					FSimCardTargetOption Option;
					Option.Tile = Point;
					OutOptions.Add(Option);
				}
			}
			return;
		}

		if (Card.Target == ESimCardTarget::Tile)
		{
			const FSimCardEffect* Move = CardFindMoveEffect(Card);

			// Walking moves: one path map instead of a search per tile.
			if (Move && !Move->bJump)
			{
				if (Actor.HasStatus(ESimStatus::Rooted))
				{
					return;
				}
				FSimPathMap Map;
				SimPathfinding::BuildPathMap(State, Actor, Move->Distance, Map);
				TArray<FIntPoint> Reached;
				Map.Spots.GenerateKeyArray(Reached);
				Reached.Sort([](const FIntPoint& A, const FIntPoint& B) { return A.Y != B.Y ? A.Y < B.Y : A.X < B.X; });
				for (const FIntPoint& Node : Reached)
				{
					const FSimPos Spot = FSimPathMap::SpotAt(Node);
					if (Spot != Actor.Position && SimPathfinding::CanEndOn(State, Actor, Spot))
					{
						FSimCardTargetOption Option;
						Option.Tile = Spot;
						OutOptions.Add(Option);
					}
				}
				return;
			}

			// Candidate points: half a metre apart within reach (the path map's lattice, not tile centres), row by row.
			const double Reach = Move ? Move->Distance : CardReach(Content, Actor, Card);
			const int32 HereX = FMath::FloorToInt(Actor.Position.X / SimGeo::NavStep);
			const int32 HereY = FMath::FloorToInt(Actor.Position.Y / SimGeo::NavStep);
			const int32 Span = FMath::CeilToInt((Reach + Actor.Radius) / SimGeo::NavStep) + 1;
			for (int32 Y = HereY - Span; Y <= HereY + Span; ++Y)
			{
				for (int32 X = HereX - Span; X <= HereX + Span; ++X)
				{
					const FSimPos Spot = FSimPathMap::SpotAt(FIntPoint(X, Y));
					if (State.Grid.IsInBounds(Spot) && ValidateTarget(State, Content, Actor, Card, INDEX_NONE, Spot, Ignored))
					{
						FSimCardTargetOption Option;
						Option.Tile = Spot;
						OutOptions.Add(Option);
					}
				}
			}
			return;
		}

		// A point pick (Disengaging Shot): for each enemy, the landing spot within the leap farthest from every enemy.
		if (Card.PickKind == ESimCardPick::Point)
		{
			const FSimCardEffect* Leap = CardFindMoveEffect(Card);
			const double LeapMetres = Leap ? Leap->Distance : SimGeo::TileSize;
			TArray<FSimPos> Spots;
			for (int32 Ring = 1; Ring <= 2; ++Ring)
			{
				for (int32 Dir = 0; Dir < 12; ++Dir)
				{
					const double Angle = Dir * UE_DOUBLE_PI / 6.0;
					Spots.Add(Actor.Position + FSimPos(FMath::Cos(Angle), FMath::Sin(Angle)) * (LeapMetres * Ring / 2.0));
				}
			}
			for (const FSimUnit& Unit : State.Units)
			{
				if (!Unit.IsAlive() || !CardIsEnemyOf(Actor, Unit))
				{
					continue;
				}
				double BestSafety = -1.0;
				FSimPos Best = FSimPos::Unset();
				for (const FSimPos& Spot : Spots)
				{
					if (!State.Grid.IsInBounds(Spot) || !ValidateTarget(State, Content, Actor, Card, Unit.Id, Spot, Ignored))
					{
						continue;
					}
					double Safety = TNumericLimits<double>::Max();
					for (const FSimUnit& Foe : State.Units)
					{
						if (Foe.IsAlive() && CardIsEnemyOf(Actor, Foe))
						{
							Safety = FMath::Min(Safety, SimGeo::Gap(Spot, Actor.Radius, Foe.Position, Foe.Radius));
						}
					}
					if (Safety > BestSafety + SimGeo::Epsilon)
					{
						BestSafety = Safety;
						Best = Spot;
					}
				}
				if (Best.IsSet())
				{
					FSimCardTargetOption Option;
					Option.TargetId = Unit.Id;
					Option.Tile = Best;
					OutOptions.Add(Option);
				}
			}
			return;
		}

		// An ally pick (Trick Shot): the sturdiest ally standing takes the attention.
		int32 PickedAlly = INDEX_NONE;
		if (Card.PickKind == ESimCardPick::Ally)
		{
			double Best = -1.0;
			for (const FSimUnit& Ally : State.Units)
			{
				if (Ally.IsAlive() && Ally.Team == Actor.Team && Ally.Id != Actor.Id && !Ally.bIllusion)
				{
					const double Sturdiness = Ally.HP + Ally.Guard + 5.0 * Ally.GetArmor();
					if (Sturdiness > Best)
					{
						Best = Sturdiness;
						PickedAlly = Ally.Id;
					}
				}
			}
		}

		for (const FSimUnit& Unit : State.Units)
		{
			if (ValidateTarget(State, Content, Actor, Card, Unit.Id, FSimPos::Unset(), Ignored))
			{
				FSimCardTargetOption Option;
				Option.TargetId = Unit.Id;
				if (PickedAlly != INDEX_NONE)
				{
					Option.Picks.Add(PickedAlly);
				}
				OutOptions.Add(Option);
			}
		}
	}

	void CollectAffected(const FSimState& State, const FSimUnit& Actor, const FSimCardDef& Card, const FSimCardEffect& Effect,
		int32 TargetId, const FSimPos& Tile, TArray<int32>& OutUnitIds)
	{
		OutUnitIds.Reset();
		if (Effect.Type == ESimEffectType::SummonIllusion)
		{
			OutUnitIds.Add(Actor.Id); // a decoy appears beside the player, whatever the card aimed at
			return;
		}
		const FSimUnit* Target = State.FindUnit(TargetId);
		const FSimPos Center = CardCenter(State, TargetId, Tile);

		switch (Effect.Who)
		{
		case ESimEffectWho::Target:
			if (Card.Target == ESimCardTarget::Self)
			{
				OutUnitIds.Add(Actor.Id);
			}
			else if (Target && (Target->IsAlive() || (Effect.Type == ESimEffectType::Heal && SimRules::CanRedeem(State, Actor, *Target))))
			{
				OutUnitIds.Add(Target->Id);
			}
			break;

		case ESimEffectWho::Self:
			OutUnitIds.Add(Actor.Id);
			break;

		case ESimEffectWho::EnemiesNearTarget:
		case ESimEffectWho::EnemiesNearSelf:
		{
			const FSimUnit* CentreUnit = Effect.Who == ESimEffectWho::EnemiesNearSelf ? &Actor : Target;
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.IsAlive() && CardIsEnemyOf(Actor, Unit) && SimGeo::Within(CardAreaGap(CentreUnit, Center, Unit), Effect.Radius))
				{
					OutUnitIds.Add(Unit.Id);
				}
			}
			break;
		}

		case ESimEffectWho::AlliesNearSelf:
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.IsAlive() && Unit.Team == Actor.Team && SimGeo::Within(SimGeo::Gap(Actor, Unit), Effect.Radius))
				{
					OutUnitIds.Add(Unit.Id);
				}
			}
			break;

		case ESimEffectWho::Arc:
			for (const FSimUnit& Unit : State.Units)
			{
				const bool bIsTarget = Target && Unit.Id == Target->Id;
				const bool bInArc = Target && SimGeo::Adjacent(Actor, Unit) && SimGeo::Adjacent(*Target, Unit);
				if (Unit.IsAlive() && CardIsEnemyOf(Actor, Unit) && (bIsTarget || bInArc))
				{
					OutUnitIds.Add(Unit.Id);
				}
			}
			break;

		default:
			break;
		}
	}

	namespace
	{
		/** The next unit for a chain or missile: an enemy of the actor near From (or within the card's range of the actor), not in Skip. */
		/** From / FromRadius: the circle the hop is measured from (the last unit hit, or the actor), edge to edge. */
		/** Chains (collision combat) jump only along a clear line: walls stop them. */
		const FSimUnit* CardNextHop(const FSimState& State, const FSimUnit& Actor, const FSimPos& From, double FromRadius, double Radius,
			const TArray<int32>& Skip, bool bWeakest, bool bNeedsSight = false)
		{
			const FSimUnit* Best = nullptr;
			double BestKey = TNumericLimits<double>::Max();
			for (const FSimUnit& Unit : State.Units)
			{
				const double Gap = SimGeo::Gap(From, FromRadius, Unit.Position, Unit.Radius);
				if (!Unit.IsAlive() || !CardIsEnemyOf(Actor, Unit) || Skip.Contains(Unit.Id) || !SimGeo::Within(Gap, Radius)
					|| (bNeedsSight && !SimCombatMath::HasLineOfSight(State.Grid, From, Unit.Position)))
				{
					continue;
				}
				const double Key = bWeakest ? double(Unit.HP) : Gap;
				if (Key < BestKey - SimGeo::Epsilon || (FMath::Abs(Key - BestKey) <= SimGeo::Epsilon && Best && Unit.Id < Best->Id))
				{
					Best = &Unit;
					BestKey = Key;
				}
			}
			return Best;
		}

		int32 CardHops(const FSimUnit& Actor, const FSimCardEffect& Effect)
		{
			return FMath::Max(0, Effect.Amount) + SimFormulas::SpellLevelSteps(Actor.Level);
		}
	}

	int32 MaxPicks(const FSimUnit& Actor, const FSimCardDef& Card)
	{
		switch (Card.PickKind)
		{
		case ESimCardPick::Enemies:
		{
			const FSimCardEffect* Missiles = Card.Effects.FindByPredicate([](const FSimCardEffect& Effect) { return Effect.Type == ESimEffectType::Missiles; });
			// Overchannel adds missiles: leave room for them.
			return Missiles ? CardHops(Actor, *Missiles) + SimFormulas::OverchannelCap(Actor.Level) : FMath::Max(1, Card.Shots);
		}
		case ESimCardPick::Ally:
			return 1;
		default:
			return 0;
		}
	}

	bool ValidatePicks(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card,
		int32 TargetId, const TArray<int32>& Picks, FString& OutError)
	{
		if (Picks.Num() == 0)
		{
			return true;
		}
		if (Picks.Num() > MaxPicks(Actor, Card))
		{
			OutError = FString::Printf(TEXT("%s takes at most %d picks"), *Card.Name, MaxPicks(Actor, Card));
			return false;
		}
		for (const int32 PickId : Picks)
		{
			const FSimUnit* Pick = State.FindUnit(PickId);
			if (!Pick || !Pick->IsAlive())
			{
				OutError = FString::Printf(TEXT("pick #%d is not a living unit"), PickId);
				return false;
			}
			if (Card.PickKind == ESimCardPick::Enemies)
			{
				if (!CardIsEnemyOf(Actor, *Pick) || !CardUnitInRange(State, Content, Actor, Card, *Pick))
				{
					OutError = FString::Printf(TEXT("%s is not an enemy in range and sight"), *Pick->Name);
					return false;
				}
			}
			else if (Card.PickKind == ESimCardPick::Ally)
			{
				if (Pick->Team != Actor.Team || Pick->Id == Actor.Id || Pick->bIllusion)
				{
					OutError = FString::Printf(TEXT("%s is not an ally"), *Pick->Name);
					return false;
				}
			}
		}
		return true;
	}

	/**
	 * Chain: the first link is a traced shot (or, for an aimed card, the unit its bolt struck: bFirstConnected), then
	 * each jump connects on its own (lightning finds its mark) along a clear line. Missiles home in.
	 * OutStruck: every unit it reached, for the card's effects that follow it (Storm Conduit's stun).
	 */
	void CardResolveChainOrMissiles(FSimState& State, const FSimContent& Content, int32 ActorId, const FSimCardDef& Card,
		const FSimCardEffect& Effect, int32 TargetId, int32 EmpowerDice, TMap<int32, FSimCardHitContext>& PerTarget,
		FSimCardHitContext& Combined, TArray<FSimEvent>& OutEvents, bool bFirstConnected = false, TArray<int32>* OutStruck = nullptr)
	{
		const FSimUnit* Actor = State.FindUnit(ActorId);
		if (!Actor)
		{
			return;
		}
		const double Range = Card.Range;
		TArray<int32> Hit;
		int32 CurrentId = TargetId;
		FSimPos LastPosition = Actor->Position;
		double LastRadius = Actor->Radius;
		if (Effect.Type == ESimEffectType::Chain)
		{
			const int32 Links = 1 + CardHops(*Actor, Effect);
			for (int32 Link = 0; Link < Links; ++Link)
			{
				const FSimUnit* Current = State.FindUnit(CurrentId);
				Actor = State.FindUnit(ActorId);
				if (!Actor || !Actor->IsAlive() || !Current || !Current->IsAlive() || State.bCombatOver)
				{
					break;
				}
				Hit.Add(CurrentId);
				if (OutStruck)
				{
					OutStruck->AddUnique(CurrentId);
				}
				if (Link > 0)
				{
					FSimTrace Jump;
					Jump.Kind = ESimTraceKind::Arc;
					Jump.From = LastPosition;
					Jump.To = Current->Position;
					Jump.UnitId = CurrentId;
					OutEvents.Add(Jump.ToEvent(State.Round, ActorId, Card.Id));
				}
				LastPosition = Current->Position;
				LastRadius = Current->Radius;
				FSimAttackMods Mods = CardAttackMods(Card, Effect, EmpowerDice);
				Mods.DamagePercent = FMath::Max(0, 100 - Link * SimFormulas::ChainFalloffPercent);
				Mods.bContact = Link > 0 || bFirstConnected;
				const FSimAttackOutcome Outcome = SimRules::ResolveAttack(State, Content, ActorId, CurrentId, Mods, OutEvents);
				if (State.bAwaitingDecision)
				{
					return;
				}
				FSimCardHitContext& Result = PerTarget.FindOrAdd(CurrentId);
				Result.bAttacked = true;
				Result.bHit = Outcome.bHit;
				Result.bCrit = Outcome.bCrit;
				Result.Roll = Outcome.Roll;
				Combined.bAttacked = true;
				Combined.bHit |= Outcome.bHit;
				Combined.bCrit |= Outcome.bCrit;
				Combined.Roll = FMath::Max(Combined.Roll, Outcome.Roll);
				// The first shot went wide: no chain. It struck someone else: the chain starts from them.
				if (Link == 0 && !Outcome.bHit)
				{
					const FSimUnit* Struck = State.FindUnit(Outcome.StruckId);
					if (!Struck)
					{
						break;
					}
					Hit.Add(Struck->Id);
					LastPosition = Struck->Position;
					LastRadius = Struck->Radius;
				}

				Actor = State.FindUnit(ActorId);
				// It can arc back (Chain Lightning's Rare): only the unit it is leaving is off limits.
				const TArray<int32> Skip = Effect.bRevisit ? TArray<int32>{ Hit.Last() } : Hit;
				const FSimUnit* Next = Actor ? CardNextHop(State, *Actor, LastPosition, LastRadius, Effect.Radius, Skip, false, true) : nullptr;
				if (!Next)
				{
					break;
				}
				CurrentId = Next->Id;
			}
			return;
		}

		// Missiles: automatic damage, one at a time, each at its own pick (the main target when there are fewer picks).
		const FSimRange PerMissile = Effect.Value;
		const TArray<int32> Picks = Card.PickKind == ESimCardPick::Enemies ? State.PendingPicks : TArray<int32>();
		const int32 Count = CardHops(*Actor, Effect) + EmpowerDice; // Overchannel: one more missile per point
		for (int32 Missile = 0; Missile < Count; ++Missile)
		{
			Actor = State.FindUnit(ActorId);
			if (!Actor || !Actor->IsAlive() || State.bCombatOver)
			{
				break;
			}
			CurrentId = Missile < Picks.Num() ? Picks[Missile] : TargetId;
			const FSimUnit* Current = State.FindUnit(CurrentId);
			if (!Current || !Current->IsAlive())
			{
				// Its mark is gone: it finds the weakest other enemy in range (Arcane Barrage), or it fizzles.
				Current = Effect.bRetarget ? CardNextHop(State, *Actor, Actor->Position, Actor->Radius, Range, Hit, true) : nullptr;
				if (!Current)
				{
					continue;
				}
				CurrentId = Current->Id;
			}
			FSimTrace Dart;
			Dart.Kind = ESimTraceKind::Arc;
			Dart.From = Actor->Position;
			Dart.To = Current->Position;
			Dart.UnitId = CurrentId;
			// Homing, but not through walls: a missile with no clear way to its mark breaks on the wall.
			if (!SimCombatMath::HasLineOfSight(State.Grid, Actor->Position, Current->Position))
			{
				Dart.UnitId = INDEX_NONE;
				Dart.bBlocked = true;
				OutEvents.Add(Dart.ToEvent(State.Round, ActorId, Card.Id));
				continue;
			}
			// A quick body can still slip it (SimFormulas::MissileEvade*): the further it jinks, the likelier.
			const int32 EvadePercent = FMath::Min(SimFormulas::MissileEvadeMaxPercent,
				FMath::RoundToInt(SimFormulas::MissileEvadePercentPerMetre * SimDelivery::JinkMetres(*Current)));
			if (EvadePercent > 0 && !Actor->HasStatus(ESimStatus::Hidden) && State.CombatRng.RollPercent() <= EvadePercent)
			{
				Dart.UnitId = INDEX_NONE;
				OutEvents.Add(Dart.ToEvent(State.Round, ActorId, Card.Id));
				continue;
			}
			OutEvents.Add(Dart.ToEvent(State.Round, ActorId, Card.Id));
			const int32 Base = SimRange::Whole(PerMissile.Roll(State.CombatRng) + (Effect.bAddModifier ? Actor->Stats.DamageBonus : 0));
			const int32 Raw = SimCombatMath::TypedDamage(*Current, CardDamageKind(Card), Base);
			const ESimPath ActorPath = Actor->Path;
			const FSimPos StruckAt = Current->Position;
			const double StruckRadius = Current->Radius;
			const int32 Landed = SimRules::DealDamage(State, ActorId, CurrentId, Raw, Effect.Piercing, false, false, OutEvents, Effect.bIgnoreGuard);
			FSimCardHitContext& Result = PerTarget.FindOrAdd(CurrentId);
			Result.bHit = true;
			Combined.bHit = true;
			if (OutStruck)
			{
				OutStruck->AddUnique(CurrentId);
			}
			const FSimUnit* After = State.FindUnit(CurrentId);
			if (Landed > 0 && After && After->IsAlive() && ActorPath == ESimPath::Overchannel)
			{
				SimRules::ApplyStatus(State, CurrentId, ESimStatus::Exposed, SimFormulas::ExposedDuration, ActorId, 0, OutEvents);
			}
			// Splitting missiles (Rare): a dart that lands sends a smaller one on to the nearest other enemy.
			Actor = State.FindUnit(ActorId);
			if (Effect.bSplit && Landed > 0 && Actor && !State.bCombatOver)
			{
				const TArray<int32> SkipStruck = { CurrentId };
				if (const FSimUnit* Shard = CardNextHop(State, *Actor, StruckAt, StruckRadius, SimFormulas::MissileSplitRadius, SkipStruck, false, true))
				{
					const int32 ShardId = Shard->Id;
					FSimTrace Split;
					Split.Kind = ESimTraceKind::Arc;
					Split.From = StruckAt;
					Split.To = Shard->Position;
					Split.UnitId = ShardId;
					OutEvents.Add(Split.ToEvent(State.Round, ActorId, Card.Id));
					const int32 ShardRaw = SimCombatMath::TypedDamage(*Shard, CardDamageKind(Card),
						FMath::Max(1, Base * SimFormulas::MissileSplitPercent / 100));
					SimRules::DealDamage(State, ActorId, ShardId, ShardRaw, Effect.Piercing, false, false, OutEvents, Effect.bIgnoreGuard);
					PerTarget.FindOrAdd(ShardId).bHit = true;
					if (OutStruck)
					{
						OutStruck->AddUnique(ShardId);
					}
				}
			}
		}
	}

	double CardEstimateChainOrMissiles(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card,
		const FSimCardEffect& Effect, int32 TargetId, int32 EmpowerDice)
	{
		const FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target || !Target->IsAlive())
		{
			return 0.0;
		}
		double Total = 0.0;
		TArray<int32> Hit;
		if (Effect.Type == ESimEffectType::Chain)
		{
			const int32 Links = 1 + CardHops(Actor, Effect);
			const FSimUnit* Current = Target;
			for (int32 Link = 0; Link < Links && Current; ++Link)
			{
				Hit.Add(Current->Id);
				FSimAttackMods Mods = CardAttackMods(Card, Effect, EmpowerDice);
				Mods.DamagePercent = FMath::Max(0, 100 - Link * SimFormulas::ChainFalloffPercent);
				double Chance = 0.0;
				Total += CardExpectedAttackValue(State, Content, Actor, *Current, Mods, Chance);
				Current = CardNextHop(State, Actor, Current->Position, Current->Radius, Effect.Radius, Hit, false, true);
			}
			return Total;
		}
		const int32 Count = CardHops(Actor, Effect) + EmpowerDice;
		const double PerMissile = Effect.Value.Average() + (Effect.bAddModifier ? Actor.Stats.DamageBonus : 0);
		double Left = Count * PerMissile;
		const FSimUnit* Current = Target;
		while (Current && Left > 0.0)
		{
			Hit.Add(Current->Id);
			const double Dealt = FMath::Max(1.0, PerMissile * SimCombatMath::DamageKindScale(*Current, CardDamageKind(Card)) - FMath::Max(0, Current->GetArmor() - Effect.Piercing));
			const double Needed = Current->HP * PerMissile / Dealt; // missile damage it takes to drop this one
			const double Spent = FMath::Min(Left, Needed);
			Total += Spent * Dealt / PerMissile;
			if (Spent >= Needed)
			{
				Total += 2.0; // a kill removes its next turn
			}
			Left -= Spent;
			Current = CardNextHop(State, Actor, Actor.Position, Actor.Radius, Card.Range, Hit, true);
		}
		return Total;
	}

	void Resolve(FSimState& State, const FSimContent& Content, int32 ActorId, const FSimCardDef& Card,
		int32 TargetId, const FSimPos& Tile, TArray<FSimEvent>& OutEvents, bool bFromHand, int32 BonusDice, int32 BonusFlat)
	{
		FSimUnit* Actor = State.FindUnit(ActorId);
		if (!Actor)
		{
			return;
		}

		// Pay, use the slot, discard.
		if (!bFromHand)
		{
			// Effects only (Taunting Throw): the caller paid for it.
		}
		else if (Card.Cost > 0 && Actor->Path != ESimPath::WildMagic && !Actor->StolenCards.Contains(Card.Id))
		{
			SimRules::ChangeResource(State, ActorId, -Card.Cost, OutEvents);
		}
		if (bFromHand)
		{
			Actor = State.FindUnit(ActorId);
			CardUseSlot(*Actor, Card);
			Actor->Hand.RemoveSingle(Card.Id);
			// A stolen card leaves the fight once played (Sleight); everything else goes to the discard pile.
			if (Actor->StolenCards.RemoveSingle(Card.Id) == 0)
			{
				Actor->DiscardPile.Add(Card.Id);
			}

			FSimEvent Played = SimRules::MakeEvent(State, ESimEventType::CardPlayed, ActorId, Card.Target == ESimCardTarget::Self ? ActorId : TargetId);
			Played.Name = Card.Id;
			Played.To = Card.Target == ESimCardTarget::Tile ? Tile : CardCenter(State, TargetId, Tile);
			OutEvents.Add(Played);
			// Counterspelling (Phase A): an enemy stops the spell as it is cast; it is spent all the same.
			if (CardIsSpell(Card) && SimRules::TryCounterspell(State, ActorId, OutEvents))
			{
				return;
			}
			// Echo (Phase A): it plays again at the start of the player's next turn.
			if (Card.EchoPercent > 0)
			{
				FSimPendingEcho Echo;
				Echo.CardId = Card.Id;
				Echo.TargetId = TargetId;
				Echo.Tile = Tile;
				Echo.Percent = Card.EchoPercent;
				State.FindUnit(ActorId)->Echoes.Add(Echo);
			}
		}

		// Overchannel: once per turn, extra Mana on a damage spell adds that many dice to each of its damage rolls.
		int32 EmpowerDice = 0;
		if (bFromHand)
		{
			Actor = State.FindUnit(ActorId);
			EmpowerDice = OverchannelDice(State, *Actor, Card, State.PendingEmpower, true);
			if (EmpowerDice > 0)
			{
				Actor->Budget.bPathBonusUsed = true;
				State.PendingEmpower = 0;
				FSimEvent PathEvent = SimRules::MakeEvent(State, ESimEventType::PathTriggered, ActorId, Card.Target == ESimCardTarget::Self ? ActorId : TargetId);
				PathEvent.Name = FName(SimEnums::ToString(ESimPath::Overchannel));
				PathEvent.Value = EmpowerDice;
				OutEvents.Add(PathEvent);
				SimRules::ChangeResource(State, ActorId, -EmpowerDice, OutEvents);
			}
		}
		// Wild Surge: a card the Sorcerer plays on the turn it arrived.
		bool bSurge = false;
		if (bFromHand && Actor->Path == ESimPath::WildMagic && Actor->FreshDraws.RemoveSingle(Card.Id) > 0)
		{
			bSurge = true;
			EmpowerDice += SimFormulas::WildSurgeDice(Card.Cost);
			FSimEvent SurgeEvent = SimRules::MakeEvent(State, ESimEventType::PathTriggered, ActorId, Card.Target == ESimCardTarget::Self ? ActorId : TargetId);
			SurgeEvent.Name = FName(SimEnums::ToString(ESimPath::WildMagic));
			SurgeEvent.Value = SimFormulas::WildSurgeDice(Card.Cost);
			OutEvents.Add(SurgeEvent);
		}
		// Kinetic Momentum: the Esper's Force spells grow a die at 5, 11 and 17.
		EmpowerDice += CardEsperForceDice(*Actor, Card);
		// Wild Magic: the Wild Sorcerer's damage spells roll a die more.
		EmpowerDice += Actor->Path == ESimPath::WildMagic && !Actor->bHolySurge && IsDamageSpell(Card) ? SimFormulas::WildMagicDamageDice : 0;
		EmpowerDice += Card.Id == FName(SimFormulas::SuddenGraceCardId) ? SimFormulas::CantripDice(Actor->Level) - 1 : 0;
		// Deck tiers need nothing here: a card above Common carries its own values (SimCardGen).
		// Sudden Grace (batch 4) grows like the other cantrips: CantripDice d6s, heal or smite.
		const int32 GraceDice = Card.Id == FName(SimFormulas::SuddenGraceCardId) ? SimFormulas::CantripDice(Actor->Level) - 1 : 0;
		const int32 ExtraSupportDice = (bSurge ? SimFormulas::WildSurgeDice(Card.Cost) : 0) + GraceDice;
		const int32 ExtraTurns = bSurge ? SimFormulas::WildSurgeTurns : 0;
		bool bSupportGranted = false;

		const FSimPos Center = CardCenter(State, TargetId, Tile);
		TMap<int32, FSimCardHitContext> PerTarget;
		FSimCardHitContext Combined;
		// The card's picks (SimCombat sets them for the command): an enemy per arrow, or Trick Shot's ally.
		const TArray<int32> Picks = bFromHand ? State.PendingPicks : TArray<int32>();
		const int32 PickedAlly = Card.PickKind == ESimCardPick::Ally && Picks.Num() > 0 ? Picks[0] : INDEX_NONE;
		// Everyone a Chain or Missiles effect reached: the card's Target effects after it land on all of them.
		TArray<int32> Reached;
		bool bReachedSet = false;

		// Collision combat: an aimed card flies first, and its effects land on what it struck.
		FSimCastResult Cast;
		const bool bAimed = Card.IsAimed();
		if (bAimed)
		{
			if (FSimUnit* Caster = State.FindUnit(ActorId))
			{
				// Aimed at the tile, the target unit, or (a Nova) the caster itself.
				const int32 AimedId = Card.Target == ESimCardTarget::Tile || Card.Target == ESimCardTarget::Self ? INDEX_NONE : TargetId;
				const FSimPos Aim = CardAimPoint(State, *Caster, Card, TargetId, Tile);
				const FSimPos Facing = SimCombatMath::StepToward(Caster->Position, Aim);
				if (!Facing.IsZero())
				{
					Caster->Facing = Facing;
				}
				SimDelivery::Cast(State, Content, *Caster, Card, Aim, State.CombatRng, Cast, AimedId);
			}
			for (const FSimTrace& Trace : Cast.Traces)
			{
				// A jink is the aimed-at unit's own move.
				OutEvents.Add(Trace.Kind == ESimTraceKind::Jink ? Trace.ToEvent(State.Round, Trace.UnitId, NAME_None) : Trace.ToEvent(State.Round, ActorId, Card.Id));
			}
		}
		// Areas show where they reached (once per card).
		bool bAreaTraced = false;

		for (const FSimCardEffect& Effect : Card.Effects)
		{
			Actor = State.FindUnit(ActorId);
			if (!Actor || !Actor->IsAlive() || State.bCombatOver || State.bAwaitingDecision)
			{
				break;
			}

			if (Effect.Type == ESimEffectType::Move)
			{
				if (!CardConditionHolds(Effect.Condition, Combined, State.FindUnit(TargetId)))
				{
					continue;
				}
				if (Effect.bJump)
				{
					SimRules::PlaceUnit(State, ActorId, ActorId, Tile, OutEvents);
				}
				else
				{
					FSimPathMap Map;
					SimPathfinding::BuildPathMap(State, *Actor, Effect.Distance, Map);
					TArray<FSimPos> Path;
					if (Map.GetPath(Tile, Path))
					{
						SimRules::MoveAlongPath(State, Content, ActorId, Path, false, !Effect.bNoProvoke, OutEvents);
						if (State.bAwaitingDecision)
						{
							return;
						}
					}
				}
				continue;
			}

			if (Effect.Type == ESimEffectType::Chain && bAimed)
			{
				// The chain starts from whoever the bolt struck first, friend or foe.
				bReachedSet = true;
				if (Cast.Strikes.Num() > 0)
				{
					CardResolveChainOrMissiles(State, Content, ActorId, Card, Effect, Cast.Strikes[0].UnitId, EmpowerDice, PerTarget, Combined, OutEvents, true, &Reached);
					if (State.bAwaitingDecision)
					{
						return;
					}
				}
				continue;
			}
			if (Effect.Type == ESimEffectType::Chain || Effect.Type == ESimEffectType::Missiles)
			{
				bReachedSet = true;
				CardResolveChainOrMissiles(State, Content, ActorId, Card, Effect, TargetId, EmpowerDice, PerTarget, Combined, OutEvents, false, &Reached);
				if (State.bAwaitingDecision)
				{
					return;
				}
				continue;
			}

			if (Effect.Type == ESimEffectType::CreateTerrain)
			{
				if (CardConditionHolds(Effect.Condition, Combined, State.FindUnit(TargetId), Actor))
				{
					// On the player (caltrops left at takeoff), where a lob or blast came down, or at the target.
					const FSimPos TerrainAt = Effect.bAtSelf ? Actor->Position : (bAimed && Cast.Landed.IsSet() ? Cast.Landed : Center);
					SimRules::CreateTerrain(State, ActorId, TerrainAt, Effect.Radius, Effect.Terrain, Effect.Duration, OutEvents);
				}
				continue;
			}

			// Phase A: lingering zones, summoned bodies and walls, at the blast, the target or the player.
			if (Effect.Type == ESimEffectType::CreateZone || Effect.Type == ESimEffectType::Summon || Effect.Type == ESimEffectType::CreateWall)
			{
				if (!CardConditionHolds(Effect.Condition, Combined, State.FindUnit(TargetId), Actor))
				{
					continue;
				}
				const FSimPos At = Effect.bAtSelf ? Actor->Position : (bAimed && Cast.Landed.IsSet() ? Cast.Landed : Center);
				if (Effect.Type == ESimEffectType::CreateZone)
				{
					SimRules::CreateZone(State, ActorId, Card.Id, At, INDEX_NONE, Effect.Zone, CardDamageKind(Card), OutEvents);
				}
				else if (Effect.Type == ESimEffectType::Summon)
				{
					const int32 BodyId = SimRules::SummonBody(State, ActorId, Effect.SummonKind, FMath::Max(1, Effect.Amount), FMath::Max(1, Effect.Duration), At, OutEvents);
					if (BodyId != INDEX_NONE && Effect.Zone.IsSet())
					{
						const FSimUnit* Body = State.FindUnit(BodyId);
						SimRules::CreateZone(State, ActorId, Card.Id, Body->Position, BodyId, Effect.Zone, CardDamageKind(Card), OutEvents);
					}
				}
				else
				{
					SimRules::CreateWall(State, ActorId, Actor->Position, At, Effect.Distance, Effect.Terrain == ESimTerrain::LowWall,
						FMath::Max(1, Effect.Duration), OutEvents);
				}
				continue;
			}

			// Displacement: the player and the target trade places, neither provoking; whoever doesn't fit is nudged.
			if (Effect.Type == ESimEffectType::Swap)
			{
				const FSimUnit* Other = State.FindUnit(TargetId);
				if (Other && Other->IsAlive() && TargetId != ActorId && CardConditionHolds(Effect.Condition, Combined, Other, Actor))
				{
					const FSimPos Mine = Actor->Position;
					const FSimPos Theirs = Other->Position;
					SimRules::PlaceUnit(State, ActorId, ActorId, Theirs, OutEvents);
					SimRules::PlaceUnit(State, ActorId, TargetId, Mine, OutEvents);
					for (const int32 SwappedId : { ActorId, TargetId })
					{
						const FSimUnit* Swapped = State.FindUnit(SwappedId);
						FSimPos Spot;
						if (Swapped && SimPathfinding::NearestFreeSpot(State, *Swapped, Swapped->Position, SimFormulas::SwapNudgeMetres, Spot)
							&& !(Spot == Swapped->Position))
						{
							SimRules::PlaceUnit(State, ActorId, SwappedId, Spot, OutEvents);
						}
					}
				}
				continue;
			}

			// The player gains movement this turn (Flurry).
			if (Effect.Type == ESimEffectType::GainMovement)
			{
				if (CardConditionHolds(Effect.Condition, Combined, State.FindUnit(TargetId), Actor))
				{
					Actor->Budget.MoveLeft += FMath::Max(0.0, Effect.Distance);
					FSimEvent Gained = SimRules::MakeEvent(State, ESimEventType::PathTriggered, ActorId, ActorId);
					Gained.Name = FName(TEXT("GainMovement"));
					Gained.Metres = Effect.Distance;
					OutEvents.Add(Gained);
				}
				continue;
			}

			// Coordinated Assault: every ally next to the target that can swing at it does.
			if (Effect.Type == ESimEffectType::AllyStrike)
			{
				const FSimUnit* Mark = State.FindUnit(TargetId);
				if (!Mark || !Mark->IsAlive() || !CardConditionHolds(Effect.Condition, Combined, Mark))
				{
					continue;
				}
				TArray<int32> Strikers;
				for (const FSimUnit& Ally : State.Units)
				{
					if (Ally.Id != ActorId && Ally.Team == Actor->Team && Ally.IsAlive() && !Ally.LosesTurns() && !Ally.bIllusion
						&& SimGeo::Within(SimGeo::Gap(Ally, *Mark), Effect.Radius)
						&& SimCombatMath::CanAttackFrom(State, SimCombatMath::GetAttackProfile(Content, Ally), Ally, Ally.Position, *Mark))
					{
						Strikers.Add(Ally.Id);
					}
				}
				for (const int32 StrikerId : Strikers)
				{
					const FSimUnit* Still = State.FindUnit(TargetId);
					if (!Still || !Still->IsAlive() || State.bCombatOver)
					{
						break;
					}
					SimRules::ResolveAttack(State, Content, StrikerId, TargetId, FSimAttackMods(), OutEvents);
					if (State.bAwaitingDecision)
					{
						return;
					}
				}
				continue;
			}

			TArray<int32> Affected;
			// Share of the card's damage each entry takes (an aimed card's strikes: falloff, a blast's edge, shrapnel).
			TArray<int32> Shares;
			if (Effect.Type == ESimEffectType::SummonIllusion)
			{
				// A decoy always appears beside the player, once a card, whatever the card aimed at (Phase C: Tile cards use it).
				Affected.Add(ActorId);
				Shares.Add(100);
			}
			else if (Effect.Who == ESimEffectWho::Pick)
			{
				// The picked ally (Trick Shot's Rare: it gains Guard).
				if (PickedAlly != INDEX_NONE)
				{
					Affected.Add(PickedAlly);
					Shares.Add(100);
				}
			}
			else if (bReachedSet && Effect.Who == ESimEffectWho::Target)
			{
				// After a chain or missiles: everyone it reached (Storm Conduit stuns them all).
				for (const int32 ReachedId : Reached)
				{
					Affected.Add(ReachedId);
					Shares.Add(100);
				}
			}
			else if (!bAimed && Card.Shots > 1 && Effect.Who == ESimEffectWho::Target && Card.Target == ESimCardTarget::Enemy)
			{
				// Several shots (Rapid Fire): each at the next pick, or the main target. Damage lands per shot, the rest once each.
				const bool bPerShot = Effect.Type == ESimEffectType::Attack || Effect.Type == ESimEffectType::Damage;
				for (int32 Shot = 0; Shot < Card.Shots; ++Shot)
				{
					const int32 ShotAt = Shot < Picks.Num() ? Picks[Shot] : TargetId;
					if (bPerShot || !Affected.Contains(ShotAt))
					{
						Affected.Add(ShotAt);
						Shares.Add(100);
					}
				}
			}
			else if (bAimed && Effect.Who == ESimEffectWho::Target)
			{
				// Damage lands once per strike (three pellets, three blows); everything else once per unit struck.
				const bool bPerStrike = Effect.Type == ESimEffectType::Attack || Effect.Type == ESimEffectType::Damage;
				for (const FSimStrike& Strike : Cast.Strikes)
				{
					if (bPerStrike || !Affected.Contains(Strike.UnitId))
					{
						Affected.Add(Strike.UnitId);
						Shares.Add(Strike.DamagePercent);
					}
				}
			}
			else
			{
				CollectAffected(State, *Actor, Card, Effect, TargetId, Tile, Affected);
				Shares.Init(100, Affected.Num());
				// Show the area: a blast around the point or unit, everything around the player, or a cleave's arc.
				if (!bAreaTraced && Effect.Who != ESimEffectWho::Target && Effect.Who != ESimEffectWho::Self)
				{
					bAreaTraced = true;
					FSimTrace Area;
					Area.Kind = ESimTraceKind::Burst;
					Area.Metres = Effect.Radius;
					const FSimUnit* AreaTarget = State.FindUnit(TargetId);
					if (Effect.Who == ESimEffectWho::EnemiesNearTarget)
					{
						Area.From = Area.To = Center;
						Area.Metres += AreaTarget ? AreaTarget->Radius : 0.0;
					}
					else if (Effect.Who == ESimEffectWho::Arc && AreaTarget)
					{
						const double Toward = SimGeo::AngleOf(AreaTarget->Position - Actor->Position);
						Area.Kind = ESimTraceKind::Swing;
						Area.From = Actor->Position;
						Area.To = AreaTarget->Position;
						Area.Metres = SimGeo::MeleeReach + Actor->Radius;
						Area.ArcFrom = Toward + 90.0;
						Area.ArcTo = Toward - 90.0;
					}
					else
					{
						Area.From = Area.To = Actor->Position;
						Area.Metres += Actor->Radius;
					}
					Area.UnitId = Affected.Num() > 0 ? Affected[0] : INDEX_NONE;
					OutEvents.Add(Area.ToEvent(State.Round, ActorId, Card.Id));
				}
			}

			for (int32 Entry = 0; Entry < Affected.Num(); ++Entry)
			{
				const int32 UnitId = Affected[Entry];
				const int32 Share = Shares[Entry];
				Actor = State.FindUnit(ActorId);
				const FSimUnit* Unit = State.FindUnit(UnitId);
				if (!Actor || !Actor->IsAlive() || !Unit
					|| (!Unit->IsAlive() && !(Effect.Type == ESimEffectType::Heal && SimRules::CanRedeem(State, *Actor, *Unit))))
				{
					continue;
				}

				const FSimCardHitContext& Context = CardEffectUsesCombinedContext(Effect) ? Combined : PerTarget.FindOrAdd(UnitId);
				if (!CardConditionHolds(Effect.Condition, Context, Unit, Actor) || CardSkipsForAnyTarget(Card, Effect, CardIsEnemyOf(*Actor, *Unit)))
				{
					continue;
				}

				const int32 Shift = CardAttributeShift(*Actor, Card);
				const int32 GoverningMod = Effect.ModifierAttribute != ESimAttribute::Count ? Actor->Attributes.Modifier(Effect.ModifierAttribute)
					: Actor->Attributes.Modifier(Actor->GoverningAttribute) + Shift;
				switch (Effect.Type)
				{
				case ESimEffectType::Attack:
				{
					FSimAttackMods Mods = CardAttackMods(Card, Effect, EmpowerDice + BonusDice + CardStealDice(*Actor, Effect) + CardStatusDice(Effect, *Unit));
					Mods.Loadout = SimCards::CardLoadout(Content, *Actor, Card);
					Mods.Extra += BonusFlat; // Mind Spike: rarity bonuses of the discarded cards
					if (Card.Delivery.bHeavySweep)
					{
						// Cleave with a lighter weapon: a narrower sweep (SimDelivery) for less damage.
						const FSimWeaponDef* Blade = Content.FindWeapon(Actor->MainHand);
						if (!(Blade && Blade->HasTag(ESimWeaponTags::Heavy)))
						{
							Mods.DamagePercent = Mods.DamagePercent * SimFormulas::LightSweepDamagePercent / 100;
						}
					}
					Mods.Accuracy += Shift;
					if (bAimed && Effect.Who == ESimEffectWho::Target)
					{
						Mods.bContact = true;
						Mods.DamagePercent = Mods.DamagePercent * Share / 100;
					}
					Mods.Extra += Mods.bAddDamageBonus ? Shift : 0;
					// Each earlier shot of this card on the same target makes the next one hit harder (Rapid Fire's Rare).
					if (Effect.StackPercent > 0)
					{
						int32 Earlier = 0;
						for (int32 Before = 0; Before < Entry; ++Before)
						{
							Earlier += Affected[Before] == UnitId ? 1 : 0;
						}
						Mods.DamagePercent += Mods.DamagePercent * Effect.StackPercent * Earlier / 100;
					}
					// Deadeye: past its range, every hit is a critical one.
					if (Effect.bAlwaysCrit || (Effect.CritBeyond > 0.0 && SimGeo::Gap(*Actor, *Unit) > Effect.CritBeyond))
					{
						Mods.bForceCrit = true;
					}
					if (Card.Id == FName(SimFormulas::ChaoticBoltCardId))
					{
						static const ESimDamageKind ChaosKinds[] = { ESimDamageKind::Arcane, ESimDamageKind::Fire, ESimDamageKind::Frost, ESimDamageKind::Lightning, ESimDamageKind::Psychic };
						Mods.Kind = ChaosKinds[State.CombatRng.RangeInclusive(0, UE_ARRAY_COUNT(ChaosKinds) - 1)];
					}
					// Echo (Phase A): an echo lands at its share.
					Mods.DamagePercent = Mods.DamagePercent * State.ResolvePercent / 100;
					// Momentum (Phase A): every stack adds to a card's weapon blow; a finisher spends them all for more.
					bool bSpendMomentum = false;
					if (const FSimStatusInstance* Stacks = Actor->FindStatus(ESimStatus::Momentum))
					{
						if (Mods.IsWeaponAttack())
						{
							const int32 PerStack = Effect.bMomentumFinisher ? SimFormulas::MomentumFinisherPercentPerStack : SimFormulas::MomentumPercentPerStack;
							Mods.DamagePercent += Mods.DamagePercent * PerStack * FMath::Max(1, Stacks->Magnitude) / 100;
							bSpendMomentum = Effect.bMomentumFinisher;
						}
					}
					const FSimAttackOutcome Outcome = SimRules::ResolveAttack(State, Content, ActorId, UnitId, Mods, OutEvents);
					if (State.bAwaitingDecision)
					{
						return;
					}
					if (bSpendMomentum)
					{
						SimRules::RemoveStatus(State, ActorId, ESimStatus::Momentum, OutEvents);
					}
					// Phase A riders: momentum built, a primed target set off, a killing blow's excess carried, bounces and returns.
					{
						const int32 StruckId = Outcome.StruckId != INDEX_NONE ? Outcome.StruckId : UnitId;
						if (Outcome.bHit && Effect.MomentumGain > 0 && !State.bCombatOver)
						{
							SimRules::ApplyStatus(State, ActorId, ESimStatus::Momentum, SimFormulas::MomentumTurns, ActorId, Effect.MomentumGain, OutEvents);
						}
						if (Outcome.bHit && Effect.bDetonates && !State.bCombatOver)
						{
							SimRules::Detonate(State, ActorId, StruckId, CardDamageKind(Card), OutEvents);
						}
						if (Effect.bOverkill && Outcome.bDowned && Outcome.Overkill > 0)
						{
							SimRules::CarryOverkill(State, ActorId, StruckId, Outcome.Overkill, OutEvents);
						}
						if ((Effect.Fork > 0 || Effect.Ricochet > 0 || Effect.bReturns) && Outcome.bRolled)
						{
							CardAfterBlow(State, Content, ActorId, Card, Effect, Mods, StruckId, Outcome.bHit, OutEvents);
							if (State.bAwaitingDecision)
							{
								return;
							}
						}
					}
					// Kinetic Momentum: a Force spell that hits shoves its target (collisions hurt).
					if (Outcome.bHit && !State.bCombatOver)
					{
						const FSimUnit* Shover = State.FindUnit(ActorId);
						const FSimUnit* Shoved = State.FindUnit(UnitId);
						if (Shover && Shoved && Shoved->IsAlive() && CardIsEnemyOf(*Shover, *Shoved) && CardIsEsperShove(*Shover, Card))
						{
							CardForcedStep(State, ActorId, UnitId, SimFormulas::EsperForcePush, true, OutEvents);
						}
					}
					FSimCardHitContext& Result = PerTarget.FindOrAdd(UnitId);
					Result.bAttacked = true;
					Result.bHit = Outcome.bHit;
					Result.bCrit = Outcome.bCrit;
					Result.Roll = Outcome.Roll;
					Combined.bAttacked = true;
					Combined.bHit |= Outcome.bHit;
					Combined.bCrit |= Outcome.bCrit;
					Combined.Roll = FMath::Max(Combined.Roll, Outcome.Roll);
					break;
				}
				case ESimEffectType::Damage:
				{
					FSimRange Range = Effect.Value;
					if (EmpowerDice > 0 && Range.IsRolled())
					{
						Range += Effect.StepRange() * EmpowerDice;
					}
					const int32 DamageMod = Effect.ModifierAttribute != ESimAttribute::Count ? GoverningMod : Actor->Stats.DamageBonus + Shift;
					const int32 Raw = SimCombatMath::TypedDamage(*Unit, CardDamageKind(Card),
						SimRange::Whole((Range.Roll(State.CombatRng) + (Effect.bAddModifier ? DamageMod : 0)) * Share / 100.0 * State.ResolvePercent / 100.0));
					const ESimPath ActorPath = Actor->Path;
					const bool bEnemyHit = CardIsEnemyOf(*Actor, *Unit);
					const int32 Landed = SimRules::DealDamage(State, ActorId, UnitId, Raw, Effect.Piercing, false, false, OutEvents);
					const int32 Excess = State.LastOverkill;
					if (Effect.bOverkill && Excess > 0)
					{
						SimRules::CarryOverkill(State, ActorId, UnitId, Excess, OutEvents);
					}
					if (Effect.bDetonates && Landed > 0 && bEnemyHit && !State.bCombatOver)
					{
						SimRules::Detonate(State, ActorId, UnitId, CardDamageKind(Card), OutEvents);
					}
					if (Landed > 0 && bEnemyHit && !State.bCombatOver && CardIsEsperShove(*State.FindUnit(ActorId), Card))
					{
						const FSimUnit* Shoved = State.FindUnit(UnitId);
						if (Shoved && Shoved->IsAlive())
						{
							CardForcedStep(State, ActorId, UnitId, SimFormulas::EsperForcePush, true, OutEvents);
						}
					}
					Actor = State.FindUnit(ActorId);
					// Cross-class combos: Evoker damage spells expose, Enchanter spells Slow.
					const FSimUnit* Hit = State.FindUnit(UnitId);
					if (Landed > 0 && bEnemyHit && Hit && Hit->IsAlive() && CardIsSpell(Card))
					{
						if (ActorPath == ESimPath::Overchannel)
						{
							SimRules::ApplyStatus(State, UnitId, ESimStatus::Exposed, SimFormulas::ExposedDuration, ActorId, 0, OutEvents);
						}
						else if (ActorPath == ESimPath::BindingWeave)
						{
							SimRules::ApplyStatus(State, UnitId, ESimStatus::Slowed, SimFormulas::BindingSlowTurns, ActorId, 0, OutEvents);
						}
					}
					break;
				}
				case ESimEffectType::Heal:
				{
					const int32 HPBefore = Unit->HP;
					const FSimRange Step = Effect.StepRange();
					double HealAmount = Effect.Value.Roll(State.CombatRng) + (Effect.bAddModifier ? GoverningMod : 0);
					if (ExtraSupportDice > 0 && Effect.Value.IsRolled())
					{
						HealAmount += (Step * ExtraSupportDice).Roll(State.CombatRng);
					}
					if (Actor->Path == ESimPath::Redemption && Effect.Value.IsRolled())
					{
						const int32 MenderDice = SimFormulas::MenderHealDice(Actor->Level);
						HealAmount += (Step * MenderDice).Roll(State.CombatRng);
						// Divine Boost: the heal's rolled part again, when the target needs it (or is being redeemed).
						const FSimRange AllRolled = Effect.Value + Step * MenderDice;
						const double BoostedAverage = 2.0 * AllRolled.Average() + (Effect.bAddModifier ? GoverningMod : 0);
						const int32 Missing = Unit->Stats.MaxHP - FMath::Max(0, Unit->HP);
						if (Actor->DivineBoostsLeft > 0
							&& (!Unit->IsAlive() || Missing * 100.0 >= BoostedAverage * SimFormulas::DivineBoostMinUsePercent))
						{
							FSimUnit* Booster = State.FindUnit(ActorId);
							--Booster->DivineBoostsLeft;
							HealAmount += AllRolled.Roll(State.CombatRng);
							FSimEvent Boost = SimRules::MakeEvent(State, ESimEventType::PathTriggered, ActorId, UnitId);
							Boost.Name = FName(TEXT("DivineBoost"));
							Boost.Value = SimRange::Whole(AllRolled.Average());
							OutEvents.Add(Boost);
							Actor = Booster;
						}
					}
					SimRules::Heal(State, ActorId, UnitId, SimRange::Whole(HealAmount * State.ResolvePercent / 100.0), OutEvents);
					const FSimUnit* Healed = State.FindUnit(UnitId);
					if (UnitId != ActorId && Healed && Healed->HP > HPBefore)
					{
						if (!bSupportGranted && Actor->ResourceOnSupport > 0)
						{
							bSupportGranted = true;
							SimRules::ChangeResource(State, ActorId, Actor->ResourceOnSupport, OutEvents);
						}
					}
					break;
				}
				case ESimEffectType::Guard:
				{
					const int32 Amount = SimRange::Whole(Effect.Value.Roll(State.CombatRng) + (Effect.bAddModifier ? GoverningMod : 0)
						+ (ExtraSupportDice > 0 && Effect.Value.IsRolled() ? (Effect.StepRange() * ExtraSupportDice).Roll(State.CombatRng) : 0.0))
						* State.ResolvePercent / 100;
					SimRules::GainGuard(State, UnitId, Amount, OutEvents, ActorId);
					if (UnitId != ActorId && Amount > 0 && !bSupportGranted && Actor->ResourceOnSupport > 0)
					{
						bSupportGranted = true;
						SimRules::ChangeResource(State, ActorId, Actor->ResourceOnSupport, OutEvents);
					}
					break;
				}
				case ESimEffectType::ApplyStatus:
				{
					int32 Magnitude = (Effect.Status == ESimStatus::Poisoned && Effect.Magnitude <= 0)
						? SimFormulas::DefaultPoisonDamage : Effect.Magnitude;
					if (Effect.Status == ESimStatus::Sundered && Magnitude <= 0)
					{
						Magnitude = SimFormulas::SunderedDefaultArmor;
					}
					// Trick Shot: the taunt pulls it toward the picked ally, not the archer.
					const FSimUnit* Picked = Effect.bSourcePick ? State.FindUnit(PickedAlly) : nullptr;
					const int32 SourceId = Picked && Picked->IsAlive() ? PickedAlly : ActorId;
					SimRules::ApplyStatus(State, UnitId, Effect.Status, Effect.Duration + ExtraTurns, SourceId, Magnitude, OutEvents);
					// Mental Atrophy's Rare and Brain Rot ride on the status itself.
					if (Effect.bSpreads || Effect.bWeakens)
					{
						if (FSimUnit* Bearer = State.FindUnit(UnitId))
						{
							const ESimStatus Applied = Effect.Status;
							if (FSimStatusInstance* Instance = Bearer->Statuses.FindByPredicate([Applied](const FSimStatusInstance& Each) { return Each.Status == Applied; }))
							{
								Instance->bSpreads |= Effect.bSpreads;
								Instance->bWeakens |= Effect.bWeakens;
							}
						}
					}
					break;
				}
				case ESimEffectType::RemoveStatus:
					SimRules::RemoveStatus(State, UnitId, Effect.Status, OutEvents);
					break;
				case ESimEffectType::Push:
				case ESimEffectType::Pull:
				{
					// From the blast (Meteor) rather than the player, when asked and there was one.
					const FSimPos PushFrom = Effect.bFromImpact ? (bAimed && Cast.Landed.IsSet() ? Cast.Landed : Center) : FSimPos::Unset();
					CardForcedStep(State, ActorId, UnitId, Effect.Distance, Effect.Type == ESimEffectType::Push, OutEvents, PushFrom,
						Effect.SlamStatus, Effect.SlamDuration, Effect.SlamDamage, CardDamageKind(Card));
					break;
				}
				case ESimEffectType::StripGuard:
					if (FSimUnit* Stripped = State.FindUnit(UnitId))
					{
						if (Stripped->Guard > 0)
						{
							FSimEvent Strip = SimRules::MakeEvent(State, ESimEventType::PathTriggered, ActorId, UnitId);
							Strip.Name = FName(TEXT("StripGuard"));
							Strip.Value = Stripped->Guard;
							OutEvents.Add(Strip);
							Stripped->Guard = 0;
						}
					}
					break;
				case ESimEffectType::Draw:
					SimRules::DrawCards(State, UnitId, Effect.Amount, OutEvents);
					break;
				case ESimEffectType::GainResource:
					SimRules::ChangeResource(State, UnitId, CardResourceGain(State, *Actor, Effect), OutEvents);
					break;
				case ESimEffectType::StealCard:
					SimRules::StealCard(State, ActorId, UnitId, OutEvents);
					break;
				case ESimEffectType::BreakIntent:
					SimRules::BreakIntent(State, UnitId, ActorId, OutEvents);
					break;
				case ESimEffectType::GainOmen:
					SimRules::GainOmens(State, UnitId, Effect.Amount, OutEvents);
					break;
				case ESimEffectType::SummonIllusion:
					SimRules::SummonIllusion(State, ActorId, Effect.Amount, Effect.Duration, Effect.Radius, OutEvents);
					break;
				case ESimEffectType::Purge:
					SimRules::Purge(State, ActorId, UnitId, Effect.Amount, Effect.Magnitude > 0, OutEvents);
					break;
				default:
					break;
				}

				if (SimRules::CheckCombatOver(State, OutEvents))
				{
					return;
				}
			}
		}

		if (State.bCombatOver || State.bAwaitingDecision)
		{
			return;
		}
		// Sudden Grace (Godtouched): SuddenGraceBothPercent of the time, the other half lands too.
		if (Card.Id == FName(SimFormulas::SuddenGraceCardId))
		{
			CardSuddenGraceRider(State, ActorId, TargetId, OutEvents);
		}
		// Holy surge (Godtouched): a surged card also rolls the holy surge table.
		if (bSurge)
		{
			const FSimUnit* Surger = State.FindUnit(ActorId);
			if (Surger && Surger->IsAlive() && Surger->bHolySurge)
			{
				CardHolySurge(State, ActorId, OutEvents);
			}
		}
	}

	namespace
	{
		/** What one blow of an Attack that connected is worth against Target, crits included, before the HP cap. */
		double CardConnectedDamage(const FSimContent& Content, const FSimUnit& Actor, const FSimUnit& Target, const FSimAttackMods& Mods)
		{
			const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Actor, Mods.Loadout);
			if (!Profile.IsValid())
			{
				return 0.0;
			}
			const double Hit = CardAverageAttackDamage(Content, Actor, Target, Mods);
			const double CritExtra = ((Mods.Weapon > 0.0 && Profile.Damage.IsRolled() ? Profile.Damage.Average() * Mods.Weapon : 0.0)
				+ (Mods.Extra.IsRolled() ? Mods.Extra.Average() : 0.0)) * (Profile.CritMultiplier - 1.0) * (Mods.bHalfDamage ? 0.5 : 1.0)
				* Mods.DamagePercent / 100.0;
			return Hit + SimCombatMath::CritChance(Profile.CritChance) * CritExtra;
		}

		/** A chain that starts at First: every link connects; damage to our own side counts against it. */
		double CardChainValueFrom(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card,
			const FSimCardEffect& Effect, const FSimUnit& First, int32 EmpowerDice)
		{
			double Total = 0.0;
			TArray<int32> Hit;
			const FSimUnit* Current = &First;
			const int32 Links = 1 + CardHops(Actor, Effect);
			for (int32 Link = 0; Link < Links && Current; ++Link)
			{
				Hit.Add(Current->Id);
				FSimAttackMods Mods = CardAttackMods(Card, Effect, EmpowerDice);
				Mods.DamagePercent = FMath::Max(0, 100 - Link * SimFormulas::ChainFalloffPercent);
				Mods.bContact = true;
				const double Dealt = FMath::Min(CardConnectedDamage(Content, Actor, *Current, Mods), static_cast<double>(Current->HP));
				Total += CardIsEnemyOf(Actor, *Current) ? Dealt : (Current->Team == Actor.Team ? -SimFormulas::FriendlyFireWeight * Dealt : 0.0);
				Current = CardNextHop(State, Actor, Current->Position, Current->Radius, Effect.Radius, Hit, false, true);
			}
			return Total;
		}
	}

	void ResolveEcho(FSimState& State, const FSimContent& Content, int32 ActorId, const FSimPendingEcho& Echo, TArray<FSimEvent>& OutEvents)
	{
		const FSimCardDef* Card = Content.FindCard(Echo.CardId);
		const FSimUnit* Actor = State.FindUnit(ActorId);
		if (!Card || !Actor || !Actor->IsAlive())
		{
			return;
		}
		const bool bUnitTarget = Card->Target != ESimCardTarget::Tile && Card->Target != ESimCardTarget::Self;
		const FSimUnit* Target = bUnitTarget ? State.FindUnit(Echo.TargetId) : nullptr;
		FSimEvent Event = SimRules::MakeEvent(State, ESimEventType::PathTriggered, ActorId, bUnitTarget ? Echo.TargetId : ActorId);
		Event.Name = FName(TEXT("Echo"));
		Event.Value = Echo.Percent;
		if (bUnitTarget && (!Target || !Target->IsAlive()))
		{
			Event.Value = 0; // fizzled: its target is gone
			OutEvents.Add(Event);
			return;
		}
		OutEvents.Add(Event);
		const int32 Before = State.ResolvePercent;
		State.ResolvePercent = FMath::Clamp(Echo.Percent, 1, 100);
		ON_SCOPE_EXIT
		{
			State.ResolvePercent = Before;
		};
		Resolve(State, Content, ActorId, *Card, bUnitTarget ? Echo.TargetId : (Card->Target == ESimCardTarget::Self ? ActorId : INDEX_NONE),
			Echo.Tile, OutEvents, false);
	}

	double EstimateBasicAttack(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimUnit& Target)
	{
		double HitChance = 0.0;
		// The loadout the attack would use from here (SimCombat: the usual one if it reaches, else the other).
		FSimAttackMods BasicMods;
		SimCombatMath::BasicAttackLoadout(State, Content, Actor, Target, ESimLoadout::Primary, BasicMods.Loadout);
		// Extra attacks (heroes at 5, 11, 17): later swings are worth about as much, capped by what's left of the target.
		const double PerSwing = CardExpectedAttackValue(State, Content, Actor, Target, BasicMods, HitChance);
		const int32 Swings = Actor.bHero ? SimFormulas::AttacksPerAction(Actor.Level) : 1;
		double Total = PerSwing * Swings;
		FSimRange OffHandDamage;
		if (BasicMods.Loadout == ESimLoadout::Melee && SimCombatMath::GetOffHandDamage(Content, Actor, OffHandDamage))
		{
			FSimAttackMods OffHandMods;
			OffHandMods.Loadout = ESimLoadout::Melee;
			OffHandMods.Weapon = 0.0;
			OffHandMods.Extra = OffHandDamage;
			double OffHandChance = 0.0;
			Total += CardExpectedAttackValue(State, Content, Actor, Target, OffHandMods, OffHandChance);
		}
		return Total <= PerSwing ? PerSwing : FMath::Min(Total, FMath::Max(PerSwing, static_cast<double>(Target.HP)));
	}

	double EstimateValue(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card,
		const FSimCardTargetOption& Option)
	{
		double Total = 0.0;
		// Overchannel: the AI empowers with all it can spare (SimController), so value the spell that way.
		const bool bSurge = Actor.Path == ESimPath::WildMagic && Actor.Hand.Contains(Card.Id) && Actor.FreshDraws.Contains(Card.Id);
		const int32 EmpowerDice = OverchannelDice(State, Actor, Card, SimFormulas::OverchannelCap(Actor.Level), false)
			+ (bSurge ? SimFormulas::WildSurgeDice(Card.Cost) : 0) + CardEsperForceDice(Actor, Card)
			+ (Card.Id == FName(SimFormulas::SuddenGraceCardId) ? SimFormulas::CantripDice(Actor.Level) - 1 : 0)
			+ (Actor.Path == ESimPath::WildMagic && !Actor.bHolySurge && IsDamageSpell(Card) ? SimFormulas::WildMagicDamageDice : 0);
		// Sudden Grace (batch 4) grows like the other cantrips: CantripDice d6s, heal or smite.
		const int32 GraceDice = Card.Id == FName(SimFormulas::SuddenGraceCardId) ? SimFormulas::CantripDice(Actor.Level) - 1 : 0;
		const int32 ExtraSupportDice = (bSurge ? SimFormulas::WildSurgeDice(Card.Cost) : 0) + GraceDice;
		TMap<int32, double> HitChanceByTarget;
		double BestHitChance = 0.0;
		const double CritChance = SimCombatMath::CritChance(Actor.Stats.CritChance);
		// Collision combat: an aimed card's Target effects land on what its sampled casts struck, each weighed by how
		// often it was struck (and its share of the damage). Our own side caught in it counts against it.
		const bool bAimed = Card.IsAimed();
		FSimCastPreview AimPreview;
		if (bAimed)
		{
			const int32 AimedId = Card.Target == ESimCardTarget::Tile || Card.Target == ESimCardTarget::Self ? INDEX_NONE : Option.TargetId;
			SimDelivery::Preview(State, Content, Actor, Card, CardAimPoint(State, Actor, Card, Option.TargetId, Option.Tile),
				SimFormulas::AIPreviewCasts, AimPreview, AimedId);
		}

		for (const FSimCardEffect& Effect : Card.Effects)
		{
			if (Effect.Type == ESimEffectType::Move)
			{
				// Worth it when it turns "can't attack" into "can attack" this turn.
				if (!Actor.Budget.bPrimaryUsed && !CardCanAttackAnyoneFrom(State, Content, Actor, Actor.Position)
					&& CardCanAttackAnyoneFrom(State, Content, Actor, Option.Tile))
				{
					Total += 3.0;
				}
				// A shooter or caster stuck in melee: worth it when it gets clear (more when it doesn't provoke on the way).
				else if (Option.Tile.IsSet() && SimCombatMath::IsEngaged(State, Actor) && SimCombatMath::GetAttackProfile(Content, Actor).bRanged)
				{
					FSimUnit Clear = Actor;
					Clear.Position = Option.Tile;
					if (!SimCombatMath::IsEngaged(State, Clear))
					{
						Total += Effect.bNoProvoke ? CardEscapeValue : CardEscapeValue * 0.5;
					}
				}
				continue;
			}
			if (Effect.Type == ESimEffectType::CreateTerrain)
			{
				Total += 0.5;
				continue;
			}
			if (Effect.Type == ESimEffectType::Swap)
			{
				if (const FSimUnit* Other = State.FindUnit(Option.TargetId))
				{
					Total += CardSwapValue(State, Content, Actor, *Other);
				}
				continue;
			}
			if (Effect.Type == ESimEffectType::AllyStrike)
			{
				// Each ally next to the target swings, about as likely as the card's own attack lands.
				const FSimUnit* Mark = State.FindUnit(Option.TargetId);
				if (Mark)
				{
					const double Weight = Effect.Condition.Type == ESimConditionType::OnHit ? FMath::Max(BestHitChance, 0.5) : 1.0;
					for (const FSimUnit& Ally : State.Units)
					{
						if (Ally.Id != Actor.Id && Ally.Team == Actor.Team && Ally.IsAlive() && !Ally.LosesTurns() && !Ally.bIllusion
							&& SimGeo::Within(SimGeo::Gap(Ally, *Mark), Effect.Radius)
							&& SimCombatMath::CanAttackFrom(State, SimCombatMath::GetAttackProfile(Content, Ally), Ally, Ally.Position, *Mark))
						{
							Total += Weight * EstimateBasicAttack(State, Content, Ally, *Mark);
						}
					}
				}
				continue;
			}
			if (Effect.Type == ESimEffectType::Chain && bAimed)
			{
				// The chain starts from whoever the cast struck first.
				for (const TPair<int32, double>& First : AimPreview.FirstChance)
				{
					if (const FSimUnit* Unit = State.FindUnit(First.Key))
					{
						Total += First.Value * CardChainValueFrom(State, Content, Actor, Card, Effect, *Unit, EmpowerDice);
					}
				}
				continue;
			}
			if (Effect.Type == ESimEffectType::Chain || Effect.Type == ESimEffectType::Missiles)
			{
				Total += CardEstimateChainOrMissiles(State, Content, Actor, Card, Effect, Option.TargetId, EmpowerDice);
				continue;
			}

			// Phase A: zones, summons and walls.
			if (Effect.Type == ESimEffectType::CreateZone || Effect.Type == ESimEffectType::Summon || Effect.Type == ESimEffectType::CreateWall)
			{
				const FSimPos At = Effect.bAtSelf ? Actor.Position : CardCenter(State, Option.TargetId, Option.Tile);
				if (Effect.Type == ESimEffectType::CreateWall)
				{
					Total += SimCombatMath::IsEngaged(State, Actor) ? 0.5 : 1.0;
				}
				else
				{
					Total += CardZoneValue(State, Actor, Effect.Zone, At, CardDamageKind(Card));
					if (Effect.Type == ESimEffectType::Summon)
					{
						Total += 0.15 * FMath::Max(1, Effect.Amount); // a body in the way soaks a little
					}
				}
				continue;
			}

			const bool bAimedTarget = bAimed && Effect.Who == ESimEffectWho::Target && Effect.Type != ESimEffectType::SummonIllusion;
			TArray<int32> Affected;
			if (bAimedTarget)
			{
				for (const TPair<int32, double>& Struck : AimPreview.StruckChance)
				{
					Affected.Add(Struck.Key);
				}
			}
			else
			{
				CollectAffected(State, Actor, Card, Effect, Option.TargetId, Option.Tile, Affected);
			}
			for (const int32 UnitId : Affected)
			{
				const FSimUnit* Unit = State.FindUnit(UnitId);
				if (!Unit || (bAimedTarget && !Unit->IsAlive()))
				{
					continue;
				}
				const double StruckChance = bAimedTarget ? AimPreview.StruckChance.FindRef(UnitId) : 1.0;
				const double DamageShare = bAimedTarget ? AimPreview.DamageShare.FindRef(UnitId) : 1.0;
				if (bAimedTarget && Effect.Type != ESimEffectType::Attack)
				{
					HitChanceByTarget.FindOrAdd(UnitId, StruckChance);
				}

				// Condition as a probability.
				const double* KnownHitChance = HitChanceByTarget.Find(UnitId);
				const double HitChance = CardEffectUsesCombinedContext(Effect) ? BestHitChance : (KnownHitChance ? *KnownHitChance : 0.0);
				double Weight = 1.0;
				switch (Effect.Condition.Type)
				{
				case ESimConditionType::OnHit:          Weight = HitChance; break;
				case ESimConditionType::OnMiss:         Weight = 1.0 - HitChance; break;
				case ESimConditionType::OnCrit:         Weight = CritChance; break;
				case ESimConditionType::RollAtLeast:    Weight = FMath::Clamp(101 - Effect.Condition.Value, 0, 100) / 100.0; break;
				default:
					Weight = CardConditionHolds(Effect.Condition, FSimCardHitContext(), Unit) ? 1.0 : 0.0;
					break;
				}
				if (bAimedTarget)
				{
					// What it struck: an "on a hit" rider lands on every unit struck, nothing lands on one it missed.
					Weight = Effect.Condition.Type == ESimConditionType::OnHit ? StruckChance
						: (Effect.Condition.Type == ESimConditionType::OnMiss ? 0.0 : Weight * StruckChance);
				}
				if (Weight <= 0.0)
				{
					continue;
				}

				const bool bEnemy = CardIsEnemyOf(Actor, *Unit);
				if (CardSkipsForAnyTarget(Card, Effect, bEnemy))
				{
					continue;
				}
				const int32 Shift = CardAttributeShift(Actor, Card);
				const int32 GoverningMod = Effect.ModifierAttribute != ESimAttribute::Count ? Actor.Attributes.Modifier(Effect.ModifierAttribute)
					: Actor.Attributes.Modifier(Actor.GoverningAttribute) + Shift;
				double Value = 0.0;
				switch (Effect.Type)
				{
				case ESimEffectType::Attack:
				{
					double Chance = 0.0;
					// Hurl (Esper cantrip): CantripDice dice, as SimCombat rolls it.
					const int32 HurlDice = Card.Id == FName(SimFormulas::HurlCardId) ? SimFormulas::CantripDice(Actor.Level) - 1 : 0;
					FSimAttackMods EstimateMods = CardAttackMods(Card, Effect, EmpowerDice + HurlDice + CardStealDice(Actor, Effect) + CardStatusDice(Effect, *Unit));
					EstimateMods.Loadout = SimCards::CardLoadout(Content, Actor, Card);
					EstimateMods.Accuracy += Shift;
					EstimateMods.Extra += EstimateMods.bAddDamageBonus ? Shift : 0;
					if (bAimedTarget)
					{
						// Weighed by the strikes: Weight carries how often it was struck, so the share is per strike.
						EstimateMods.bContact = true;
						Value = CardExpectedAttackValue(State, Content, Actor, *Unit, EstimateMods, Chance) * DamageShare / FMath::Max(StruckChance, 1e-6);
						Chance = StruckChance;
					}
					else
					{
						Value = CardExpectedAttackValue(State, Content, Actor, *Unit, EstimateMods, Chance);
					}
					// Kinetic Momentum: the shove's collision, weighed by the hit.
					if (bEnemy && CardIsEsperShove(Actor, Card))
					{
						const FSimUnit* Blocker = nullptr;
						const double Short = CardPushShortfall(State, Actor, *Unit, SimFormulas::EsperForcePush, Blocker) / SimGeo::TileSize;
						Value += Chance * Short * (SimFormulas::KineticMomentumDie + 1) * 0.5 * (Blocker && CardIsEnemyOf(Actor, *Blocker) ? 2.0 : 1.0);
					}
					// Phase A riders: momentum, bounces, a return, a detonation, the overkill.
					if (bEnemy)
					{
						const double Blow = Value;
						if (const FSimStatusInstance* Stacks = Actor.FindStatus(ESimStatus::Momentum))
						{
							const int32 PerStack = Effect.bMomentumFinisher ? SimFormulas::MomentumFinisherPercentPerStack : SimFormulas::MomentumPercentPerStack;
							Value += Blow * PerStack * FMath::Max(1, Stacks->Magnitude) / 100.0;
						}
						if (Effect.MomentumGain > 0)
						{
							Value += Chance * 0.5 * Effect.MomentumGain;
						}
						if (Effect.Fork > 0 || Effect.Ricochet > 0)
						{
							const double Range = Effect.BounceRange > 0.0 ? Effect.BounceRange : SimFormulas::BounceRangeMetres;
							int32 Near = 0;
							for (const FSimUnit& Other : State.Units)
							{
								Near += Other.Id != Unit->Id && Other.IsAlive() && CardIsEnemyOf(Actor, Other) && SimGeo::Within(SimGeo::Gap(Other, *Unit), Range) ? 1 : 0;
							}
							const int32 Bounces = FMath::Min(Near, Effect.Fork) + FMath::Min(FMath::Max(0, Near - Effect.Fork), Effect.Ricochet);
							Value += Blow * Bounces * (Effect.BouncePercent > 0 ? Effect.BouncePercent : SimFormulas::BouncePercent) / 100.0;
						}
						if (Effect.bReturns)
						{
							Value += 0.25 * Blow * (Effect.ReturnPercent > 0 ? Effect.ReturnPercent : SimFormulas::ReturnPercent) / 100.0;
						}
						if (Effect.bDetonates)
						{
							if (const FSimStatusInstance* Charge = Unit->FindStatus(ESimStatus::Primed))
							{
								Value += Chance * FMath::Max(1, Charge->Magnitude) * 1.5;
							}
						}
						if (Effect.bOverkill)
						{
							Value += 0.1 * Blow;
						}
					}
					HitChanceByTarget.Add(UnitId, Chance);
					BestHitChance = FMath::Max(BestHitChance, Chance);
					break;
				}
				case ESimEffectType::Damage:
				{
					FSimRange Range = Effect.Value;
					if (EmpowerDice > 0 && Range.IsRolled())
					{
						Range += Effect.StepRange() * EmpowerDice;
					}
					const double Raw = (Range.Average() + (Effect.bAddModifier ? Actor.Stats.DamageBonus : 0))
						* SimCombatMath::DamageKindScale(*Unit, CardDamageKind(Card));
					const double Dealt = FMath::Max(1.0, FMath::Max(Raw - FMath::Max(0, Unit->GetArmor() - Effect.Piercing), Raw / 3.0));
					Value = FMath::Min(Dealt * (bAimedTarget ? DamageShare / FMath::Max(StruckChance, 1e-6) : 1.0), static_cast<double>(Unit->HP));
					if (!bEnemy && !bAimedTarget)
					{
						Value = -Value * (Unit->IsBloodied() ? 1.0 : 0.5); // hurting yourself (Blood Frenzy) is a cost
					}
					break;
				}
				case ESimEffectType::Heal:
				{
					double Amount = Effect.Value.Average() + (Effect.bAddModifier ? GoverningMod : 0);
					if (ExtraSupportDice > 0 && Effect.Value.IsRolled())
					{
						Amount += ExtraSupportDice * Effect.StepRange().Average();
					}
					if (Actor.Path == ESimPath::Redemption && Effect.Value.IsRolled())
					{
						Amount += SimFormulas::MenderHealDice(Actor.Level) * Effect.StepRange().Average();
					}
					Value = FMath::Min(Amount, static_cast<double>(Unit->Stats.MaxHP - Unit->HP)) * (Unit->IsBloodied() ? 1.0 : 0.4);
					if (!Unit->IsAlive())
					{
						// Redemption: a hero back in the fight is worth its turns, not just the HP.
						Value = Amount + 12.0 + Unit->Level;
					}
					break;
				}
				case ESimEffectType::Guard:
				{
					const double Amount = Effect.Value.Average() + (Effect.bAddModifier ? GoverningMod : 0)
						+ (Effect.Value.IsRolled() ? ExtraSupportDice * Effect.StepRange().Average() : 0.0);
					Value = Amount * (SimCombatMath::IsEngaged(State, *Unit) ? 0.6 : 0.2);
					break;
				}
				case ESimEffectType::ApplyStatus:
				{
					const bool bAlreadyHas = Unit->HasStatus(Effect.Status);
					const bool bHelpful = CardIsHelpfulStatus(Effect.Status);
					if (!bAlreadyHas && bEnemy != bHelpful)
					{
						// Haste on yourself loses this turn's worth: it ticks at the end of the turn it's cast.
						const int32 Duration = ((Effect.Status == ESimStatus::Hasted && Unit->Id == Actor.Id) ? Effect.Duration - 1 : Effect.Duration)
							+ (bSurge ? SimFormulas::WildSurgeTurns : 0);
						Value = CardStatusWeight(Effect.Status, *Unit, Duration, Effect.Magnitude);
						// Pulling an enemy off a softer ally is worth the damage it meant to deal them.
						if (Effect.Status == ESimStatus::Taunted)
						{
							Value += CardRedirectValue(State, Actor, *Unit);
						}
						else if (Effect.Status == ESimStatus::Marked)
						{
							Value += 0.4 * CardRedirectValue(State, Actor, *Unit);
						}
						// Setting the target up for an ally's path (Rooted / Stunned for an Assassin, Marked / Slowed for a
						// Marksman) is worth about that ally's extra die.
						if (bEnemy)
						{
							FSimUnit Probe = *Unit;
							FSimStatusInstance Added;
							Added.Status = Effect.Status;
							Added.Duration = Effect.Duration;
							Probe.Statuses.Add(Added);
							for (const FSimUnit& Ally : State.Units)
							{
								if (Ally.Id != Actor.Id && Ally.Team == Actor.Team && Ally.IsAlive()
									&& !SimCombatMath::IsSetUpFor(Ally, *Unit) && SimCombatMath::IsSetUpFor(Ally, Probe))
								{
									Value += 2.0;
									break;
								}
							}
						}
						// Binding Weave: control on an enemy draws the Enchanter a card each turn it holds.
						if (bEnemy && Actor.Path == ESimPath::BindingWeave && CardIsEnemyControl(Effect.Status))
						{
							Value += FMath::Min(Effect.Duration, 2) * 0.8;
						}
					}
					break;
				}
				case ESimEffectType::RemoveStatus:
					Value = (!bEnemy && Unit->HasStatus(Effect.Status)) ? 2.0 : 0.0;
					break;
				case ESimEffectType::Push:
				case ESimEffectType::Pull:
				{
					Value = bEnemy ? 0.5 : 0.0;
					// Shoving an enemy off a shooter or caster (you or an ally) frees them to shoot.
					if (bEnemy && Effect.Type == ESimEffectType::Push && CardPushFreesShooter(State, Content, Actor, *Unit))
					{
						Value += CardEscapeValue * 0.8;
					}
					// Kinetic Momentum (Esper): a push that slams it into something deals 1-8 per short 1.5 m, to both in a
					// collision (another enemy is a bonus, an ally a cost).
					// The card's own slam damage (Fling) counts the same way, for anyone.
					const bool bMomentumSlam = Actor.Path == ESimPath::KineticMomentum;
					if (bEnemy && Effect.Type == ESimEffectType::Push && (bMomentumSlam || Effect.SlamDamage.IsPositive()))
					{
						const FSimUnit* Blocker = nullptr;
						const double Short = CardPushShortfall(State, Actor, *Unit, Effect.Distance, Blocker) / SimGeo::TileSize;
						const double Slam = Short * ((bMomentumSlam ? (SimFormulas::KineticMomentumDie + 1) * 0.5 : 0.0) + Effect.SlamDamage.Average());
						Value += FMath::Min(Slam, static_cast<double>(Unit->HP));
						if (Blocker && Blocker->Id != Unit->Id)
						{
							Value += CardIsEnemyOf(Actor, *Blocker) ? FMath::Min(Slam, static_cast<double>(Blocker->HP)) : -Slam;
						}
					}
					break;
				}
				case ESimEffectType::Draw:
					Value = bEnemy ? 0.0 : 1.5 * Effect.Amount;
					break;
				case ESimEffectType::GainResource:
				{
					// Worth what fits under the cap.
					const int32 Room = FMath::Max(0, Unit->ResourceMax - Unit->ResourceCurrent);
					const int32 Gain = CardResourceGain(State, Actor, Effect);
					Value = bEnemy ? 0.0 : CardResourceValue * FMath::Min(Gain, Room);
					break;
				}
				case ESimEffectType::StealCard:
					// A card for us, one less for them; more if it is the card it meant to play.
					if (bEnemy && Unit->Hand.Num() > 0)
					{
						const FSimIntent* Plan = State.FindIntent(Unit->Id);
						Value = 2.0 + ((Plan && Plan->IsPending() && !Plan->CardId.IsNone()) ? 0.5 * FMath::Max(0.f, Plan->Value) / Unit->Hand.Num() : 0.0);
					}
					break;
				case ESimEffectType::BreakIntent:
				{
					const FSimIntent* Plan = State.FindIntent(Unit->Id);
					if (bEnemy && Plan && Plan->IsPending())
					{
						Value = Plan->CardId.IsNone() ? CardStatusWeight(ESimStatus::Dazzled, *Unit, SimFormulas::SleightDazzleTurns, 0)
							: 0.6 * FMath::Max(0.f, Plan->Value);
					}
					break;
				}
				case ESimEffectType::GainOmen:
				{
					const int32 Room = FMath::Max(0, SimFormulas::OmenMax - Unit->Omens.Num());
					Value = bEnemy ? 0.0 : 2.0 * FMath::Min(Effect.Amount, Room);
					break;
				}
				case ESimEffectType::Purge:
				{
					if (bEnemy)
					{
						int32 Left = Effect.Amount > 0 ? Effect.Amount : 99;
						for (const FSimStatusInstance& Instance : Unit->Statuses)
						{
							if (Left > 0 && CardIsHelpfulStatus(Instance.Status))
							{
								Value += FMath::Max(0.5, CardStatusWeightRaw(Instance.Status, *Unit, Instance.Duration, Instance.Magnitude));
								--Left;
							}
						}
						Value += Effect.Magnitude > 0 ? 0.6 * Unit->Guard : 0.0;
					}
					break;
				}
				case ESimEffectType::SummonIllusion:
				{
					// Worth the hits it soaks: each enemy its taunt reaches spends its planned attack on it instead
					// (a boss both turns), up to what the double can take.
					FSimPos Tile;
					int32 Reached = 0;
					if (bEnemy || !SimRules::FindIllusionSpot(State, Actor, Effect.Radius, Tile, Reached) || Reached <= 0)
					{
						break;
					}
					double Diverted = 0.0;
					for (const FSimUnit& Foe : State.Units)
					{
						if (!Foe.IsAlive() || Foe.Team == Actor.Team || Foe.Team == ESimTeam::Neutral || !SimGeo::Within(SimGeo::GapToPoint(Foe, Tile), Effect.Radius))
						{
							continue;
						}
						const FSimIntent* Plan = State.FindIntent(Foe.Id);
						const FSimUnit* Aim = Plan && Plan->IsPending() ? State.FindUnit(Plan->TargetId) : nullptr;
						const double Hit = Aim && Aim->Team == Actor.Team ? EstimateBasicAttack(State, Content, Foe, *Aim) : 0.0;
						Diverted += Hit * (Foe.Tier == ESimTier::Boss ? 2.0 : 1.0);
					}
					Value = FMath::Min(Diverted, 3.0 * Effect.Amount);
					break;
				}
				default:
					break;
				}
				// Caught in our own aimed card: a harmful effect on our side counts against it.
				if (bAimedTarget && !bEnemy && Unit->Team == Actor.Team)
				{
					const bool bHarm = Effect.Type == ESimEffectType::Attack || Effect.Type == ESimEffectType::Damage
						|| Effect.Type == ESimEffectType::Push || Effect.Type == ESimEffectType::Pull
						|| (Effect.Type == ESimEffectType::ApplyStatus && !CardIsHelpfulStatus(Effect.Status));
					if (bHarm)
					{
						const double Harm = Effect.Type == ESimEffectType::ApplyStatus ? CardStatusWeightRaw(Effect.Status, *Unit, Effect.Duration, Effect.Magnitude)
							: (Effect.Type == ESimEffectType::Push || Effect.Type == ESimEffectType::Pull ? 0.5 : FMath::Abs(Value));
						Value = -SimFormulas::FriendlyFireWeight * Harm;
					}
				}
				Total += Weight * Value;
			}
		}

		// Echo (Phase A): it plays again next turn, weaker, if its targets stay.
		if (Card.EchoPercent > 0)
		{
			Total *= 1.0 + 0.8 * Card.EchoPercent / 100.0;
		}
		return Total - 0.25 * Card.Cost;
	}
}
