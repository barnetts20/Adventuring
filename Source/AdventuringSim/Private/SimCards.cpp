// Adventuring - headless rules core.

#include "SimCards.h"

#include "SimCardDefs.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimPathfinding.h"
#include "SimRules.h"
#include "SimState.h"
#include "SimUnit.h"

namespace
{
	/** What earlier Attack effects of the card did to one target. */
	struct FSimCardHitContext
	{
		bool bAttacked = false;
		bool bHit = false;
		bool bCrit = false;
		int32 Natural = 0;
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

	int32 CardReach(const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card)
	{
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Actor);
		switch (Card.RangeKind)
		{
		case ESimCardRange::Weapon: return Profile.IsValid() ? Profile.Range : 1;
		case ESimCardRange::Melee:  return (Profile.IsValid() && !Profile.bRanged) ? Profile.Range : 1;
		case ESimCardRange::Fixed:  return Card.Range;
		default:                    return 1;
		}
	}

	bool CardUnitInRange(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card, const FSimUnit& Target)
	{
		if (!Target.IsAlive())
		{
			return false;
		}
		if (Card.Target == ESimCardTarget::Enemy && Card.IsAttack() && Card.RangeKind == ESimCardRange::Weapon)
		{
			return SimCombatMath::CanAttackFrom(State, SimCombatMath::GetAttackProfile(Content, Actor), Actor, Actor.Position, Target);
		}

		const int32 Distance = FSimGrid::Distance(Actor.Position, Target.Position);
		if (Distance > CardReach(Content, Actor, Card))
		{
			return false;
		}
		if (Distance > 1 && !SimCombatMath::HasLineOfSight(State.Grid, Actor.Position, Target.Position))
		{
			return false;
		}
		if (CardIsEnemyOf(Actor, Target) && Target.HasStatus(ESimStatus::Hidden) && Distance > 1)
		{
			return false;
		}
		return true;
	}

	const FSimCardEffect* CardFindMoveEffect(const FSimCardDef& Card)
	{
		return Card.Effects.FindByPredicate([](const FSimCardEffect& Effect) { return Effect.Type == ESimEffectType::Move; });
	}

	bool CardValidateMoveDestination(const FSimState& State, const FSimUnit& Actor, const FSimCardEffect& Move, const FIntPoint& Tile, FString& OutError)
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
			OutError = FString::Printf(TEXT("can't end on (%d, %d)"), Tile.X, Tile.Y);
			return false;
		}
		if (Move.bJump)
		{
			if (FSimGrid::Distance(Actor.Position, Tile) > Move.Distance)
			{
				OutError = FString::Printf(TEXT("jump is limited to %d tiles"), Move.Distance);
				return false;
			}
			return true;
		}

		FSimPathMap Map;
		SimPathfinding::BuildPathMap(State, Actor, Move.Distance, Map);
		if (!Map.IsReachable(Tile))
		{
			OutError = FString::Printf(TEXT("(%d, %d) is not reachable within %d movement"), Tile.X, Tile.Y, Move.Distance);
			return false;
		}
		return true;
	}

	FIntPoint CardCenter(const FSimState& State, int32 TargetId, const FIntPoint& Tile)
	{
		const FSimUnit* Target = State.FindUnit(TargetId);
		return Target ? Target->Position : Tile;
	}

	bool CardConditionHolds(const FSimCardCondition& Condition, const FSimCardHitContext& Context, const FSimUnit* Target)
	{
		switch (Condition.Type)
		{
		case ESimConditionType::Always:            return true;
		case ESimConditionType::OnHit:             return Context.bHit;
		case ESimConditionType::OnMiss:            return Context.bAttacked && !Context.bHit;
		case ESimConditionType::OnCrit:            return Context.bCrit;
		case ESimConditionType::NaturalAtLeast:    return Context.bAttacked && Context.Natural >= Condition.Value;
		case ESimConditionType::TargetHasStatus:   return Target && Target->HasStatus(Condition.Status);
		case ESimConditionType::TargetLacksStatus: return Target && !Target->HasStatus(Condition.Status);
		case ESimConditionType::TargetBloodied:    return Target && Target->IsAlive() && Target->IsBloodied();
		default:                                   return false;
		}
	}

	FSimAttackMods CardAttackMods(const FSimCardEffect& Effect)
	{
		FSimAttackMods Mods;
		Mods.WeaponDice = Effect.WeaponDice;
		Mods.ExtraDice = Effect.Dice;
		Mods.Accuracy = Effect.Accuracy;
		Mods.Piercing = Effect.Piercing;
		Mods.bAddDamageBonus = Effect.bAddModifier;
		Mods.bHalfDamage = Effect.bHalfDamage;
		return Mods;
	}

	/** Push (Direction away) or pull (toward the actor), stopping at walls, units and the actor. */
	void CardForcedStep(FSimState& State, int32 ActorId, int32 TargetId, int32 Distance, bool bPush, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Actor = State.FindUnit(ActorId);
		const FSimUnit* Target = State.FindUnit(TargetId);
		if (!Actor || !Target || !Target->IsAlive() || TargetId == ActorId)
		{
			return;
		}

		const FIntPoint Delta = Target->Position - Actor->Position;
		FIntPoint Direction(FMath::Sign(Delta.X), FMath::Sign(Delta.Y));
		if (!bPush)
		{
			Direction = FIntPoint(-Direction.X, -Direction.Y);
		}

		FIntPoint Position = Target->Position;
		for (int32 Step = 0; Step < Distance; ++Step)
		{
			const FIntPoint Next = Position + Direction;
			if (!State.Grid.IsPassable(Next) || State.IsOccupied(Next) || Next == Actor->Position)
			{
				break;
			}
			Position = Next;
		}
		SimRules::PlaceUnit(State, ActorId, TargetId, Position, OutEvents);
	}

	double CardAverageAttackDamage(const FSimContent& Content, const FSimUnit& Actor, const FSimUnit& Target, const FSimAttackMods& Mods)
	{
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Actor);
		const double WeaponAverage = Mods.WeaponDice > 0 ? Profile.Damage.Average() * Mods.WeaponDice - Profile.Damage.Bonus * (Mods.WeaponDice - 1) : 0.0;
		double Raw = WeaponAverage + Mods.ExtraDice.Average() + (Mods.bAddDamageBonus ? Profile.DamageBonus : 0);
		if (Mods.bHalfDamage)
		{
			Raw *= 0.5;
		}
		const int32 ArmorLeft = FMath::Max(0, Target.Stats.Armor - Profile.Piercing - Mods.Piercing);
		return FMath::Max(1.0, Raw - ArmorLeft);
	}

	/** Expected HP lost, crits included, capped at the target's HP, plus a bonus for a likely kill. */
	double CardExpectedAttackValue(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimUnit& Target,
		const FSimAttackMods& Mods, double& OutHitChance)
	{
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Actor);
		if (!Profile.IsValid())
		{
			OutHitChance = 0.0;
			return 0.0;
		}
		const int32 Accuracy = SimRules::AttackAccuracy(State, Content, Actor, Target, Mods);
		const bool bCover = Profile.bRanged && SimCombatMath::HasCover(State.Grid, Actor.Position, Target.Position);
		const int32 Evasion = Target.Stats.Evasion + (bCover ? SimFormulas::HalfCoverEvasionBonus : 0);

		OutHitChance = SimCombatMath::HitChance(Accuracy, Evasion, Profile.CritRangeMin);
		const double CritChance = SimCombatMath::CritChance(Profile.CritRangeMin);

		const double Hit = CardAverageAttackDamage(Content, Actor, Target, Mods);
		const double CritExtra = (Mods.WeaponDice > 0 ? (Profile.Damage.Average() - Profile.Damage.Bonus) * Mods.WeaponDice : 0.0)
			+ (Mods.ExtraDice.Average() - Mods.ExtraDice.Bonus);
		const double Expected = OutHitChance * Hit + CritChance * CritExtra * (Mods.bHalfDamage ? 0.5 : 1.0);

		double Value = FMath::Min(Expected, static_cast<double>(Target.HP));
		if (Hit >= Target.HP)
		{
			Value += 2.0 * OutHitChance; // finishing someone removes their next turn
		}
		return Value;
	}

	double CardStatusWeight(ESimStatus Status, const FSimUnit& Target, int32 Duration, int32 Magnitude)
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
		case ESimStatus::Hidden:   return 2.0;
		default:                   return 0.0;
		}
	}

	bool CardCanAttackAnyoneFrom(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FIntPoint& From)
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
}

namespace SimCards
{
	bool CanPlayAsBonus(const FSimUnit& Actor, const FSimCardDef& Card)
	{
		return Actor.Path == ESimPath::RecklessImpulse && Card.Slot == ESimCardSlot::Primary
			&& (Actor.TurnsTaken <= 1 || Actor.FreshDraws.Contains(Card.Id));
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

		if (Card.Cost > 0)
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
			ESimWeaponTags Gear = ESimWeaponTags::None;
			if (const FSimWeaponDef* MainHand = Content.FindWeapon(Actor.MainHand)) { Gear |= MainHand->Tags; }
			if (const FSimWeaponDef* OffHand = Content.FindWeapon(Actor.OffHand))   { Gear |= OffHand->Tags; }
			if (!EnumHasAnyFlags(Gear, Card.RequiresWeapon))
			{
				OutError = FString::Printf(TEXT("'%s' needs a %s weapon"), *Card.Id.ToString(), *SimEnums::ToString(Card.RequiresWeapon));
				return false;
			}
		}
		return true;
	}

	bool ValidateTarget(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card,
		int32 TargetId, const FIntPoint& Tile, FString& OutError)
	{
		if (Card.Target == ESimCardTarget::Self)
		{
			return true;
		}

		if (Card.Target == ESimCardTarget::Tile)
		{
			if (!State.Grid.IsInBounds(Tile))
			{
				OutError = FString::Printf(TEXT("tile (%d, %d) is off the map"), Tile.X, Tile.Y);
				return false;
			}
			if (const FSimCardEffect* Move = CardFindMoveEffect(Card))
			{
				return CardValidateMoveDestination(State, Actor, *Move, Tile, OutError);
			}
			const int32 Distance = FSimGrid::Distance(Actor.Position, Tile);
			if (Distance > CardReach(Content, Actor, Card))
			{
				OutError = FString::Printf(TEXT("(%d, %d) is out of range"), Tile.X, Tile.Y);
				return false;
			}
			if (Distance > 1 && !SimCombatMath::HasLineOfSight(State.Grid, Actor.Position, Tile))
			{
				OutError = FString::Printf(TEXT("no line of sight to (%d, %d)"), Tile.X, Tile.Y);
				return false;
			}
			return true;
		}

		const FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target || !Target->IsAlive())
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
			break;
		case ESimCardTarget::AllyOrSelf:
			if (Target->Team != Actor.Team) { OutError = TEXT("needs an ally or self target"); return false; }
			break;
		default:
			break;
		}

		if (Target->Id != Actor.Id && !CardUnitInRange(State, Content, Actor, Card, *Target))
		{
			OutError = FString::Printf(TEXT("%s is out of range or sight"), *Target->Name);
			return false;
		}

		if (Card.Target == ESimCardTarget::Enemy && Card.IsAttack())
		{
			const int32 TauntSourceId = SimCombatMath::GetTauntSourceId(State, Actor);
			const FSimUnit* TauntSource = State.FindUnit(TauntSourceId);
			if (TauntSource && TauntSourceId != Target->Id && CardUnitInRange(State, Content, Actor, Card, *TauntSource))
			{
				OutError = FString::Printf(TEXT("%s is Taunted and must attack %s"), *Actor.Name, *TauntSource->Name);
				return false;
			}
		}
		return true;
	}

	int32 GetReach(const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card)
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
				for (int32 Y = Actor.Position.Y - Move->Distance; Y <= Actor.Position.Y + Move->Distance; ++Y)
				{
					for (int32 X = Actor.Position.X - Move->Distance; X <= Actor.Position.X + Move->Distance; ++X)
					{
						const FIntPoint Tile(X, Y);
						if (Tile != Actor.Position && Map.IsReachable(Tile) && SimPathfinding::CanEndOn(State, Actor, Tile))
						{
							FSimCardTargetOption Option;
							Option.Tile = Tile;
							OutOptions.Add(Option);
						}
					}
				}
				return;
			}

			const int32 Reach = Move ? Move->Distance : CardReach(Content, Actor, Card);
			for (int32 Y = Actor.Position.Y - Reach; Y <= Actor.Position.Y + Reach; ++Y)
			{
				for (int32 X = Actor.Position.X - Reach; X <= Actor.Position.X + Reach; ++X)
				{
					const FIntPoint Tile(X, Y);
					if (State.Grid.IsInBounds(Tile) && ValidateTarget(State, Content, Actor, Card, INDEX_NONE, Tile, Ignored))
					{
						FSimCardTargetOption Option;
						Option.Tile = Tile;
						OutOptions.Add(Option);
					}
				}
			}
			return;
		}

		for (const FSimUnit& Unit : State.Units)
		{
			if (ValidateTarget(State, Content, Actor, Card, Unit.Id, FIntPoint(-1, -1), Ignored))
			{
				FSimCardTargetOption Option;
				Option.TargetId = Unit.Id;
				OutOptions.Add(Option);
			}
		}
	}

	void CollectAffected(const FSimState& State, const FSimUnit& Actor, const FSimCardDef& Card, const FSimCardEffect& Effect,
		int32 TargetId, const FIntPoint& Tile, TArray<int32>& OutUnitIds)
	{
		OutUnitIds.Reset();
		const FSimUnit* Target = State.FindUnit(TargetId);
		const FIntPoint Center = CardCenter(State, TargetId, Tile);

		switch (Effect.Who)
		{
		case ESimEffectWho::Target:
			if (Card.Target == ESimCardTarget::Self)
			{
				OutUnitIds.Add(Actor.Id);
			}
			else if (Target && Target->IsAlive())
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
			const FIntPoint From = Effect.Who == ESimEffectWho::EnemiesNearSelf ? Actor.Position : Center;
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.IsAlive() && CardIsEnemyOf(Actor, Unit) && FSimGrid::Distance(From, Unit.Position) <= Effect.Radius)
				{
					OutUnitIds.Add(Unit.Id);
				}
			}
			break;
		}

		case ESimEffectWho::AlliesNearSelf:
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.IsAlive() && Unit.Team == Actor.Team && FSimGrid::Distance(Actor.Position, Unit.Position) <= Effect.Radius)
				{
					OutUnitIds.Add(Unit.Id);
				}
			}
			break;

		case ESimEffectWho::Arc:
			for (const FSimUnit& Unit : State.Units)
			{
				const bool bIsTarget = Target && Unit.Id == Target->Id;
				const bool bInArc = Target && FSimGrid::Distance(Actor.Position, Unit.Position) <= 1
					&& FSimGrid::Distance(Target->Position, Unit.Position) <= 1;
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

	void Resolve(FSimState& State, const FSimContent& Content, int32 ActorId, const FSimCardDef& Card,
		int32 TargetId, const FIntPoint& Tile, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Actor = State.FindUnit(ActorId);
		if (!Actor)
		{
			return;
		}

		// Pay, use the slot, discard.
		if (Card.Cost > 0)
		{
			SimRules::ChangeResource(State, ActorId, -Card.Cost, OutEvents);
		}
		switch (Card.Slot)
		{
		case ESimCardSlot::Quick:   Actor->Budget.bQuickUsed = true; break;
		case ESimCardSlot::Primary:
			// Reckless Impulse: with the primary slot gone, an eligible primary card takes the bonus slot.
			if (Actor->Budget.bPrimaryUsed && CanPlayAsBonus(*Actor, Card))
			{
				Actor->Budget.bBonusUsed = true;
			}
			else
			{
				Actor->Budget.bPrimaryUsed = true;
			}
			break;
		case ESimCardSlot::Bonus:   Actor->Budget.bBonusUsed = true; break;
		default: break;
		}
		Actor->Hand.RemoveSingle(Card.Id);
		Actor->DiscardPile.Add(Card.Id);

		FSimEvent Played = SimRules::MakeEvent(State, ESimEventType::CardPlayed, ActorId, Card.Target == ESimCardTarget::Self ? ActorId : TargetId);
		Played.Name = Card.Id;
		Played.To = Card.Target == ESimCardTarget::Tile ? Tile : CardCenter(State, TargetId, Tile);
		OutEvents.Add(Played);

		const FIntPoint Center = CardCenter(State, TargetId, Tile);
		TMap<int32, FSimCardHitContext> PerTarget;
		FSimCardHitContext Combined;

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
					TArray<FIntPoint> Path;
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

			if (Effect.Type == ESimEffectType::CreateTerrain)
			{
				if (CardConditionHolds(Effect.Condition, Combined, State.FindUnit(TargetId)))
				{
					SimRules::CreateTerrain(State, ActorId, Center, Effect.Radius, Effect.Terrain, Effect.Duration, OutEvents);
				}
				continue;
			}

			TArray<int32> Affected;
			CollectAffected(State, *Actor, Card, Effect, TargetId, Tile, Affected);

			for (const int32 UnitId : Affected)
			{
				Actor = State.FindUnit(ActorId);
				const FSimUnit* Unit = State.FindUnit(UnitId);
				if (!Actor || !Actor->IsAlive() || !Unit || !Unit->IsAlive())
				{
					continue;
				}

				const FSimCardHitContext& Context = CardEffectUsesCombinedContext(Effect) ? Combined : PerTarget.FindOrAdd(UnitId);
				if (!CardConditionHolds(Effect.Condition, Context, Unit))
				{
					continue;
				}

				const int32 GoverningMod = Actor->Attributes.Modifier(Actor->GoverningAttribute);
				switch (Effect.Type)
				{
				case ESimEffectType::Attack:
				{
					const FSimAttackOutcome Outcome = SimRules::ResolveAttack(State, Content, ActorId, UnitId, CardAttackMods(Effect), OutEvents);
					if (State.bAwaitingDecision)
					{
						return;
					}
					FSimCardHitContext& Result = PerTarget.FindOrAdd(UnitId);
					Result.bAttacked = true;
					Result.bHit = Outcome.bHit;
					Result.bCrit = Outcome.bCrit;
					Result.Natural = Outcome.Natural;
					Combined.bAttacked = true;
					Combined.bHit |= Outcome.bHit;
					Combined.bCrit |= Outcome.bCrit;
					Combined.Natural = FMath::Max(Combined.Natural, Outcome.Natural);
					break;
				}
				case ESimEffectType::Damage:
				{
					const int32 Raw = Effect.Dice.Roll(State.CombatRng) + (Effect.bAddModifier ? Actor->Stats.DamageBonus : 0);
					SimRules::DealDamage(State, ActorId, UnitId, Raw, Effect.Piercing, false, false, OutEvents);
					break;
				}
				case ESimEffectType::Heal:
					SimRules::Heal(State, ActorId, UnitId, Effect.Dice.Roll(State.CombatRng) + (Effect.bAddModifier ? GoverningMod : 0), OutEvents);
					break;
				case ESimEffectType::Guard:
					SimRules::GainGuard(State, UnitId, Effect.Dice.Roll(State.CombatRng) + (Effect.bAddModifier ? GoverningMod : 0), OutEvents);
					break;
				case ESimEffectType::ApplyStatus:
				{
					const int32 Magnitude = (Effect.Status == ESimStatus::Poisoned && Effect.Magnitude <= 0)
						? SimFormulas::DefaultPoisonDamage : Effect.Magnitude;
					SimRules::ApplyStatus(State, UnitId, Effect.Status, Effect.Duration, ActorId, Magnitude, OutEvents);
					break;
				}
				case ESimEffectType::RemoveStatus:
					SimRules::RemoveStatus(State, UnitId, Effect.Status, OutEvents);
					break;
				case ESimEffectType::Push:
				case ESimEffectType::Pull:
					CardForcedStep(State, ActorId, UnitId, Effect.Distance, Effect.Type == ESimEffectType::Push, OutEvents);
					break;
				case ESimEffectType::Draw:
					SimRules::DrawCards(State, UnitId, Effect.Amount, OutEvents);
					break;
				case ESimEffectType::GainResource:
					SimRules::ChangeResource(State, UnitId, Effect.Amount, OutEvents);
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
	}

	double EstimateBasicAttack(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimUnit& Target)
	{
		double HitChance = 0.0;
		return CardExpectedAttackValue(State, Content, Actor, Target, FSimAttackMods(), HitChance);
	}

	double EstimateValue(const FSimState& State, const FSimContent& Content, const FSimUnit& Actor, const FSimCardDef& Card,
		const FSimCardTargetOption& Option)
	{
		double Total = 0.0;
		TMap<int32, double> HitChanceByTarget;
		double BestHitChance = 0.0;
		const double CritChance = SimCombatMath::CritChance(Actor.Stats.CritRangeMin);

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
				continue;
			}
			if (Effect.Type == ESimEffectType::CreateTerrain)
			{
				Total += 0.5;
				continue;
			}

			TArray<int32> Affected;
			CollectAffected(State, Actor, Card, Effect, Option.TargetId, Option.Tile, Affected);
			for (const int32 UnitId : Affected)
			{
				const FSimUnit* Unit = State.FindUnit(UnitId);
				if (!Unit)
				{
					continue;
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
				case ESimConditionType::NaturalAtLeast: Weight = FMath::Clamp(21 - Effect.Condition.Value, 0, 20) / 20.0; break;
				default:
					Weight = CardConditionHolds(Effect.Condition, FSimCardHitContext(), Unit) ? 1.0 : 0.0;
					break;
				}
				if (Weight <= 0.0)
				{
					continue;
				}

				const bool bEnemy = CardIsEnemyOf(Actor, *Unit);
				const int32 GoverningMod = Actor.Attributes.Modifier(Actor.GoverningAttribute);
				double Value = 0.0;
				switch (Effect.Type)
				{
				case ESimEffectType::Attack:
				{
					double Chance = 0.0;
					Value = CardExpectedAttackValue(State, Content, Actor, *Unit, CardAttackMods(Effect), Chance);
					HitChanceByTarget.Add(UnitId, Chance);
					BestHitChance = FMath::Max(BestHitChance, Chance);
					break;
				}
				case ESimEffectType::Damage:
				{
					const double Raw = Effect.Dice.Average() + (Effect.bAddModifier ? Actor.Stats.DamageBonus : 0);
					const double Dealt = FMath::Max(1.0, Raw - FMath::Max(0, Unit->Stats.Armor - Effect.Piercing));
					Value = FMath::Min(Dealt, static_cast<double>(Unit->HP));
					break;
				}
				case ESimEffectType::Heal:
				{
					const double Amount = Effect.Dice.Average() + (Effect.bAddModifier ? GoverningMod : 0);
					Value = FMath::Min(Amount, static_cast<double>(Unit->Stats.MaxHP - Unit->HP)) * (Unit->IsBloodied() ? 1.0 : 0.4);
					break;
				}
				case ESimEffectType::Guard:
				{
					const double Amount = Effect.Dice.Average() + (Effect.bAddModifier ? GoverningMod : 0);
					Value = Amount * (SimCombatMath::IsEngaged(State, *Unit) ? 0.6 : 0.2);
					break;
				}
				case ESimEffectType::ApplyStatus:
				{
					const bool bAlreadyHas = Unit->HasStatus(Effect.Status);
					const bool bHelpful = Effect.Status == ESimStatus::Hidden;
					if (!bAlreadyHas && bEnemy != bHelpful)
					{
						Value = CardStatusWeight(Effect.Status, *Unit, Effect.Duration, Effect.Magnitude);
					}
					break;
				}
				case ESimEffectType::RemoveStatus:
					Value = (!bEnemy && Unit->HasStatus(Effect.Status)) ? 2.0 : 0.0;
					break;
				case ESimEffectType::Push:
				case ESimEffectType::Pull:
					Value = bEnemy ? 0.5 : 0.0;
					break;
				case ESimEffectType::Draw:
					Value = bEnemy ? 0.0 : 1.5 * Effect.Amount;
					break;
				case ESimEffectType::GainResource:
					Value = bEnemy ? 0.0 : 0.5 * Effect.Amount;
					break;
				default:
					break;
				}
				Total += Weight * Value;
			}
		}

		return Total - 0.25 * Card.Cost;
	}
}
