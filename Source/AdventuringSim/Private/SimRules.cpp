// Adventuring - headless rules core.

#include "SimRules.h"

#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimDelivery.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimIntents.h"
#include "SimPathfinding.h"
#include "SimState.h"
#include "SimUnit.h"

namespace
{
	/** Enemies that lose reach on Mover when it steps From -> To and can still react. */
	void CollectOpportunityAttackers(const FSimState& State, const FSimContent& Content, const FSimUnit& Mover,
		const FSimPos& From, const FSimPos& To, TArray<int32>& OutAttackers)
	{
		OutAttackers.Reset();
		for (const FSimUnit& Other : State.Units)
		{
			if (!Other.CanReact() || Other.Team == Mover.Team || Other.Team == ESimTeam::Neutral)
			{
				continue;
			}
			// Opportunity attacks are swings: the melee loadout (a Marksman's shortsword, not its bow).
			const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Other, ESimLoadout::Melee);
			if (!Profile.IsValid() || Profile.bRanged)
			{
				continue;
			}
			const bool bWasInReach = SimGeo::Within(SimGeo::GapFrom(Mover, From, Other), Profile.Range);
			const bool bStillInReach = SimGeo::Within(SimGeo::GapFrom(Mover, To, Other), Profile.Range);
			if (bWasInReach && !bStillInReach)
			{
				OutAttackers.Add(Other.Id);
			}
		}
	}

	/**
	 * The attack's damage: each part rolled from its range, the rolled parts multiplied on a crit, flat parts and
	 * the damage bonus added once, then halving and percent, summed as a real number and rounded once at the end.
	 * OutSmite: how much of it the Righteous Smite range rolled (before halving).
	 */
	int32 RollAttackDamage(const FSimAttackProfile& Profile, const FSimAttackMods& Mods, bool bCrit, FSimRng& Rng, int32* OutSmite = nullptr)
	{
		const double Crit = bCrit ? Profile.CritMultiplier : 1.0;
		// A part with a spread is rolled and multiplied on a crit; a flat part is added once.
		auto RollPart = [&Rng, Crit](const FSimRange& Part) -> double
		{
			return Part.IsFlat() ? Part.Min : Part.Roll(Rng) * Crit;
		};
		double Total = 0.0;
		double Smite = 0.0;
		if (Mods.Weapon > 0.0 && Profile.Damage.IsPositive())
		{
			Total += RollPart(Profile.Damage * Mods.Weapon);
		}
		if (!Mods.Extra.IsZero())
		{
			Total += RollPart(Mods.Extra);
		}
		if (Mods.SneakD6 > 0)
		{
			Total += RollPart(SimFormulas::SneakStep * Mods.SneakD6);
		}
		if (Mods.SmiteD8 > 0)
		{
			Smite = RollPart(SimFormulas::SmiteStep * Mods.SmiteD8);
			Total += Smite;
		}
		if (OutSmite)
		{
			*OutSmite = SimRange::Whole(Smite);
		}
		if (Mods.bAddDamageBonus)
		{
			Total += Profile.DamageBonus;
		}
		if (Mods.bExtraAddsDamageBonus && Mods.Extra.IsPositive())
		{
			Total += Profile.DamageBonus;
		}
		if (Mods.bHalfDamage)
		{
			Total *= 0.5;
		}
		if (Mods.DamagePercent != 100)
		{
			Total = Total * Mods.DamagePercent / 100.0;
		}
		return FMath::Max(0, SimRange::Whole(Total));
	}

	/** A reaction card of this kind in hand that the unit can pay for, or nullptr. */
	const FSimCardDef* FindReactionCard(const FSimContent& Content, const FSimUnit& Unit, ESimReaction Reaction)
	{
		if (Unit.HasStatus(ESimStatus::Silenced))
		{
			return nullptr;
		}
		for (const FName CardId : Unit.Hand)
		{
			const FSimCardDef* Card = Content.FindCard(CardId);
			if (!Card || Card->Slot != ESimCardSlot::Reaction || Card->Reaction != Reaction)
			{
				continue;
			}
			const bool bCanPay = Card->Cost <= 0 || (Card->Resource == Unit.Resource && Unit.ResourceCurrent >= Card->Cost);
			if (bCanPay)
			{
				return Card;
			}
		}
		return nullptr;
	}

	void AddReactionOption(TArray<FSimReactionOption>& Options, ESimReaction Reaction, FName CardId = NAME_None)
	{
		FSimReactionOption Option;
		Option.Reaction = Reaction;
		Option.CardId = CardId;
		Options.Add(Option);
	}

	/** Spends the reaction, and the card (cost and discard) if the option came from one. */
	void SpendReaction(FSimState& State, const FSimContent& Content, int32 ReactorId, const FSimReactionOption& Option, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Reactor = State.FindUnit(ReactorId);
		if (!Reactor)
		{
			return;
		}
		Reactor->Budget.bReactionUsed = true;
		if (!Option.CardId.IsNone())
		{
			if (const FSimCardDef* Card = Content.FindCard(Option.CardId))
			{
				if (Card->Cost > 0)
				{
					SimRules::ChangeResource(State, ReactorId, -Card->Cost, OutEvents);
				}
			}
			Reactor = State.FindUnit(ReactorId);
			Reactor->Hand.RemoveSingle(Option.CardId);
			Reactor->DiscardPile.Add(Option.CardId);
		}
	}

	FSimEvent MakeReactionEvent(const FSimState& State, ESimReaction Reaction, int32 ReactorId, int32 TriggerId)
	{
		FSimEvent Event = SimRules::MakeEvent(State, ESimEventType::ReactionUsed, ReactorId, TriggerId);
		Event.Name = FName(SimEnums::ToString(Reaction));
		return Event;
	}

	/**
	 * Exploit Opening: the target has an opening when one of the attacker's allies is adjacent
	 * to it, when the attacker was Hidden, when the target hasn't taken a turn yet this fight, when
	 * the attacker stands behind it (AttackerFrom: where the attacker was when it swung), or when the
	 * target is Rooted or Stunned (synergy: the Enchanter's control sets up the Assassin).
	 */
	bool RulesHasOpening(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target, bool bAttackerWasHidden,
		const FSimPos& AttackerFrom)
	{
		if (bAttackerWasHidden || Target.TurnsTaken == 0 || SimCombatMath::IsBehind(Target, AttackerFrom)
			|| Target.HasStatus(ESimStatus::Rooted) || Target.LosesTurns())
		{
			return true;
		}
		for (const FSimUnit& Ally : State.Units)
		{
			if (Ally.Id != Attacker.Id && Ally.Team == Attacker.Team && Ally.IsAlive() && SimGeo::Adjacent(Ally, Target))
			{
				return true;
			}
		}
		return false;
	}

	FSimAttackMods RulesModsFromCard(const FSimCardDef* Card)
	{
		FSimAttackMods Mods;
		if (!Card)
		{
			return Mods;
		}
		for (const FSimCardEffect& Effect : Card->Effects)
		{
			if (Effect.Type == ESimEffectType::Attack)
			{
				Mods.Weapon = Effect.Weapon;
				Mods.Extra = Effect.Value;
				Mods.Accuracy = Effect.Accuracy;
				Mods.Piercing = Effect.Piercing;
				Mods.bAddDamageBonus = Effect.bAddModifier;
				Mods.bHalfDamage = Effect.bHalfDamage;
				Mods.bExtraAddsDamageBonus = Effect.bValueAddModifier;
				break;
			}
		}
		Mods.bSpell = Card->Tags.Contains(FName(TEXT("Spell")));
		return Mods;
	}

	/** Righteous Smite: the most hurt living unit on the Zealot's team within SmiteHealRange (itself included) heals Amount. */
	void RulesSmiteHeal(FSimState& State, int32 ZealotId, int32 Amount, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Zealot = State.FindUnit(ZealotId);
		if (!Zealot || !Zealot->IsAlive() || Amount <= 0)
		{
			return;
		}
		int32 BestId = INDEX_NONE;
		int32 BestMissing = 0;
		for (const FSimUnit& Unit : State.Units)
		{
			const int32 Missing = Unit.Stats.MaxHP - Unit.HP;
			if (Unit.IsAlive() && Unit.Team == Zealot->Team && Missing > BestMissing
				&& SimGeo::Within(SimGeo::Gap(Unit, *Zealot), SimFormulas::ZealotHolyHealRange))
			{
				BestId = Unit.Id;
				BestMissing = Missing;
			}
		}
		if (BestId != INDEX_NONE)
		{
			SimRules::Heal(State, ZealotId, BestId, Amount, OutEvents);
		}
	}

	/** Answered Prayer: a heal card in Cleric's hand (or Mending Word) that can reach Victim as a reaction right now. */
	bool RulesCanPrayFor(const FSimState& State, const FSimContent& Content, const FSimUnit& Cleric, const FSimCardDef& Card,
		const FSimUnit& Victim, bool bPathCard)
	{
		if (!Card.HasEffect(ESimEffectType::Heal) || Card.HasEffect(ESimEffectType::Attack) || Card.HasEffect(ESimEffectType::Damage))
		{
			return false;
		}
		const bool bCanPay = Card.Cost <= 0 || (Card.Resource == Cleric.Resource && Cleric.ResourceCurrent >= Card.Cost);
		if (!bCanPay)
		{
			return false;
		}
		if (bPathCard)
		{
			// Mending Word reaches as far as the prayer does.
			return SimGeo::Within(SimGeo::Gap(Cleric, Victim), SimFormulas::WardingPrayerRange);
		}
		const int32 AimId = Card.Target == ESimCardTarget::Self ? Cleric.Id : Victim.Id;
		FString Ignored;
		if (!SimCards::ValidateTarget(State, Content, Cleric, Card, AimId, FSimPos::Unset(), Ignored))
		{
			return false;
		}
		for (const FSimCardEffect& Effect : Card.Effects)
		{
			if (Effect.Type != ESimEffectType::Heal)
			{
				continue;
			}
			TArray<int32> Affected;
			SimCards::CollectAffected(State, Cleric, Card, Effect, AimId, FSimPos::Unset(), Affected);
			if (Affected.Contains(Victim.Id))
			{
				return true;
			}
		}
		return false;
	}

	/**
	 * Answered Prayer window: VictimId was just hit from above half HP to half or below. Each Mender in range is
	 * asked in unit order; the first to answer casts a heal card from hand (or Mending Word) at the victim, free of
	 * its slot. Check State.bAwaitingDecision after calling.
	 */
	void RulesOfferWardingPrayer(FSimState& State, const FSimContent& Content, int32 TriggerId, int32 VictimId, TArray<FSimEvent>& OutEvents)
	{
		const FSimCardDef* MendingWord = Content.FindCard(FName(SimFormulas::MendingWordCardId));
		for (int32 Index = 0; Index < State.Units.Num(); ++Index)
		{
			const FSimUnit* Victim = State.FindUnit(VictimId);
			if (!Victim || !Victim->IsAlive() || Victim->bIllusion || State.bCombatOver)
			{
				return;
			}
			const FSimUnit& Cleric = State.Units[Index];
			// Warding Prayer (Oracle): limited uses a fight (SimFormulas::WardingPrayerUses).
			if (!Cleric.HasReaction(ESimReaction::WardingPrayer) || Cleric.WardingPrayersLeft <= 0 || !Cleric.CanReact() || Cleric.Team != Victim->Team
				|| Cleric.HasStatus(ESimStatus::Silenced) || !SimGeo::Within(SimGeo::Gap(Cleric, *Victim), SimFormulas::WardingPrayerRange))
			{
				continue;
			}

			FSimDecision Decision;
			Decision.Window = ESimReactionWindow::AllyWounded;
			Decision.ReactorId = Cleric.Id;
			Decision.TriggerId = TriggerId;
			Decision.TargetId = VictimId;
			for (const FName CardId : Cleric.Hand)
			{
				const FSimCardDef* Card = Content.FindCard(CardId);
				const bool bAlreadyListed = Decision.Options.ContainsByPredicate([CardId](const FSimReactionOption& Option) { return Option.CardId == CardId; });
				if (Card && !bAlreadyListed && Card->Slot != ESimCardSlot::Reaction && RulesCanPrayFor(State, Content, Cleric, *Card, *Victim, false))
				{
					AddReactionOption(Decision.Options, ESimReaction::WardingPrayer, CardId);
				}
			}
			if (MendingWord && Cleric.BasicActions.Contains(MendingWord->Id) && RulesCanPrayFor(State, Content, Cleric, *MendingWord, *Victim, true))
			{
				AddReactionOption(Decision.Options, ESimReaction::WardingPrayer, MendingWord->Id);
			}
			if (Decision.Options.Num() == 0)
			{
				continue;
			}

			const int32 ClericId = Cleric.Id;
			const int32 Choice = SimRules::AskReaction(State, Decision);
			if (State.bAwaitingDecision)
			{
				return;
			}
			if (Choice == INDEX_NONE)
			{
				continue;
			}

			const FName CardId = Decision.Options[Choice].CardId;
			const FSimCardDef* Card = Content.FindCard(CardId);
			FSimUnit* Caster = State.FindUnit(ClericId);
			if (!Card || !Caster)
			{
				return;
			}
			Caster->Budget.bReactionUsed = true;
			--Caster->WardingPrayersLeft;
			if (Card->Cost > 0)
			{
				SimRules::ChangeResource(State, ClericId, -Card->Cost, OutEvents);
			}
			Caster = State.FindUnit(ClericId);
			const bool bFromHand = Caster->Hand.Contains(CardId) && (!MendingWord || CardId != MendingWord->Id);
			const int32 AimId = Card->Target == ESimCardTarget::Self ? ClericId : VictimId;
			if (bFromHand)
			{
				Caster->Hand.RemoveSingle(CardId);
				Caster->DiscardPile.Add(CardId);
				FSimEvent Played = SimRules::MakeEvent(State, ESimEventType::CardPlayed, ClericId, AimId);
				Played.Name = CardId;
				if (const FSimUnit* Aim = State.FindUnit(AimId))
				{
					Played.To = Aim->Position;
				}
				OutEvents.Add(Played);
			}
			FSimEvent Event = MakeReactionEvent(State, ESimReaction::WardingPrayer, ClericId, VictimId);
			Event.Name = FName(SimEnums::ToString(ESimReaction::WardingPrayer));
			OutEvents.Add(Event);

			SimCards::Resolve(State, Content, ClericId, *Card, AimId, FSimPos::Unset(), OutEvents, false);
			// Warding Prayer (batch 5): the prayer adds proficiency + Spirit to the victim on top of the card.
			if (SimFormulas::bWardingPrayerBonus)
			{
				const FSimUnit* Prayed = State.FindUnit(ClericId);
				if (Prayed && Prayed->Path == ESimPath::Forewarn)
				{
					SimRules::Heal(State, ClericId, VictimId, FMath::Max(1, Prayed->Stats.Proficiency + Prayed->Attributes.Modifier(ESimAttribute::Spirit)), OutEvents);
				}
			}
			return; // one prayer per wound
		}
	}
}

namespace
{
	/**
	 * Riposting (Phase A, a granted reaction): a melee blow at the defender missed; it counters with its melee weapon if
	 * the attacker is in reach, spending its reaction.
	 */
	void RulesRiposte(FSimState& State, const FSimContent& Content, int32 DefenderId, int32 AttackerId, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Defender = State.FindUnit(DefenderId);
		const FSimUnit* Attacker = State.FindUnit(AttackerId);
		if (!Defender || !Attacker || !Attacker->IsAlive() || State.bCombatOver || Defender->Team == Attacker->Team
			|| !Defender->HasStatus(ESimStatus::Riposting) || !Defender->CanReact())
		{
			return;
		}
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, *Defender, ESimLoadout::Melee);
		if (Profile.bRanged || !SimCombatMath::CanAttackFrom(State, Profile, *Defender, Defender->Position, *Attacker))
		{
			return;
		}
		State.FindUnit(DefenderId)->Budget.bReactionUsed = true;
		FSimEvent Event = SimRules::MakeEvent(State, ESimEventType::PathTriggered, DefenderId, AttackerId);
		Event.Name = FName(TEXT("Riposte"));
		OutEvents.Add(Event);
		FSimAttackMods Counter;
		Counter.Loadout = ESimLoadout::Melee;
		SimRules::ResolveAttack(State, Content, DefenderId, AttackerId, Counter, OutEvents);
	}

	/** Statuses a unit wants on itself (SimCards' list): Thought Ward lets these through. */
	bool RulesIsHelpfulStatus(ESimStatus Status)
	{
		return Status == ESimStatus::Hidden || Status == ESimStatus::Images || Status == ESimStatus::Hasted || Status == ESimStatus::Emboldened
			|| Status == ESimStatus::Pressed || Status == ESimStatus::SixthSense || Status == ESimStatus::Covered || Status == ESimStatus::Braced
			|| Status == ESimStatus::Reflecting || Status == ESimStatus::Warded || Status == ESimStatus::Mending || Status == ESimStatus::Sheltered
			|| Status == ESimStatus::Aegis || Status == ESimStatus::Destined || Status == ESimStatus::Deflecting
			|| Status == ESimStatus::Holding || Status == ESimStatus::Spurred || Status == ESimStatus::Momentum
			|| Status == ESimStatus::Riposting || Status == ESimStatus::Counterspelling || Status == ESimStatus::Watchful;
	}

	/** True while UnitId is taking its own turn (it is in the acting group and hasn't ended its turn). */
	bool RulesIsTakingTurn(const FSimState& State, int32 UnitId)
	{
		const FSimUnit* Unit = State.FindUnit(UnitId);
		if (!Unit || Unit->Budget.bTurnEnded)
		{
			return false;
		}
		for (int32 Index = State.GroupStart; Index < State.GroupEnd && Index < State.InitiativeOrder.Num(); ++Index)
		{
			if (State.InitiativeOrder[Index] == UnitId)
			{
				return true;
			}
		}
		return false;
	}

	/**
	 * Forewarn (redesign, Sam 2026-12-03): before an enemy's blow at its side is made, the first Oracle within range of
	 * the attacker or the target, free to react and holding omens, may spend one (its lowest). Returns 1 when it does
	 * (the blow's aim is then pushed off: SimFormulas::ForewarnSidestepMetres / ForewarnVeerDegrees) and sets
	 * OutOracleTeam; 0 when no Oracle acts. Check State.bAwaitingDecision after.
	 */
	int32 RulesOfferForewarn(FSimState& State, int32 AttackerId, int32 TargetId, bool bMelee, ESimTeam& OutOracleTeam,
		TArray<FSimEvent>& OutEvents)
	{
		for (int32 Index = 0; Index < State.Units.Num(); ++Index)
		{
			const FSimUnit& Oracle = State.Units[Index];
			const FSimUnit* Attacker = State.FindUnit(AttackerId);
			const FSimUnit* Target = State.FindUnit(TargetId);
			// Forewarn costs the Oracle's reaction (Sam, 2026-11-28): one a round, on an enemy's blow or an ally's.
			if (!Attacker || !Target || !Oracle.HasReaction(ESimReaction::Forewarn) || !Oracle.CanReact() || Oracle.Omens.Num() == 0
				|| (Target->bIllusion && Attacker->Team != Oracle.Team)
				|| Oracle.HasStatus(ESimStatus::Silenced)
				|| (!SimGeo::Within(SimGeo::Gap(Oracle, *Attacker), SimFormulas::ForewarnRange)
					&& !SimGeo::Within(SimGeo::Gap(Oracle, *Target), SimFormulas::ForewarnRange)))
			{
				continue;
			}
			// Only an enemy's blow at its own side (Forewarn redesign, Sam 2026-12-03): the omen pushes the blow off.
			if (Attacker->Team == Oracle.Team || Target->Team != Oracle.Team)
			{
				continue;
			}
			int32 Lowest = Oracle.Omens[0];
			for (const int32 Omen : Oracle.Omens)
			{
				Lowest = FMath::Min(Lowest, Omen);
			}
			FSimDecision Decision;
			Decision.Window = ESimReactionWindow::AttackRolled;
			Decision.ReactorId = Oracle.Id;
			Decision.TriggerId = AttackerId;
			Decision.TargetId = TargetId;
			Decision.bMeleeAttack = bMelee;
			FSimReactionOption Option;
			Option.Reaction = ESimReaction::Forewarn;
			Option.Value = Lowest;
			Decision.Options.Add(Option);
			const int32 Choice = SimRules::AskReaction(State, Decision);
			if (State.bAwaitingDecision)
			{
				return 0;
			}
			if (Choice == INDEX_NONE)
			{
				continue;
			}
			const int32 OracleId = Oracle.Id;
			const int32 Extra = 1;
			OutOracleTeam = Oracle.Team;
			if (FSimUnit* Spender = State.FindUnit(OracleId))
			{
				Spender->Omens.RemoveSingle(Lowest);
				Spender->Budget.bReactionUsed = true;
			}
			FSimEvent Event = MakeReactionEvent(State, ESimReaction::Forewarn, OracleId, AttackerId);
			Event.Value = Lowest;
			Event.Total = Extra;
			OutEvents.Add(Event);
			return Extra;
		}
		return 0;
	}

	/**
	 * Battle Command: the ally the Warlord's hit commands. Another living hero of its side within BattleCommandRange of
	 * the Warlord that can attack Target from where it stands, is free to act and isn't a Warlord itself; the one whose
	 * basic attack is worth most (a path that pays off on a basic attack counts a few points more).
	 */
	int32 RulesPickCommanded(const FSimState& State, const FSimContent& Content, const FSimUnit& Warlord, const FSimUnit& Target)
	{
		int32 BestId = INDEX_NONE;
		double BestValue = 0.0;
		for (const FSimUnit& Ally : State.Units)
		{
			if (Ally.Id == Warlord.Id || Ally.Team != Warlord.Team || !Ally.IsAlive() || Ally.LosesTurns() || Ally.Path == ESimPath::BattleCommand || Ally.bIllusion
				|| Ally.Budget.bForcedTurn || !SimGeo::Within(SimGeo::Gap(Ally, Warlord), SimFormulas::BattleCommandRange))
			{
				continue;
			}
			const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Ally);
			if (!Profile.IsValid() || !SimCombatMath::CanAttackFrom(State, Profile, Ally, Ally.Position, Target))
			{
				continue;
			}
			FSimUnit Fresh = Ally;
			Fresh.Budget.bPathBonusUsed = false;
			double Value = SimCards::EstimateBasicAttack(State, Content, Fresh, Target);
			if (Ally.Path == ESimPath::ExploitOpening || Ally.Path == ESimPath::SteadyAim || Ally.Path == ESimPath::RighteousSmite)
			{
				Value += 3.0;
			}
			if (SimCards::ValueBeats(Value, BestValue))
			{
				BestValue = Value;
				BestId = Ally.Id;
			}
		}
		return BestId;
	}
}

namespace SimRules
{
	FSimEvent MakeEvent(const FSimState& State, ESimEventType Type, int32 SourceId, int32 TargetId)
	{
		FSimEvent Event;
		Event.Type = Type;
		Event.Round = State.Round;
		Event.SourceId = SourceId;
		Event.TargetId = TargetId;
		return Event;
	}

	int32 AskReaction(FSimState& State, const FSimDecision& Decision)
	{
		if (Decision.Options.Num() == 0 || State.bAwaitingDecision)
		{
			return INDEX_NONE;
		}
		if (State.ReactionCursor < State.ReactionAnswers.Num())
		{
			const int32 Answer = State.ReactionAnswers[State.ReactionCursor++];
			return Decision.Options.IsValidIndex(Answer) ? Answer : INDEX_NONE;
		}
		State.bAwaitingDecision = true;
		State.OpenDecision = Decision;
		return INDEX_NONE;
	}

	bool CheckCombatOver(FSimState& State, TArray<FSimEvent>& OutEvents)
	{
		if (State.bCombatOver)
		{
			return true;
		}

		const int32 PartyAlive = State.CountLiving(ESimTeam::Party);
		const int32 EnemyAlive = State.CountLiving(ESimTeam::Enemy);
		if (PartyAlive > 0 && EnemyAlive > 0)
		{
			return false;
		}

		State.bCombatOver = true;
		State.Winner = PartyAlive > 0 ? ESimTeam::Party : (EnemyAlive > 0 ? ESimTeam::Enemy : ESimTeam::Neutral);

		FSimEvent Event = MakeEvent(State, ESimEventType::CombatEnded);
		Event.Team = State.Winner;
		OutEvents.Add(Event);
		return true;
	}

	int32 AttackAccuracy(const FSimState& State, const FSimContent& Content, const FSimUnit& Attacker, const FSimUnit& Target, const FSimAttackMods& Mods)
	{
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Attacker, Mods.Loadout);
		int32 Accuracy = Profile.Accuracy + Mods.Accuracy;
		if ((Profile.bRanged || Mods.bSpell || Mods.bThrown) && SimCombatMath::IsEngaged(State, Attacker))
		{
			Accuracy -= SimFormulas::RangedWhileEngagedPenalty;
		}
		// Marked and the Guardian's zone both pull attacks onto one unit; the larger penalty applies.
		int32 FocusPenalty = 0;
		if (const FSimStatusInstance* Mark = Attacker.FindStatus(ESimStatus::Marked))
		{
			if (Mark->SourceId != Target.Id)
			{
				FocusPenalty = SimFormulas::MarkedAccuracyPenalty;
			}
		}
		if (SimCombatMath::InGuardianZone(State, Attacker, Target))
		{
			FocusPenalty = FMath::Max(FocusPenalty, SimFormulas::GuardianZonePenalty);
		}
		Accuracy -= FocusPenalty;
		// Cross-class combos: Exposed (weapon attacks) or held by an ally; the two don't stack.
		int32 ComboBonus = 0;
		if (SimCombatMath::IsExposedFor(Attacker, Target, Mods.IsWeaponAttack()))
		{
			ComboBonus = SimFormulas::ExposedAccuracyBonus;
		}
		if (SimCombatMath::IsHeldFor(State, Attacker, Target))
		{
			ComboBonus = FMath::Max(ComboBonus, SimFormulas::HeldAccuracyBonus);
		}
		Accuracy += ComboBonus;
		if (Attacker.HasStatus(ESimStatus::Emboldened))
		{
			Accuracy += SimFormulas::EmboldenedAccuracyBonus;
		}
		if (Attacker.HasStatus(ESimStatus::Hidden))
		{
			Accuracy += SimFormulas::HiddenAttackBonus;
		}
		Accuracy -= SimCombatMath::BlindedPenalty(Attacker);
		return Accuracy;
	}

	FSimAttackOutcome ResolveAttack(FSimState& State, const FSimContent& Content, int32 AttackerId, int32 TargetId,
		const FSimAttackMods& Mods, TArray<FSimEvent>& OutEvents)
	{
		FSimAttackOutcome Outcome;
		const FSimUnit* Attacker = State.FindUnit(AttackerId);
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Attacker || !Target || !Attacker->IsAlive() || !Target->IsAlive())
		{
			return Outcome;
		}

		// Counterspelling (Phase A): a spell attack an enemy stops before it flies (an aimed card was checked as it was cast).
		if (Mods.bSpell && !Mods.bContact && TryCounterspell(State, AttackerId, OutEvents))
		{
			return Outcome;
		}
		Attacker = State.FindUnit(AttackerId);
		Target = State.FindUnit(TargetId);
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, *Attacker, Mods.Loadout);
		const bool bMelee = !Profile.bRanged && !Mods.bSpell && !Mods.bThrown;

		// ---- Contact (collision combat, Sam 2026-12-01): the swing or shot is traced, and lands on what it meets ----
		Attacker = State.FindUnit(AttackerId);
		Target = State.FindUnit(TargetId);
		const bool bAttackerWasHidden = Attacker->HasStatus(ESimStatus::Hidden);
		const FSimPos AttackerFrom = Attacker->Position;
		const int32 Accuracy = AttackAccuracy(State, Content, *Attacker, *Target, Mods);
		// Forewarn's kept blow (carried to whoever it struck).
		int32 ForcedCritRoll = Mods.ForcedCritRoll;
		uint64 ForcedDamageSeed = Mods.ForcedDamageSeed;
		if (!Mods.bContact)
		{
			if (FSimUnit* Turning = State.FindUnit(AttackerId))
			{
				Turning->Facing = SimCombatMath::StepToward(Turning->Position, Target->Position);
			}
			// ---- Window: before the blow (Forewarn spends an omen: the blow's aim is pushed off its target) ----
			ESimTeam OracleTeam = ESimTeam::Party;
			bool bForewarned = RulesOfferForewarn(State, AttackerId, TargetId, bMelee, OracleTeam, OutEvents) > 0;
			if (State.bAwaitingDecision)
			{
				return Outcome;
			}
			// Doom: a doomed attacker's next blow goes astray as if forewarned.
			if (State.FindUnit(AttackerId)->HasStatus(ESimStatus::Doomed))
			{
				RemoveStatus(State, AttackerId, ESimStatus::Doomed, OutEvents);
				FSimEvent Astray = MakeEvent(State, ESimEventType::PathTriggered, AttackerId, TargetId);
				Astray.Name = FName(TEXT("Doomed"));
				OutEvents.Add(Astray);
				bForewarned = true;
			}
			// Deflection Field (Esper): a shot, throw or ranged spell at a deflecting unit veers as if forewarned.
			if (!bMelee && !bForewarned && State.FindUnit(TargetId)->HasStatus(ESimStatus::Deflecting))
			{
				FSimEvent Veer = MakeEvent(State, ESimEventType::PathTriggered, TargetId, AttackerId);
				Veer.Name = FName(TEXT("Deflecting"));
				OutEvents.Add(Veer);
				bForewarned = true;
			}
			Attacker = State.FindUnit(AttackerId);
			Target = State.FindUnit(TargetId);

			// One making of the blow: the target's jink (Evasion: it slips its body as the blow comes in, unless the blow
			// came from hiding), then the swing or the shot.
			struct FRulesContactDraw
			{
				FSimBodyShift Jink;
				FSimTrace Trace;
				int32 Struck = INDEX_NONE;
				int32 CritRoll = 0;
				uint64 DamageSeed = 0;
			};
			auto DrawContact = [&]() -> FRulesContactDraw
			{
				FRulesContactDraw Draw;
				Draw.Jink = bAttackerWasHidden ? FSimBodyShift() : SimDelivery::DrawJink(*Target, State.CombatRng);
				// Forewarn: a swing lands as if the ally had sidestepped (either side); a shot or throw veers off.
				const double Side = bForewarned ? (State.CombatRng.RollPercent() <= 50 ? 1.0 : -1.0) : 0.0;
				if (bForewarned && bMelee)
				{
					const FSimPos Toward = Target->Position - AttackerFrom;
					const double Length = FMath::Max(SimGeo::Epsilon, SimGeo::Distance(Target->Position, AttackerFrom));
					const FSimPos Across(-Toward.Y / Length * Side, Toward.X / Length * Side);
					Draw.Jink.UnitId = TargetId;
					Draw.Jink.To = Target->Position + Across * SimFormulas::ForewarnSidestepMetres;
				}
				if (bMelee)
				{
					const double Arc = Profile.Weapon ? Profile.Weapon->SwingDegrees() : 90.0;
					const FSimSwingResult Swing = SimDelivery::Swing(State, *Attacker, *Target, Profile.Range, Arc, Draw.Jink);
					Draw.Trace = Swing.Trace;
					Draw.Struck = Swing.StruckId;
					// Dazzled (double vision) and Blinded: some swings go wide.
					const int32 WidePercent = (Attacker->HasStatus(ESimStatus::Dazzled) ? SimFormulas::DazzledSwingMissPercent : 0)
						+ SimCombatMath::BlindedPenalty(*Attacker) * SimFormulas::BlindedSwingMissPercentPerPoint;
					if (WidePercent > 0 && State.CombatRng.RollPercent() <= WidePercent)
					{
						Draw.Struck = INDEX_NONE;
						Draw.Trace.UnitId = INDEX_NONE;
						Draw.Trace.ArcTo = 2.0 * SimGeo::AngleOf(Target->Position - AttackerFrom) - Draw.Trace.ArcFrom; // swept clean past
						Draw.Trace.To = Target->Position;
					}
				}
				else
				{
					// Aim error from the shooter's accuracy, with the target-specific pulls (Marked, the Guardian's zone, Exposed ...).
					const double Spread = SimDelivery::AttackSpread(Profile, Mods.bThrown) * SimDelivery::ShooterSpread(*Attacker) * Mods.SpreadScale;
					const double Error = SimDelivery::AimErrorRadians(Accuracy, Spread, Attacker->HasStatus(ESimStatus::Dazzled));
					TArray<int32> StruckList;
					const double Range = FMath::Max(Profile.Range, SimGeo::Gap(*Attacker, *Target));
					FSimPos AimAt = Target->Position;
					if (bForewarned)
					{
						const double Veer = FMath::DegreesToRadians(SimFormulas::ForewarnVeerDegrees) * Side;
						const FSimPos Offset = Target->Position - Attacker->Position;
						AimAt = Attacker->Position + FSimPos(Offset.X * FMath::Cos(Veer) - Offset.Y * FMath::Sin(Veer), Offset.X * FMath::Sin(Veer) + Offset.Y * FMath::Cos(Veer));
					}
					Draw.Trace = SimDelivery::Shoot(State, *Attacker, AimAt, Range, Error, State.CombatRng, StruckList, 0, Draw.Jink, Mods.bIgnoreCover);
					Draw.Struck = StruckList.Num() > 0 ? StruckList[0] : INDEX_NONE;
					if ((Mods.bThrown && !Profile.bRanged) || Profile.bThrown)
					{
						Draw.Trace.Kind = ESimTraceKind::Throw;
					}
				}
				return Draw;
			};

			FRulesContactDraw Kept = DrawContact();
			const FSimBodyShift& Jink = Kept.Jink;
			FSimTrace Trace = Kept.Trace;
			const int32 Struck = Kept.Struck;
			if (Jink.IsSet())
			{
				FSimTrace Slip;
				Slip.Kind = ESimTraceKind::Jink;
				Slip.From = Target->Position;
				Slip.To = Jink.To;
				Slip.Metres = SimGeo::Distance(Slip.From, Slip.To);
				OutEvents.Add(Slip.ToEvent(State.Round, TargetId, NAME_None));
			}
			OutEvents.Add(Trace.ToEvent(State.Round, AttackerId, Profile.Weapon ? Profile.Weapon->Id : NAME_None));
			Outcome.StruckId = Struck;

			if (Struck != TargetId)
			{
				// It missed the target: a clean miss, or it struck whoever was in the way.
				FSimEvent Missed = MakeEvent(State, ESimEventType::AttackRolled, AttackerId, TargetId);
				Missed.Total = 0;
				Missed.Against = 0;
				Missed.bHit = false;
				Missed.bCover = Trace.bBlocked;
				OutEvents.Add(Missed);
				Outcome.bRolled = true;
				if (FSimUnit* Revealed = State.FindUnit(AttackerId))
				{
					if (Revealed->HasStatus(ESimStatus::Hidden))
					{
						RemoveStatus(State, AttackerId, ESimStatus::Hidden, OutEvents);
					}
				}
				if (Struck != INDEX_NONE)
				{
					FSimAttackMods Landed = Mods;
					Landed.bContact = true;
					Landed.ForcedCritRoll = ForcedCritRoll;
					Landed.ForcedDamageSeed = ForcedDamageSeed;
					const FSimAttackOutcome Other = ResolveAttack(State, Content, AttackerId, Struck, Landed, OutEvents);
					Outcome.Roll = Other.Roll;
					Outcome.HPLost = Other.HPLost;
					Outcome.Overkill = Other.Overkill;
				}
				else if (bMelee)
				{
					RulesRiposte(State, Content, TargetId, AttackerId, OutEvents);
				}
				return Outcome;
			}
		}
		Outcome.StruckId = TargetId;

		// ---- The roll: no longer to hit, only to crit ----
		Attacker = State.FindUnit(AttackerId);
		Target = State.FindUnit(TargetId);
		// Read the Field (Warlord): the hero a revealed intent aims at saw it coming and takes less.
		int32 ForesightReduction = 0;
		if (const FSimIntent* Intent = State.FindIntent(AttackerId))
		{
			if (Intent->bRevealed && Intent->IsPending() && Intent->TargetId == TargetId && Intent->Round == State.Round)
			{
				ForesightReduction = SimFormulas::ReadTheFieldReduction;
			}
		}
		const int32 Evasion = 0;

		int32 HitRoll = ForcedCritRoll > 0 ? ForcedCritRoll : State.CombatRng.RollPercent();
		// SixthSense (Oracle): the first blow on it lands at half strength.
		bool bSixthSense = false;
		if (Target->HasStatus(ESimStatus::SixthSense))
		{
			bSixthSense = true;
			RemoveStatus(State, TargetId, ESimStatus::SixthSense, OutEvents);
		}
		// Twist of Fate (Oracle): the best banked omen replaces a lower roll.
		if (Mods.bUseOmen)
		{
			if (FSimUnit* Seer = State.FindUnit(AttackerId))
			{
				int32 Best = 0;
				for (const int32 Omen : Seer->Omens)
				{
					Best = FMath::Max(Best, Omen);
				}
				if (Best > HitRoll)
				{
					Seer->Omens.RemoveSingle(Best);
					FSimEvent OmenEvent = MakeEvent(State, ESimEventType::PathTriggered, AttackerId, TargetId);
					OmenEvent.Name = FName(SimEnums::ToString(ESimPath::Forewarn));
					OmenEvent.Roll = HitRoll;
					OmenEvent.Value = Best;
					OutEvents.Add(OmenEvent);
					HitRoll = Best;
				}
			}
		}
		Attacker = State.FindUnit(AttackerId);
		Target = State.FindUnit(TargetId);
		FSimAttackRoll Roll = SimCombatMath::ResolveAttackRoll(HitRoll, Accuracy, Evasion, Profile.CritChance);
		if (Mods.bForceCrit && Roll.bHit)
		{
			Roll.bCrit = true;
		}
		// Destiny's Gift: the attacker's next connecting blow is a critical one.
		if (Roll.bHit && State.FindUnit(AttackerId)->HasStatus(ESimStatus::Destined))
		{
			Roll.bCrit = true;
			RemoveStatus(State, AttackerId, ESimStatus::Destined, OutEvents);
			Attacker = State.FindUnit(AttackerId);
			Target = State.FindUnit(TargetId);
		}
		// Mirror images: a hit finds the real target 1 time in (images + 1); otherwise it pops an image.
		bool bHitImage = false;
		if (Roll.bHit)
		{
			if (FSimStatusInstance* Images = Target->Statuses.FindByPredicate([](const FSimStatusInstance& I) { return I.Status == ESimStatus::Images; }))
			{
				if (Images->Magnitude > 0 && State.CombatRng.RangeInclusive(0, Images->Magnitude) > 0)
				{
					bHitImage = true;
					Roll.bHit = false;
					Roll.bCrit = false;
					--Images->Magnitude;
				}
			}
		}

		FSimEvent AttackEvent = MakeEvent(State, ESimEventType::AttackRolled, AttackerId, TargetId);
		AttackEvent.Roll = Roll.Roll;
		AttackEvent.Total = Roll.HitChance;
		AttackEvent.Against = Roll.Evasion;
		AttackEvent.bHit = Roll.bHit;
		AttackEvent.bCrit = Roll.bCrit;
		AttackEvent.bCover = false;
		OutEvents.Add(AttackEvent);

		if (bHitImage)
		{
			AttackEvent.Name = FName(TEXT("MirrorImage"));
		}
		if (bHitImage && Target->FindStatus(ESimStatus::Images) && Target->FindStatus(ESimStatus::Images)->Magnitude <= 0)
		{
			RemoveStatus(State, TargetId, ESimStatus::Images, OutEvents);
		}

		Outcome.bRolled = true;
		Outcome.bHit = Roll.bHit;
		Outcome.bCrit = Roll.bCrit;
		Outcome.Roll = Roll.Roll;

		// Attacking gives away your position, hit or miss.
		if (Attacker->HasStatus(ESimStatus::Hidden))
		{
			RemoveStatus(State, AttackerId, ESimStatus::Hidden, OutEvents);
		}

		if (!Roll.bHit)
		{
			if (bMelee && !Mods.bContact)
			{
				RulesRiposte(State, Content, TargetId, AttackerId, OutEvents);
			}
			return Outcome;
		}

		// ---- Window: attack hit (Parry, Protective Instinct, Intercept, Warding Prayer) ----
		// The target is asked first, then its allies in unit order: adjacent ones, Clerics within Warding Prayer range,
		// and for a ranged attack, Guardians next to its line of fire (Protective Instinct steps into the shot).
		// The line of fire, less the ends: a unit within melee reach of it can step into the shot.
		const FSimPos FireFrom = AttackerFrom;
		const FSimPos FireTo = Target->Position;
		const double FireGap = Attacker->Radius + Target->Radius;
		auto NextToFireLine = [bMelee, &FireFrom, &FireTo, FireGap](const FSimUnit& Unit)
		{
			if (bMelee || SimGeo::Distance(FireFrom, FireTo) <= FireGap)
			{
				return false;
			}
			return SimGeo::DistanceToSegment(Unit.Position, FireFrom, FireTo) - Unit.Radius <= SimGeo::MeleeReach + SimGeo::Epsilon;
		};
		TArray<int32> Reactors;
		Reactors.Add(TargetId);
		for (const FSimUnit& Unit : State.Units)
		{
			const double Gap = SimGeo::Gap(Unit, *Target);
			const bool bNear = SimGeo::Within(Gap, SimGeo::MeleeReach)
				|| (Unit.HasReaction(ESimReaction::ShieldOfFaith) && SimGeo::Within(Gap, SimFormulas::ShieldOfFaithRange))
				|| (Unit.HasReaction(ESimReaction::ProtectiveInstinct) && NextToFireLine(Unit))
				|| (SimGeo::Within(Gap, SimFormulas::BodyBlockStepMetres + SimGeo::MeleeReach) && FindReactionCard(Content, Unit, ESimReaction::BodyBlock));
			// Nobody shields an illusion.
			if (Unit.Id != TargetId && Unit.Team == Target->Team && Unit.IsAlive() && bNear && !Target->bIllusion)
			{
				Reactors.Add(Unit.Id);
			}
		}
		const FSimPos HitTile = Target->Position;
		const double HitRadius = Target->Radius;
		// Body Block: the free spot touching the ally on the attacker's side, if the blocker can step there.
		auto BodyBlockSpot = [&](const FSimUnit& Blocker, FSimPos& OutSpot) -> bool
		{
			const FSimUnit* From = State.FindUnit(AttackerId);
			const double Length = From ? SimGeo::Distance(From->Position, HitTile) : 0.0;
			if (Length < SimGeo::Epsilon)
			{
				return false;
			}
			const FSimPos Want = HitTile + (From->Position - HitTile) * ((HitRadius + Blocker.Radius + 0.05) / Length);
			FSimPos Spot;
			if (!SimPathfinding::NearestFreeSpot(State, Blocker, Want, 0.75, Spot)
				|| SimGeo::Distance(Blocker.Position, Spot) > SimFormulas::BodyBlockStepMetres + SimGeo::Epsilon)
			{
				return false;
			}
			OutSpot = Spot;
			return true;
		};

		int32 DamageTargetId = TargetId;
		int32 Reduction = 0;
		bool bHalf = false;
		bool bRedirected = false;
		int32 CounterId = INDEX_NONE;
		/** Who gets the credit for damage stopped by Parry or Protective Instinct (metrics only). */
		int32 ProtectorId = INDEX_NONE;

		// Stand Fast (Warlord): the first attack that hits a covered ally hits the Warlord instead.
		if (const FSimStatusInstance* Cover = Target->FindStatus(ESimStatus::Covered))
		{
			const int32 CoverId = Cover->SourceId;
			const FSimUnit* Coverer = State.FindUnit(CoverId);
			// Living Wall (Body Block's Legendary, magnitude 1): every blow until the coverer's next turn, not just the first.
			if (Cover->Magnitude <= 0)
			{
				RemoveStatus(State, TargetId, ESimStatus::Covered, OutEvents);
			}
			if (Coverer && Coverer->IsAlive() && CoverId != TargetId && CoverId != AttackerId)
			{
				DamageTargetId = CoverId;
				bRedirected = true;
				ProtectorId = CoverId;
				FSimEvent Covered = MakeEvent(State, ESimEventType::PathTriggered, CoverId, AttackerId);
				Covered.Name = FName(TEXT("StandFast"));
				OutEvents.Add(Covered);
			}
		}

		for (const int32 ReactorId : Reactors)
		{
			const FSimUnit* Reactor = State.FindUnit(ReactorId);
			if (!Reactor || !Reactor->CanReact())
			{
				continue;
			}

			FSimDecision Decision;
			Decision.Window = ESimReactionWindow::AttackHit;
			Decision.ReactorId = ReactorId;
			Decision.TriggerId = AttackerId;
			Decision.TargetId = TargetId;
			Decision.HitChance = Roll.HitChance;
			Decision.Accuracy = Roll.Accuracy;
			Decision.Roll = Roll.Roll;
			Decision.bMeleeAttack = bMelee;

			if (ReactorId == TargetId)
			{
				if (bMelee && Reactor->HasReaction(ESimReaction::Parry))
				{
					AddReactionOption(Decision.Options, ESimReaction::Parry);
				}
				// Collision combat: Dodge and Shield answer a blow that connected (they used to raise Evasion before the roll).
				if (Reactor->HasReaction(ESimReaction::Dodge))
				{
					AddReactionOption(Decision.Options, ESimReaction::Dodge);
				}
				if (Reactor->HasReaction(ESimReaction::Shield) && !Reactor->HasStatus(ESimStatus::Silenced) && Reactor->ShieldWard <= 0
					&& (Reactor->Path == ESimPath::WildMagic || Reactor->ResourceCurrent >= SimFormulas::ShieldManaCost))
				{
					AddReactionOption(Decision.Options, ESimReaction::Shield);
				}
				if (Reactor->HasReaction(ESimReaction::ProtectiveInstinct))
				{
					AddReactionOption(Decision.Options, ESimReaction::ProtectiveInstinct);
				}
			}
			else
			{
				const bool bAdjacent = SimGeo::Within(SimGeo::Gap(Reactor->Position, Reactor->Radius, HitTile, HitRadius), SimGeo::MeleeReach);
				const bool bCoversShot = NextToFireLine(*Reactor);
				if ((bAdjacent || bCoversShot) && !bRedirected && Reactor->HasReaction(ESimReaction::ProtectiveInstinct))
				{
					AddReactionOption(Decision.Options, ESimReaction::ProtectiveInstinct);
				}
				if (bAdjacent && !bRedirected)
				{
					if (const FSimCardDef* Card = FindReactionCard(Content, *Reactor, ESimReaction::Intercept))
					{
						AddReactionOption(Decision.Options, ESimReaction::Intercept, Card->Id);
					}
				}
				FSimPos BlockSpot;
				if (!bRedirected && BodyBlockSpot(*Reactor, BlockSpot))
				{
					if (const FSimCardDef* Card = FindReactionCard(Content, *Reactor, ESimReaction::BodyBlock))
					{
						AddReactionOption(Decision.Options, ESimReaction::BodyBlock, Card->Id);
					}
				}
			}
			// Warding Prayer: the target itself or a Cleric within range, unless Silenced. A Mender is only asked
			// once the target is bloodied: before that it keeps its reaction for Answered Prayer (tuning: it passed
			// on 95% of these prompts, about 1 a round).
			const FSimUnit* WardTarget = State.FindUnit(TargetId);
			const bool bMenderHoldsBack = Reactor->Path == ESimPath::Redemption && !(WardTarget && WardTarget->IsBloodied());
			if (Reactor->HasReaction(ESimReaction::ShieldOfFaith) && !Reactor->HasStatus(ESimStatus::Silenced) && !bMenderHoldsBack
				&& SimGeo::Within(SimGeo::Gap(Reactor->Position, Reactor->Radius, HitTile, HitRadius), SimFormulas::ShieldOfFaithRange))
			{
				AddReactionOption(Decision.Options, ESimReaction::ShieldOfFaith);
			}
			if (Decision.Options.Num() == 0)
			{
				continue;
			}

			const int32 Choice = AskReaction(State, Decision);
			if (State.bAwaitingDecision)
			{
				return Outcome;
			}
			if (Choice == INDEX_NONE)
			{
				continue;
			}

			const FSimReactionOption Option = Decision.Options[Choice];
			SpendReaction(State, Content, ReactorId, Option, OutEvents);
			Reactor = State.FindUnit(ReactorId);
			FSimEvent Event = MakeReactionEvent(State, Option.Reaction, ReactorId, AttackerId);

			switch (Option.Reaction)
			{
			case ESimReaction::Parry:
				Reduction += FMath::Max(1, Reactor->Stats.Proficiency + Reactor->Attributes.Modifier(Reactor->GoverningAttribute));
				Event.Value = Reduction;
				OutEvents.Add(Event);
				ProtectorId = ProtectorId == INDEX_NONE ? ReactorId : ProtectorId;
				break;

			case ESimReaction::Dodge:
			{
				// Rolls with the blow: proficiency + Agility modifier off this hit.
				const int32 Rolled = FMath::Max(1, Reactor->Stats.Proficiency + Reactor->Attributes.Modifier(ESimAttribute::Agility) + SimFormulas::DodgeFlatReduction);
				Reduction += Rolled;
				Event.Value = Rolled;
				OutEvents.Add(Event);
				ProtectorId = ProtectorId == INDEX_NONE ? ReactorId : ProtectorId;
				break;
			}

			case ESimReaction::Shield:
			{
				// A ward that cuts this hit and every other until the Magus's next turn (FSimUnit::ShieldWard).
				const int32 Ward = FMath::Max(1, Reactor->Stats.Proficiency + Reactor->Attributes.Modifier(Reactor->GoverningAttribute) + SimFormulas::ShieldFlatReduction);
				if (Reactor->Path != ESimPath::WildMagic) // Wild Magic: free
				{
					ChangeResource(State, ReactorId, -SimFormulas::ShieldManaCost, OutEvents);
				}
				if (FSimUnit* Shielded = State.FindUnit(ReactorId))
				{
					Shielded->ShieldWard = Ward;
				}
				Event.Value = Ward;
				OutEvents.Add(Event);
				ProtectorId = ProtectorId == INDEX_NONE ? ReactorId : ProtectorId;
				break;
			}

			case ESimReaction::ShieldOfFaith:
			{
				const int32 Warded = FMath::Max(1, Reactor->Stats.Proficiency + Reactor->Attributes.Modifier(Reactor->GoverningAttribute));
				Reduction += Warded;
				Event.Value = Warded;
				OutEvents.Add(Event);
				ProtectorId = ProtectorId == INDEX_NONE ? ReactorId : ProtectorId;
				break;
			}

			case ESimReaction::Intercept:
				DamageTargetId = ReactorId;
				bRedirected = true;
				ProtectorId = ReactorId;
				OutEvents.Add(Event);
				ApplyStatus(State, AttackerId, ESimStatus::Taunted, 2, ReactorId, 0, OutEvents);
				// The card's own statuses (its Rares / Legendary): Self on you, Target on the ally.
				if (const FSimCardDef* Card = Content.FindCard(Option.CardId))
				{
					for (const FSimCardEffect& Effect : Card->Effects)
					{
						if (Effect.Type == ESimEffectType::ApplyStatus)
						{
							ApplyStatus(State, Effect.Who == ESimEffectWho::Self ? ReactorId : TargetId, Effect.Status, Effect.Duration, ReactorId,
								Effect.Magnitude, OutEvents);
						}
					}
				}
				if (const FSimUnit* Blocker = State.FindUnit(ReactorId))
				{
					if (Blocker->HasStatus(ESimStatus::SixthSense))
					{
						bHalf = true;
						RemoveStatus(State, ReactorId, ESimStatus::SixthSense, OutEvents);
					}
				}
				break;

			case ESimReaction::BodyBlock:
			{
				// Step into the line, take the blow, and the card's statuses land as you do.
				FSimPos BlockSpot;
				if (BodyBlockSpot(*Reactor, BlockSpot))
				{
					PlaceUnit(State, ReactorId, ReactorId, BlockSpot, OutEvents);
				}
				DamageTargetId = ReactorId;
				bRedirected = true;
				ProtectorId = ReactorId;
				OutEvents.Add(Event);
				if (const FSimCardDef* Card = Content.FindCard(Option.CardId))
				{
					for (const FSimCardEffect& Effect : Card->Effects)
					{
						if (Effect.Type == ESimEffectType::ApplyStatus)
						{
							ApplyStatus(State, Effect.Who == ESimEffectWho::Self ? ReactorId : TargetId, Effect.Status, Effect.Duration, ReactorId,
								Effect.Magnitude, OutEvents);
						}
					}
				}
				if (const FSimUnit* Blocker = State.FindUnit(ReactorId))
				{
					if (Blocker->HasStatus(ESimStatus::SixthSense))
					{
						bHalf = true;
						RemoveStatus(State, ReactorId, ESimStatus::SixthSense, OutEvents);
					}
				}
				break;
			}

			case ESimReaction::ProtectiveInstinct:
			{
				// Roll against the attack roll; beat it (by the accuracy gap, PercentPerPoint a point) to take the
				// blow at half damage and counter.
				const int32 PIRoll = State.CombatRng.RollPercent();
				const int32 PINeed = Roll.Roll + SimFormulas::PercentPerPoint * (Roll.Accuracy - Reactor->Stats.Accuracy);
				const bool bWon = PIRoll > PINeed;
				Event.Roll = PIRoll;
				Event.Total = PINeed;
				Event.Against = Roll.Roll;
				Event.bHit = bWon;
				OutEvents.Add(Event);
				if (bWon)
				{
					DamageTargetId = ReactorId;
					bHalf = true;
					bRedirected = true;
					CounterId = ReactorId;
					ProtectorId = ReactorId;
					if (ReactorId != TargetId)
					{
						ApplyStatus(State, AttackerId, ESimStatus::Taunted, 1, ReactorId, 0, OutEvents);
					}
				}
				break;
			}

			default:
				OutEvents.Add(Event);
				break;
			}
		}

		// ---- Path bonus, once per turn: Exploit Opening sneak dice (2d6 / 3d6 at 5 / 4d6 at 11), Steady Aim +1[W],
		// each one die more against a target another class set up (SimCombatMath::IsSetUpFor),
		// Righteous Smite (the command's Empower in Faith, 1d8 Holy each) ----
		FSimAttackMods DamageMods = Mods;
		// Melee precision: situational accuracy (cards, Emboldened, Exposed, Marked, the Guardian's zone ...) changes how
		// well a connecting blow lands. Ranged precision went into the aim instead.
		if (bMelee)
		{
			const int32 Situational = Accuracy - Profile.Accuracy;
			const int32 Precision = FMath::Clamp(100 + SimFormulas::MeleePrecisionPercentPerPoint * Situational,
				SimFormulas::MeleePrecisionMinPercent, SimFormulas::MeleePrecisionMaxPercent);
			DamageMods.DamagePercent = DamageMods.DamagePercent * Precision / 100;
		}
		int32 SmiteSpent = 0;
		ESimPath TriggeredPath = ESimPath::None; // Steady Aim or Exploit Opening, for the combos
		if (FSimUnit* PathUser = State.FindUnit(AttackerId))
		{
			const FSimUnit* Original = State.FindUnit(TargetId);
			bool bPathBonus = false;
			if (!PathUser->Budget.bPathBonusUsed && DamageMods.Weapon > 0.0 && Original)
			{
				if (PathUser->Path == ESimPath::ExploitOpening && bMelee)
				{
					bPathBonus = RulesHasOpening(State, *PathUser, *Original, bAttackerWasHidden, AttackerFrom);
				}
				// Steady Aim rides on the bow (the ranged loadout's bow or crossbow), not the Marksman's sword or a throw.
				else if (PathUser->Path == ESimPath::SteadyAim && !bMelee && Profile.bRanged && !Profile.bThrown)
				{
					const double MyHeight = State.Grid.HeightAt(PathUser->Position);
					const double TheirHeight = State.Grid.HeightAt(Original->Position) + SimGeo::HighGroundRise;
					// Synergy: a Marked or Slowed target gives Steady Aim even after moving.
					bPathBonus = !PathUser->Budget.bMovedThisTurn || MyHeight > TheirHeight
						|| Original->HasStatus(ESimStatus::Marked) || Original->HasStatus(ESimStatus::Slowed);
				}
				else if (PathUser->Path == ESimPath::Sleight && Original->Team != PathUser->Team)
				{
					// Sleight: the first weapon hit on an enemy each turn is a cheap shot (more if it still has a plan to break).
					bPathBonus = true;
				}
				else if (PathUser->Path == ESimPath::RighteousSmite && bMelee && State.PendingEmpower > 0)
				{
					SmiteSpent = FMath::Min3(State.PendingEmpower, SimFormulas::PathEmpowerCap(PathUser->Level), PathUser->ResourceCurrent);
				}
			}
			if (SmiteSpent > 0)
			{
				PathUser->Budget.bPathBonusUsed = true;
				State.PendingEmpower = 0;
				DamageMods.SmiteD8 += SmiteSpent;
				FSimEvent PathEvent = MakeEvent(State, ESimEventType::PathTriggered, AttackerId, TargetId);
				PathEvent.Name = FName(SimEnums::ToString(ESimPath::RighteousSmite));
				PathEvent.Value = SmiteSpent;
				OutEvents.Add(PathEvent);
				ChangeResource(State, AttackerId, -SmiteSpent, OutEvents);
			}
			else if (bPathBonus)
			{
				// Exploit Opening: sneak dice, plus 1d6 more from Hidden (an ambush, tuning pass 6). Value counts d6s.
				// Steady Aim: +1[W]. Value counts weapon dice.
				int32 BonusDice = 0;
				if (PathUser->Path == ESimPath::ExploitOpening)
				{
					BonusDice = SimFormulas::SneakDice(PathUser->Level) + (bAttackerWasHidden ? 1 : 0)
						+ (SimCombatMath::IsSetUpFor(*PathUser, *Original) ? 1 : 0);
					DamageMods.SneakD6 += BonusDice;
				}
				else if (PathUser->Path == ESimPath::Sleight)
				{
					const FSimIntent* Plan = State.FindIntent(Original->Id);
					// Plus 1d6 per card stolen this fight (up to SimFormulas::RobBlindStealCap).
					BonusDice = SimFormulas::SleightDice(PathUser->Level, Plan && Plan->IsPending())
						+ FMath::Min(PathUser->StealsThisFight, SimFormulas::RobBlindStealCap);
					DamageMods.SneakD6 += BonusDice;
				}
				else
				{
					BonusDice = SimFormulas::PathBonusWeaponDice(PathUser->Path, PathUser->Level)
						+ (SimCombatMath::IsSetUpFor(*PathUser, *Original) ? 1 : 0);
					DamageMods.Weapon += BonusDice;
				}
				PathUser->Budget.bPathBonusUsed = true;
				TriggeredPath = PathUser->Path;
				FSimEvent PathEvent = MakeEvent(State, ESimEventType::PathTriggered, AttackerId, TargetId);
				PathEvent.Name = FName(SimEnums::ToString(PathUser->Path));
				PathEvent.Value = BonusDice;
				OutEvents.Add(PathEvent);
			}
		}

		// ---- Damage ----
		// Resistances apply to what was rolled, against whoever takes the blow: the smite dice as Holy, the rest
		// as the attack's kind.
		// Cross-class combos: an Exposed target loses some Armor to weapon attacks; a set-up target pays the front line.
		bool bComboTarget = false;
		int32 ComboPiercing = 0;
		if (const FSimUnit* Striker = State.FindUnit(AttackerId))
		{
			if (const FSimUnit* Taker = State.FindUnit(DamageTargetId))
			{
				bComboTarget = SimCombatMath::IsComboTargetFor(State, *Striker, *Taker, Mods.IsWeaponAttack());
				ComboPiercing = SimCombatMath::IsExposedFor(*Striker, *Taker, Mods.IsWeaponAttack()) ? SimFormulas::ExposedPiercing : 0;
			}
		}
		int32 SmiteRolled = 0;
		FSimRng ForewarnRng(ForcedDamageSeed, SimFormulas::ForewarnDamageStream);
		int32 RawRolled = RollAttackDamage(Profile, DamageMods, Roll.bCrit, ForcedDamageSeed != 0 ? ForewarnRng : State.CombatRng, &SmiteRolled);
		// The Holy part of the hit as rolled: the smite dice, or all of it for a Holy attack (the Zealot's heal).
		const int32 HolyRolled = DamageMods.Kind == ESimDamageKind::Holy ? RawRolled : FMath::Min(SmiteRolled, RawRolled);
		if (const FSimUnit* Taker = State.FindUnit(DamageTargetId))
		{
			const int32 SmitePart = FMath::Min(SmiteRolled, RawRolled);
			RawRolled = SimCombatMath::TypedDamage(*Taker, DamageMods.Kind, RawRolled - SmitePart)
				+ SimCombatMath::TypedDamage(*Taker, ESimDamageKind::Holy, SmitePart);
		}
		int32 Raw = RawRolled;
		if (bHalf || bSixthSense)
		{
			Raw /= 2;
		}
		// Shield's ward on whoever takes it, and Read the Field's warning.
		if (const FSimUnit* Taker = State.FindUnit(DamageTargetId))
		{
			Reduction += Taker->ShieldWard;
		}
		Reduction += DamageTargetId == TargetId ? ForesightReduction : 0;
		Raw = FMath::Max(0, Raw - Reduction);

		// Metrics: damage stopped (before Armor), and blows taken for an ally (Intercept, Protective Instinct).
		const bool bTookForAlly = bRedirected && DamageTargetId != TargetId;
		if (ProtectorId != INDEX_NONE && (RawRolled > Raw || bTookForAlly))
		{
			FSimEvent Prevented = MakeEvent(State, ESimEventType::DamagePrevented, ProtectorId, TargetId);
			Prevented.Value = RawRolled - Raw;
			Prevented.bHit = bTookForAlly;
			OutEvents.Add(Prevented);
		}

		const FSimUnit* Victim = State.FindUnit(DamageTargetId);
		const int32 HPBefore = Victim ? Victim->HP : 0;
		const bool bWasBloodied = !Victim || Victim->IsBloodied();
		const int32 Landed = DealDamage(State, AttackerId, DamageTargetId, Raw, Profile.Piercing + Mods.Piercing + ComboPiercing, false, Roll.bCrit, OutEvents,
			Mods.bIgnoreGuard);
		Outcome.Overkill = State.LastOverkill;

		// Zealot (class roles rework): a Holy weapon hit (smite dice, or a Holy melee card) heals the most wounded ally
		// within ZealotHolyHealRange for ZealotHolyHealPercent of the Holy damage (at least 1), once per turn.
		if (FSimUnit* Zealot = State.FindUnit(AttackerId))
		{
			if (Zealot->Path == ESimPath::RighteousSmite && bMelee && Landed > 0 && HolyRolled > 0 && !Zealot->Budget.bHolyHealUsed && !State.bCombatOver)
			{
				Zealot->Budget.bHolyHealUsed = true;
				// Combo: smiting a set-up enemy heals more.
				const int32 ComboHeal = bComboTarget ? (SimFormulas::SmiteStep * SimFormulas::ZealotComboHealD8).RollWhole(State.CombatRng) : 0;
				RulesSmiteHeal(State, AttackerId, FMath::Max(1, HolyRolled * SimFormulas::ZealotHolyHealPercent / 100) + ComboHeal, OutEvents);
			}
		}

		// Fury: landing melee damage builds the attacker's resource.
		if (const FSimUnit* Striker = State.FindUnit(AttackerId))
		{
			if (bMelee && Landed > 0 && Striker->IsAlive() && Striker->ResourceOnMeleeHit > 0)
			{
				ChangeResource(State, AttackerId, Striker->ResourceOnMeleeHit, OutEvents);
			}
		}

		// ---- Cross-class combos: setups from the backline, payoffs for the front line ----
		if (const FSimUnit* Striker = State.FindUnit(AttackerId))
		{
			const FSimUnit* Taker = State.FindUnit(DamageTargetId);
			const bool bTakerUp = Taker && Taker->IsAlive() && Taker->Team != Striker->Team;
			// Reckless Impulse: hitting a set-up enemy builds extra Fury.
			if (Striker->IsAlive() && Striker->Path == ESimPath::RecklessImpulse && bComboTarget && Landed > 0)
			{
				ChangeResource(State, AttackerId, SimFormulas::BerserkerComboFury, OutEvents);
			}
			// Evoker damage spells, Steady Aim and Exploit Opening hits expose; so do the Esper's Force spells (batch 4, with
			// SimFormulas::bEsperForceExposes: the cross-class combo the Evoker gets).
			const bool bExposes = (Striker->Path == ESimPath::Overchannel && Mods.bSpell)
				|| (SimFormulas::bEsperForceExposes && Striker->Path == ESimPath::KineticMomentum && Mods.bSpell && Mods.Kind == ESimDamageKind::Force)
				|| TriggeredPath == ESimPath::SteadyAim || TriggeredPath == ESimPath::ExploitOpening;
			if (bTakerUp && bExposes)
			{
				ApplyStatus(State, DamageTargetId, ESimStatus::Exposed, SimFormulas::ExposedDuration, AttackerId, 0, OutEvents);
			}
			// Binding Weave: the Enchanter's spells that hit also Slow.
			Taker = State.FindUnit(DamageTargetId);
			if (Taker && Taker->IsAlive() && Taker->Team != Striker->Team && Striker->Path == ESimPath::BindingWeave && Mods.bSpell)
			{
				ApplyStatus(State, DamageTargetId, ESimStatus::Slowed, SimFormulas::BindingSlowTurns, AttackerId, 0, OutEvents);
			}
		}
		// Pressed (the Warlord's Press the Attack): this weapon hit Exposes the target for the rest of the party.
		if (const FSimUnit* Striker = State.FindUnit(AttackerId))
		{
			const FSimUnit* Taker = State.FindUnit(DamageTargetId);
			if (Striker->HasStatus(ESimStatus::Pressed) && Mods.IsWeaponAttack() && Taker && Taker->IsAlive() && Taker->Team != Striker->Team)
			{
				ApplyStatus(State, DamageTargetId, ESimStatus::Exposed, SimFormulas::ExposedDuration, AttackerId, 0, OutEvents);
				RemoveStatus(State, AttackerId, ESimStatus::Pressed, OutEvents);
			}
		}
		// Sleight (Trickster): the hit that took the path bonus throws the target's plan off, if it still has one.
		if (TriggeredPath == ESimPath::Sleight)
		{
			BreakIntent(State, TargetId, AttackerId, OutEvents);
		}

		Victim = State.FindUnit(DamageTargetId);
		Outcome.HPLost = Victim ? HPBefore - Victim->HP : 0;
		Outcome.bDowned = Victim && !Victim->IsAlive();

		// ---- Window: ally wounded (Answered Prayer), when this hit took the victim to half HP or below ----
		if (Victim && Victim->IsAlive() && !bWasBloodied && Victim->IsBloodied() && !CheckCombatOver(State, OutEvents))
		{
			RulesOfferWardingPrayer(State, Content, AttackerId, DamageTargetId, OutEvents);
			if (State.bAwaitingDecision)
			{
				return Outcome;
			}
		}

		// Exploit Opening: a melee attack that downs its target lets the Assassin slip back into hiding
		// (tuning pass 5: enemy archers focused the Assassin down in round 3 of most level 1 ambushes).
		if (SimFormulas::bKillHides && bMelee && Outcome.bDowned && !State.bCombatOver)
		{
			const FSimUnit* Killer = State.FindUnit(AttackerId);
			if (Killer && Killer->IsAlive() && Killer->Path == ESimPath::ExploitOpening && !Killer->HasStatus(ESimStatus::Hidden))
			{
				// Only for a round (tuning pass 13): it wears off at the end of the Assassin's next turn.
				ApplyStatus(State, AttackerId, ESimStatus::Hidden, SimFormulas::KillHiddenTurns, AttackerId, 0, OutEvents);
				if (FSimUnit* Hider = State.FindUnit(AttackerId))
				{
					if (FSimStatusInstance* Hidden = Hider->Statuses.FindByPredicate([](const FSimStatusInstance& Instance) { return Instance.Status == ESimStatus::Hidden; }))
					{
						Hidden->bTimed = true;
						Hidden->Duration = SimFormulas::KillHiddenTurns;
					}
				}
			}
		}

		// ---- Battle Command (Warlord): once a turn, a melee hit on its own turn sends an ally in after it ----
		if (bMelee && !State.bCombatOver)
		{
			FSimUnit* Warlord = State.FindUnit(AttackerId);
			const FSimUnit* Mark = State.FindUnit(TargetId);
			if (Warlord && Mark && Warlord->IsAlive() && Mark->IsAlive() && Warlord->Path == ESimPath::BattleCommand
				&& !Warlord->Budget.bPathBonusUsed && RulesIsTakingTurn(State, AttackerId))
			{
				const int32 CommandedId = RulesPickCommanded(State, Content, *Warlord, *Mark);
				if (CommandedId != INDEX_NONE)
				{
					Warlord->Budget.bPathBonusUsed = true;
					FSimEvent PathEvent = MakeEvent(State, ESimEventType::PathTriggered, AttackerId, CommandedId);
					PathEvent.Name = FName(SimEnums::ToString(ESimPath::BattleCommand));
					OutEvents.Add(PathEvent);
					// The commanded swing gets the ally's own path bonus whether or not it used it this turn (unless
					// SimFormulas::bBattleCommandPathBonus is off), and leaves that bonus as it was for the ally's own turn.
					FSimUnit* Commanded = State.FindUnit(CommandedId);
					const bool bBonusWasUsed = Commanded->Budget.bPathBonusUsed;
					Commanded->Budget.bPathBonusUsed = !SimFormulas::bBattleCommandPathBonus;
					ResolveAttack(State, Content, CommandedId, TargetId, FSimAttackMods(), OutEvents);
					if (State.bAwaitingDecision)
					{
						return Outcome;
					}
					if (FSimUnit* After = State.FindUnit(CommandedId))
					{
						After->Budget.bPathBonusUsed = bBonusWasUsed;
					}
				}
			}
		}

		// ---- Protective Instinct counter: a basic attack without the damage bonus, if the attacker is in reach ----
		if (CounterId != INDEX_NONE && !State.bCombatOver)
		{
			const FSimUnit* Counter = State.FindUnit(CounterId);
			Attacker = State.FindUnit(AttackerId);
			if (Counter && Attacker && Counter->IsAlive() && Attacker->IsAlive()
				&& SimCombatMath::CanAttackFrom(State, SimCombatMath::GetAttackProfile(Content, *Counter, ESimLoadout::Melee), *Counter, Counter->Position, *Attacker))
			{
				FSimAttackMods CounterMods;
				CounterMods.bAddDamageBonus = false;
				CounterMods.Loadout = ESimLoadout::Melee;
				ResolveAttack(State, Content, CounterId, AttackerId, CounterMods, OutEvents);
			}
		}
		return Outcome;
	}

	int32 DealDamage(FSimState& State, int32 SourceId, int32 TargetId, int32 Raw, int32 Piercing, bool bDirect, bool bCrit, TArray<FSimEvent>& OutEvents,
		bool bIgnoreGuard)
	{
		State.LastOverkill = 0;
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target || !Target->IsAlive())
		{
			return 0;
		}
		// Overkill (Phase A): set last, so blows this one sets off (a burst, a bloom) don't overwrite it.
		int32 Overkill = 0;
		ON_SCOPE_EXIT
		{
			State.LastOverkill = Overkill;
		};
		// Brain Rot (Enchanter): a unit with a weakening Atrophy deals less damage.
		if (const FSimUnit* Source = State.FindUnit(SourceId))
		{
			const FSimStatusInstance* Rot = Source->FindStatus(ESimStatus::Atrophy);
			if (Rot && Rot->bWeakens && Raw > 0)
			{
				Raw = FMath::Max(1, Raw * (100 - SimFormulas::BrainRotPercent) / 100);
			}
		}
		// Ignore Guard (Magic Missile's Rare): the Guard sits this blow out and comes back after it.
		const int32 GuardSetAside = bIgnoreGuard && !bDirect ? Target->Guard : 0;
		Target->Guard -= GuardSetAside;
		ON_SCOPE_EXIT
		{
			if (GuardSetAside > 0)
			{
				if (FSimUnit* Back = State.FindUnit(TargetId))
				{
					if (Back->IsAlive())
					{
						Back->Guard += GuardSetAside;
					}
				}
			}
		};

		// Aegis of Fate: the next blow that would hurt it is cancelled outright.
		if (!bDirect && Raw > 0 && Target->HasStatus(ESimStatus::Aegis))
		{
			RemoveStatus(State, TargetId, ESimStatus::Aegis, OutEvents);
			FSimEvent Cancelled = MakeEvent(State, ESimEventType::PathTriggered, TargetId, SourceId);
			Cancelled.Name = FName(TEXT("Aegis"));
			Cancelled.Value = Raw;
			OutEvents.Add(Cancelled);
			return 0;
		}

		// Foretell (Oracle): a banked heal fires right before a blow that would drop the ally, without the reaction.
		{
			const int32 Incoming = bDirect ? FMath::Max(0, Raw)
				: FMath::Max(0, SimFormulas::MitigatedDamage(Raw, Target->GetArmor(), Piercing) - Target->Guard);
			if (Incoming >= Target->HP && Target->bHero && !Target->bIllusion)
			{
				TryForetell(State, TargetId, OutEvents);
				Target = State.FindUnit(TargetId);
			}
		}

		FSimDamageResult Damage;
		int32 ArmorApplied = 0;
		if (bDirect)
		{
			Damage.Dealt = FMath::Max(0, Raw);
			Damage.HPLost = FMath::Min(Target->HP, Damage.Dealt);
			Target->HP -= Damage.HPLost;
			Damage.bDowned = !Target->IsAlive();
		}
		else
		{
			ArmorApplied = FMath::Max(0, Target->GetArmor() - Piercing);
			Damage = SimCombatMath::ApplyDamage(*Target, SimFormulas::MitigatedDamage(Raw, Target->GetArmor(), Piercing));
		}
		// Decoy Double: the first blow that would destroy it leaves it standing on 1 HP.
		const bool bDecoyHolds = Damage.bDowned && Target->bIllusion && !Target->bIllusionHeldOn;
		if (bDecoyHolds)
		{
			Target->bIllusionHeldOn = true;
			Target->HP = 1;
			Damage.HPLost = FMath::Max(0, Damage.HPLost - 1);
			Damage.bDowned = false;
		}

		Overkill = Damage.bDowned ? FMath::Max(0, Damage.Dealt - Damage.AbsorbedByGuard - Damage.HPLost) : 0;
		FSimEvent Event = MakeEvent(State, ESimEventType::Damaged, SourceId, TargetId);
		Event.Value = Damage.HPLost;
		Event.Total = Raw;
		Event.Against = ArmorApplied;
		Event.Absorbed = Damage.AbsorbedByGuard;
		Event.bCrit = bCrit;
		OutEvents.Add(Event);
		if (bDecoyHolds)
		{
			FSimEvent Held = MakeEvent(State, ESimEventType::PathTriggered, TargetId, SourceId);
			Held.Name = FName(TEXT("DecoyHolds"));
			OutEvents.Add(Held);
		}

		const int32 Landed = Damage.HPLost + Damage.AbsorbedByGuard;
		const ESimTeam TargetTeam = Target->Team;
		const bool bStruckIllusion = Target->bIllusion;
		const FSimPos TargetTile = Target->Position;
		const double TargetRadius = Target->Radius;
		// Mind Shield's Rare: a blow its Guard soaked lashes back at an enemy attacker.
		int32 ReflectDamage = 0;
		if (const FSimStatusInstance* Reflect = Target->FindStatus(ESimStatus::Reflecting))
		{
			const FSimUnit* Attacker = State.FindUnit(SourceId);
			if (!bDirect && Damage.AbsorbedByGuard > 0 && Attacker && Attacker->IsAlive() && Attacker->Team != TargetTeam)
			{
				ReflectDamage = FMath::Max(1, Reflect->Magnitude);
			}
		}
		// Volatile (Pyre): it bursts as it drops.
		int32 VolatileBurst = 0;
		int32 VolatileSource = SourceId;
		// Mental Atrophy's Rare: the rot leaps on when its host drops.
		TOptional<FSimStatusInstance> SpreadingRot;
		// Venom Bloom (Poisoned Blade's Legendary): a spreading poison bursts onto every friend of the host nearby.
		TOptional<FSimStatusInstance> BloomingPoison;
		if (Damage.bDowned)
		{
			if (const FSimStatusInstance* Volatile = Target->FindStatus(ESimStatus::Volatile))
			{
				VolatileBurst = FMath::Max(1, Volatile->Magnitude);
				VolatileSource = Volatile->SourceId != INDEX_NONE ? Volatile->SourceId : SourceId;
			}
			if (const FSimStatusInstance* Rot = Target->FindStatus(ESimStatus::Atrophy))
			{
				if (Rot->bSpreads)
				{
					SpreadingRot = *Rot;
				}
			}
			if (const FSimStatusInstance* Venom = Target->FindStatus(ESimStatus::Poisoned))
			{
				if (Venom->bSpreads)
				{
					BloomingPoison = *Venom;
				}
			}
			Target->Statuses.Reset();
			Target->Guard = 0;
			Target->GuardCap = 0;
			Target->DownedRound = State.Round;
			OutEvents.Add(MakeEvent(State, ESimEventType::UnitDowned, SourceId, TargetId));
			if (VolatileBurst > 0)
			{
				FSimTrace Blast;
				Blast.Kind = ESimTraceKind::Burst;
				Blast.From = Blast.To = TargetTile;
				Blast.Metres = SimFormulas::VolatileRadius + TargetRadius;
				Blast.UnitId = TargetId;
				OutEvents.Add(Blast.ToEvent(State.Round, VolatileSource, FName(TEXT("Volatile"))));
				TArray<int32> Caught;
				for (const FSimUnit& Unit : State.Units)
				{
					if (Unit.Id != TargetId && Unit.IsAlive()
						&& SimGeo::Within(SimGeo::Gap(TargetTile, TargetRadius, Unit.Position, Unit.Radius), SimFormulas::VolatileRadius))
					{
						Caught.Add(Unit.Id);
					}
				}
				for (const int32 CaughtId : Caught)
				{
					if (const FSimUnit* Near = State.FindUnit(CaughtId))
					{
						DealDamage(State, VolatileSource, CaughtId, SimCombatMath::TypedDamage(*Near, ESimDamageKind::Fire, VolatileBurst), 0, false, false, OutEvents);
					}
				}
				Target = State.FindUnit(TargetId);
			}
			if (BloomingPoison.IsSet())
			{
				const FSimStatusInstance Venom = BloomingPoison.GetValue();
				FSimTrace Bloom;
				Bloom.Kind = ESimTraceKind::Burst;
				Bloom.From = Bloom.To = TargetTile;
				Bloom.Metres = SimFormulas::AtrophySpreadRadius + TargetRadius;
				Bloom.UnitId = TargetId;
				OutEvents.Add(Bloom.ToEvent(State.Round, Venom.SourceId, FName(TEXT("VenomBloom"))));
				TArray<int32> Caught;
				for (const FSimUnit& Unit : State.Units)
				{
					if (Unit.Id != TargetId && Unit.IsAlive() && Unit.Team == TargetTeam && !Unit.bIllusion
						&& SimGeo::Within(SimGeo::Gap(TargetTile, TargetRadius, Unit.Position, Unit.Radius), SimFormulas::AtrophySpreadRadius))
					{
						Caught.Add(Unit.Id);
					}
				}
				for (const int32 CaughtId : Caught)
				{
					ApplyStatus(State, CaughtId, ESimStatus::Poisoned, FMath::Max(2, Venom.Duration), Venom.SourceId, Venom.Magnitude, OutEvents);
				}
				Target = State.FindUnit(TargetId);
			}
			if (SpreadingRot.IsSet())
			{
				// The nearest of the host's own side within reach catches it, with the turns it had left.
				int32 NextHost = INDEX_NONE;
				double NearestGap = 0.0;
				for (const FSimUnit& Unit : State.Units)
				{
					if (Unit.Id == TargetId || !Unit.IsAlive() || Unit.Team != TargetTeam || Unit.bIllusion)
					{
						continue;
					}
					const double Gap = SimGeo::Gap(TargetTile, TargetRadius, Unit.Position, Unit.Radius);
					if (SimGeo::Within(Gap, SimFormulas::AtrophySpreadRadius) && (NextHost == INDEX_NONE || Gap < NearestGap))
					{
						NextHost = Unit.Id;
						NearestGap = Gap;
					}
				}
				if (NextHost != INDEX_NONE)
				{
					const FSimStatusInstance& Rot = SpreadingRot.GetValue();
					FSimTrace Leap;
					Leap.Kind = ESimTraceKind::Arc;
					Leap.From = TargetTile;
					Leap.To = State.FindUnit(NextHost)->Position;
					Leap.UnitId = NextHost;
					OutEvents.Add(Leap.ToEvent(State.Round, Rot.SourceId, FName(TEXT("AtrophySpread"))));
					ApplyStatus(State, NextHost, ESimStatus::Atrophy, FMath::Max(1, Rot.Duration), Rot.SourceId, Rot.Magnitude, OutEvents);
					if (FSimUnit* Host = State.FindUnit(NextHost))
					{
						if (FSimStatusInstance* Caught = Host->Statuses.FindByPredicate([](const FSimStatusInstance& Instance) { return Instance.Status == ESimStatus::Atrophy; }))
						{
							Caught->bSpreads |= Rot.bSpreads;
							Caught->bWeakens |= Rot.bWeakens;
						}
					}
				}
				Target = State.FindUnit(TargetId);
			}
		}
		else
		{
			// Any damage wakes a sleeper.
			if (Landed > 0 && Target->HasStatus(ESimStatus::Asleep))
			{
				RemoveStatus(State, TargetId, ESimStatus::Asleep, OutEvents);
				Target = State.FindUnit(TargetId);
			}
			if (Landed > 0 && Target->ResourceOnDamaged > 0)
			{
				ChangeResource(State, TargetId, Target->ResourceOnDamaged, OutEvents);
			}
		}

		// Faith: a Cleric gains when it or an ally within range takes damage, a few times a round (not for an illusion).
		if (Landed > 0 && !bStruckIllusion)
		{
			for (FSimUnit& Witness : State.Units)
			{
				if (Witness.ResourceOnAllyDamaged > 0 && Witness.IsAlive() && Witness.Team == TargetTeam
					&& Witness.AllyDamageGainsThisRound < SimFormulas::FaithAllyDamagedPerRound
					&& SimGeo::Within(SimGeo::Gap(Witness.Position, Witness.Radius, TargetTile, TargetRadius), SimFormulas::FaithAllyRange))
				{
					++Witness.AllyDamageGainsThisRound;
					ChangeResource(State, Witness.Id, Witness.ResourceOnAllyDamaged, OutEvents);
				}
			}
		}
		// Mind Shield's Rare: the lash back, after the blow (direct, so it never bounces again).
		if (ReflectDamage > 0 && !State.bCombatOver)
		{
			if (const FSimUnit* Attacker = State.FindUnit(SourceId))
			{
				FSimEvent Lash = MakeEvent(State, ESimEventType::PathTriggered, TargetId, SourceId);
				Lash.Name = FName(TEXT("MindShieldReflect"));
				Lash.Value = ReflectDamage;
				OutEvents.Add(Lash);
				DealDamage(State, TargetId, SourceId, SimCombatMath::TypedDamage(*Attacker, ESimDamageKind::Psychic, ReflectDamage), 0, true, false, OutEvents);
				CheckCombatOver(State, OutEvents);
			}
		}
		return Landed;
	}

	bool CanRedeem(const FSimState& State, const FSimUnit& Healer, const FSimUnit& Target)
	{
		return Healer.Path == ESimPath::Redemption && Healer.IsAlive() && !Target.IsAlive() && Target.bHero && !Target.bIllusion
			&& Target.Team == Healer.Team && Target.DownedRound > 0 && Target.DownedRound >= State.Round - 1;
	}

	bool TryForetell(FSimState& State, int32 TargetId, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target || !Target->IsAlive())
		{
			return false;
		}
		for (FSimUnit& Oracle : State.Units)
		{
			if (Oracle.Foretold.Num() == 0 || !Oracle.IsAlive() || Oracle.Team != Target->Team)
			{
				continue;
			}
			const double Gap = SimGeo::Gap(Oracle, *Target);
			const int32 Pick = Oracle.Foretold.IndexOfByPredicate([Gap](const FSimForetoldHeal& Heal) { return SimGeo::Within(Gap, Heal.Range); });
			if (Pick == INDEX_NONE)
			{
				continue;
			}
			const FSimForetoldHeal Banked = Oracle.Foretold[Pick];
			Oracle.Foretold.RemoveAt(Pick);
			const int32 OracleId = Oracle.Id;
			// The heal (its range rolled SimFormulas::ForetellDiceRolls times), then the Luck modifier: foresight finds the moment.
			double Rolled = 0.0;
			for (int32 Roll = 0; Roll < FMath::Max(1, SimFormulas::ForetellDiceRolls); ++Roll)
			{
				Rolled += Banked.Value.Roll(State.CombatRng);
			}
			const int32 Amount = FMath::Max(1, SimRange::Whole(Rolled)
				+ (Banked.bAddModifier ? Oracle.Attributes.Modifier(Oracle.GoverningAttribute) : 0)
				+ Oracle.Attributes.Modifier(ESimAttribute::Luck));
			FSimEvent Fired = MakeEvent(State, ESimEventType::PathTriggered, OracleId, TargetId);
			Fired.Name = FName(TEXT("Foretell"));
			Fired.Value = Amount;
			OutEvents.Add(Fired);
			Heal(State, OracleId, TargetId, Amount, OutEvents);
			return true;
		}
		return false;
	}

	void Heal(FSimState& State, int32 SourceId, int32 TargetId, int32 Amount, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target || Amount <= 0)
		{
			return;
		}
		if (!Target->IsAlive())
		{
			// Redemption (Mender): a hero downed this round or last round comes back. If someone took its spot, it
			// gets up on the nearest free one, up to 3 m off.
			const FSimUnit* Healer = State.FindUnit(SourceId);
			if (!Healer || !CanRedeem(State, *Healer, *Target))
			{
				return;
			}
			FSimPos GetsUp;
			if (!SimPathfinding::NearestFreeSpot(State, *Target, Target->Position, SimGeo::Tiles(2), GetsUp))
			{
				return;
			}
			Target->Position = GetsUp;
			Target->DownedRound = 0;
			FSimEvent Redeemed = MakeEvent(State, ESimEventType::PathTriggered, SourceId, TargetId);
			Redeemed.Name = FName(SimEnums::ToString(ESimPath::Redemption));
			Redeemed.To = Target->Position;
			OutEvents.Add(Redeemed);
		}
		const int32 Restored = FMath::Min(Amount, Target->Stats.MaxHP - Target->HP);
		Target->HP += Restored;

		FSimEvent Event = MakeEvent(State, ESimEventType::Healed, SourceId, TargetId);
		Event.Value = Restored;
		OutEvents.Add(Event);
	}

	void GainGuard(FSimState& State, int32 UnitId, int32 Amount, TArray<FSimEvent>& OutEvents, int32 GiverId)
	{
		FSimUnit* Unit = State.FindUnit(UnitId);
		if (!Unit || !Unit->IsAlive() || Amount <= 0)
		{
			return;
		}
		// Stacking rule (class roles doc): Guard from any number of sources shares one cap, the largest single grant
		// the unit has had since its Guard last reset (the start of its turn, or going down). A bigger grant raises the
		// cap; smaller ones only top the Guard back up to it.
		const int32 Before = Unit->Guard;
		Unit->GuardCap = FMath::Max(Unit->GuardCap, Amount);
		Unit->Guard = FMath::Min(Unit->Guard + Amount, Unit->GuardCap);

		FSimEvent Event = MakeEvent(State, ESimEventType::GuardGained, UnitId, GiverId);
		Event.Value = Unit->Guard - Before;
		OutEvents.Add(Event);
	}

	void ApplyStatus(FSimState& State, int32 TargetId, ESimStatus Status, int32 Duration, int32 SourceId, int32 Magnitude, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target || !Target->IsAlive() || Status == ESimStatus::Count)
		{
			return;
		}

		// Thought Ward (Enchanter): the next hindering status an enemy puts on it slides off, and the ward is spent.
		if (Target->HasStatus(ESimStatus::Warded) && !RulesIsHelpfulStatus(Status))
		{
			const FSimUnit* Source = State.FindUnit(SourceId);
			if (Source && Source->Team != Target->Team)
			{
				RemoveStatus(State, TargetId, ESimStatus::Warded, OutEvents);
				FSimEvent Warded = MakeEvent(State, ESimEventType::PathTriggered, TargetId, SourceId);
				Warded.Name = FName(TEXT("ThoughtWard"));
				Warded.Status = Status;
				OutEvents.Add(Warded);
				return;
			}
		}

		// Charm: Bosses shrug it off, Elites 1 turn. Confusion: 1 turn at most on Elites and Bosses.
		if (Status == ESimStatus::Charmed && Target->Tier == ESimTier::Boss)
		{
			return;
		}
		if ((Status == ESimStatus::Charmed || Status == ESimStatus::Confused) && (Target->Tier == ESimTier::Elite || Target->Tier == ESimTier::Boss))
		{
			Duration = FMath::Min(Duration, 1);
		}

		// Sleep and polymorph: Bosses shrug them off, Elites for 1 turn at most.
		if (Status == ESimStatus::Asleep || Status == ESimStatus::Polymorphed)
		{
			if (Target->Tier == ESimTier::Boss && Status == ESimStatus::Asleep)
			{
				return;
			}
			if (Target->Tier == ESimTier::Elite)
			{
				Duration = FMath::Min(Duration, 1);
			}
			else if (Target->Tier == ESimTier::Boss)
			{
				Duration = FMath::Min(Duration, 2); // a Boss takes two turns a round: one round as a critter
			}
		}

		FSimStatusInstance* Existing = Target->Statuses.FindByPredicate([Status](const FSimStatusInstance& Instance) { return Instance.Status == Status; });
		if (Existing)
		{
			Existing->bTimed = false; // a fresh application lasts by its own rules; the kill re-hide re-times it
			// Stacking rule (class roles doc): one Taunt at a time. The newest replaces the old, source and duration.
			Existing->Duration = Status == ESimStatus::Taunted ? FMath::Max(1, Duration) : FMath::Max(Existing->Duration, Duration);
			Existing->SourceId = SourceId;
			// Phase A: a bleed and momentum build up with every fresh application; the rest keep the strongest.
			if (Status == ESimStatus::Bleeding)
			{
				Existing->Magnitude = FMath::Min(SimFormulas::BleedCap, Existing->Magnitude + FMath::Max(1, Magnitude));
			}
			else if (Status == ESimStatus::Momentum)
			{
				Existing->Magnitude = FMath::Min(SimFormulas::MomentumCap, Existing->Magnitude + FMath::Max(1, Magnitude));
			}
			else
			{
				Existing->Magnitude = FMath::Max(Existing->Magnitude, Magnitude);
			}
		}
		else
		{
			FSimStatusInstance Instance;
			Instance.Status = Status;
			Instance.Duration = FMath::Max(1, Duration);
			Instance.SourceId = SourceId;
			Instance.Magnitude = Status == ESimStatus::Bleeding ? FMath::Clamp(Magnitude, 1, SimFormulas::BleedCap)
				: (Status == ESimStatus::Momentum ? FMath::Clamp(Magnitude, 1, SimFormulas::MomentumCap) : Magnitude);
			Target->Statuses.Add(Instance);
		}

		// Rooted and Slowed bite immediately if applied during the unit's own turn.
		if (Status == ESimStatus::Rooted)
		{
			Target->Budget.MoveLeft = 0;
		}
		const bool bDrain = Status == ESimStatus::Sapped && Magnitude > 0;

		FSimEvent Event = MakeEvent(State, ESimEventType::StatusApplied, SourceId, TargetId);
		Event.Status = Status;
		Event.Value = Duration;
		OutEvents.Add(Event);

		// Sapped drains its magnitude at once.
		if (bDrain)
		{
			ChangeResource(State, TargetId, -Magnitude, OutEvents);
		}
	}

	void RemoveStatus(FSimState& State, int32 TargetId, ESimStatus Status, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target)
		{
			return;
		}
		const int32 Removed = Target->Statuses.RemoveAll([Status](const FSimStatusInstance& Instance) { return Instance.Status == Status; });
		if (Removed > 0)
		{
			FSimEvent Event = MakeEvent(State, ESimEventType::StatusExpired, INDEX_NONE, TargetId);
			Event.Status = Status;
			OutEvents.Add(Event);
		}
	}

	void TickStatuses(FSimState& State, int32 UnitId, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Unit = State.FindUnit(UnitId);
		if (!Unit)
		{
			return;
		}

		TArray<ESimStatus> Expired;
		for (FSimStatusInstance& Instance : Unit->Statuses)
		{
			// Hidden lasts until broken, not by turns, unless it is timed (the Assassin's re-hide after a kill).
			if (Instance.Status == ESimStatus::Hidden && !Instance.bTimed)
			{
				continue;
			}
			if (--Instance.Duration <= 0)
			{
				Expired.Add(Instance.Status);
			}
		}
		for (const ESimStatus Status : Expired)
		{
			RemoveStatus(State, UnitId, Status, OutEvents);
		}
	}

	void ResetDeck(FSimState& State, int32 UnitId)
	{
		FSimUnit* Unit = State.FindUnit(UnitId);
		if (!Unit)
		{
			return;
		}
		Unit->Hand.Reset();
		Unit->DiscardPile.Reset();
		Unit->DrawPile = Unit->Deck;

		// Fisher-Yates on the card stream.
		for (int32 Index = Unit->DrawPile.Num() - 1; Index > 0; --Index)
		{
			const int32 Swap = State.CardRng.RangeInclusive(0, Index);
			Unit->DrawPile.Swap(Index, Swap);
		}
	}

	void DrawCards(FSimState& State, int32 UnitId, int32 Count, TArray<FSimEvent>& OutEvents)
	{
		for (int32 Drawn = 0; Drawn < Count; ++Drawn)
		{
			FSimUnit* Unit = State.FindUnit(UnitId);
			if (!Unit || !Unit->IsAlive())
			{
				return;
			}

			if (Unit->DrawPile.Num() == 0)
			{
				if (Unit->DiscardPile.Num() == 0)
				{
					return;
				}
				Unit->DrawPile = MoveTemp(Unit->DiscardPile);
				Unit->DiscardPile.Reset();
				for (int32 Index = Unit->DrawPile.Num() - 1; Index > 0; --Index)
				{
					Unit->DrawPile.Swap(Index, State.CardRng.RangeInclusive(0, Index));
				}
			}

			const FName Card = Unit->DrawPile.Pop(EAllowShrinking::No);
			const bool bBurned = Unit->Hand.Num() >= State.MaxHandSize;
			if (bBurned)
			{
				Unit->DiscardPile.Add(Card);
			}
			else
			{
				Unit->Hand.Add(Card);
				Unit->FreshDraws.Add(Card);
			}

			FSimEvent Event = MakeEvent(State, bBurned ? ESimEventType::CardBurned : ESimEventType::CardDrawn, UnitId);
			Event.Name = Card;
			OutEvents.Add(Event);
		}
	}

	void ChangeResource(FSimState& State, int32 UnitId, int32 Delta, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Unit = State.FindUnit(UnitId);
		if (!Unit || Unit->Resource.IsNone() || Delta == 0)
		{
			return;
		}
		// Sapped: half of any gain, rounded down.
		if (Delta > 0 && Unit->HasStatus(ESimStatus::Sapped))
		{
			Delta /= 2;
			if (Delta == 0)
			{
				return;
			}
		}
		const int32 Before = Unit->ResourceCurrent;
		Unit->ResourceCurrent = FMath::Clamp(Unit->ResourceCurrent + Delta, 0, Unit->ResourceMax);
		if (Unit->ResourceCurrent == Before)
		{
			return;
		}

		FSimEvent Event = MakeEvent(State, ESimEventType::ResourceChanged, UnitId);
		Event.Name = Unit->Resource;
		Event.Value = Unit->ResourceCurrent - Before;
		Event.Total = Unit->ResourceCurrent;
		OutEvents.Add(Event);
	}

	void MoveAlongPath(FSimState& State, const FSimContent& Content, int32 MoverId, const TArray<FSimPos>& Path,
		bool bSpendMovement, bool bProvoke, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Start = State.FindUnit(MoverId);
		if (!Start)
		{
			return;
		}
		const FSimPos StartTile = Start->Position;
		double Walked = 0.0;

		// Short steps along each segment, each carrying its share of the segment's cost (the same total ValidatePath charged).
		TArray<FSimPos> Steps;
		TArray<double> StepCosts;
		{
			FSimPos From = Start->Position;
			for (const FSimPos& Waypoint : Path)
			{
				const int32 Count = SimGeo::SampleCount(From, Waypoint, MoveStep);
				const double Cost = SimPathfinding::StepCost(State, From, Waypoint);
				for (int32 Index = 1; Index <= Count; ++Index)
				{
					Steps.Add(SimGeo::Lerp(From, Waypoint, double(Index) / Count));
					StepCosts.Add(Cost / Count);
				}
				From = Waypoint;
			}
		}

		for (int32 StepIndex = 0; StepIndex < Steps.Num(); ++StepIndex)
		{
			const FSimPos Next = Steps[StepIndex];
			FSimUnit* Mover = State.FindUnit(MoverId);
			if (!Mover || !Mover->IsAlive() || State.bCombatOver)
			{
				break;
			}

			// ---- Window: leaving reach (opportunity attacks) ----
			if (bProvoke)
			{
				TArray<int32> Attackers;
				CollectOpportunityAttackers(State, Content, *Mover, Mover->Position, Next, Attackers);
				for (const int32 AttackerId : Attackers)
				{
					const FSimUnit* Attacker = State.FindUnit(AttackerId);
					Mover = State.FindUnit(MoverId);
					if (!Mover || !Mover->IsAlive())
					{
						break;
					}
					if (!Attacker || !Attacker->CanReact())
					{
						continue;
					}

					FSimDecision Decision;
					Decision.Window = ESimReactionWindow::LeavingReach;
					Decision.ReactorId = AttackerId;
					Decision.TriggerId = MoverId;
					Decision.Pos = Mover->Position;
					AddReactionOption(Decision.Options, ESimReaction::OpportunityAttack);

					const int32 Choice = AskReaction(State, Decision);
					if (State.bAwaitingDecision)
					{
						return;
					}
					if (Choice == INDEX_NONE)
					{
						continue;
					}

					SpendReaction(State, Content, AttackerId, Decision.Options[Choice], OutEvents);
					OutEvents.Add(MakeEvent(State, ESimEventType::OpportunityAttack, AttackerId, MoverId));
					ResolveAttack(State, Content, AttackerId, MoverId, FSimAttackMods(), OutEvents);
					if (State.bAwaitingDecision)
					{
						return;
					}
				}
			}

			Mover = State.FindUnit(MoverId);
			if (!Mover || !Mover->IsAlive() || State.bCombatOver)
			{
				break;
			}

			const FSimPos Previous = Mover->Position;
			if (bSpendMovement)
			{
				Mover->Budget.MoveLeft = FMath::Max(0.0, Mover->Budget.MoveLeft - StepCosts[StepIndex]);
			}
			Mover->Budget.bMovedThisTurn = true;
			Mover->Facing = SimCombatMath::StepToward(Previous, Next);
			Mover->Position = Next;
			Walked += SimGeo::Distance(Previous, Next);

			// ---- Hold the Line (Guardian): stepping into a holder's zone stops the move and provokes ----
			bool bHeld = false;
			for (int32 Index = 0; Index < State.Units.Num() && !bHeld; ++Index)
			{
				const FSimUnit& Holder = State.Units[Index];
				Mover = State.FindUnit(MoverId);
				if (!Mover || !Mover->IsAlive() || !Holder.IsAlive() || Holder.Team == Mover->Team || Holder.Team == ESimTeam::Neutral
					|| !Holder.HasStatus(ESimStatus::Holding))
				{
					continue;
				}
				double Zone = SimGeo::MeleeReach;
				bool bShove = false;
				for (const FSimStatusInstance& Hold : Holder.Statuses)
				{
					if (Hold.Status == ESimStatus::Holding)
					{
						Zone = FMath::Max(Zone, Hold.Magnitude >= 10 ? (Hold.Magnitude / 10) * 1.0 : SimGeo::MeleeReach);
						bShove |= Hold.Magnitude % 10 == 1;
					}
				}
				const bool bInNow = SimGeo::Within(SimGeo::Gap(Holder.Position, Holder.Radius, Mover->Position, Mover->Radius), Zone);
				const bool bInBefore = SimGeo::Within(SimGeo::Gap(Holder.Position, Holder.Radius, Previous, Mover->Radius), Zone);
				if (!bInNow || bInBefore)
				{
					continue;
				}
				bHeld = true;
				const int32 HolderId = Holder.Id;
				FSimEvent Stop = MakeEvent(State, ESimEventType::PathTriggered, HolderId, MoverId);
				Stop.Name = FName(TEXT("HoldTheLine"));
				OutEvents.Add(Stop);
				const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Holder, ESimLoadout::Melee);
				if (Holder.CanReact() && SimCombatMath::CanAttackFrom(State, Profile, Holder, Holder.Position, *Mover))
				{
					State.FindUnit(HolderId)->Budget.bReactionUsed = true;
					OutEvents.Add(MakeEvent(State, ESimEventType::OpportunityAttack, HolderId, MoverId));
					ResolveAttack(State, Content, HolderId, MoverId, FSimAttackMods(), OutEvents);
					if (State.bAwaitingDecision)
					{
						return;
					}
					const FSimUnit* Pushed = State.FindUnit(MoverId);
					const FSimUnit* From = State.FindUnit(HolderId);
					if (bShove && Pushed && Pushed->IsAlive() && From)
					{
						const double Apart = SimGeo::Distance(From->Position, Pushed->Position);
						if (Apart > SimGeo::Epsilon)
						{
							FSimPos Spot;
							const FSimPos Want = Pushed->Position + (Pushed->Position - From->Position) * (1.5 / Apart);
							if (SimPathfinding::NearestFreeSpot(State, *Pushed, Want, 0.5, Spot))
							{
								PlaceUnit(State, HolderId, MoverId, Spot, OutEvents);
							}
						}
					}
				}
			}
			if (bHeld)
			{
				break;
			}

			// ---- Window: entered range (Overwatch) ----
			for (int32 Index = 0; Index < State.Units.Num(); ++Index)
			{
				const FSimUnit& Watcher = State.Units[Index];
				Mover = State.FindUnit(MoverId);
				if (!Mover || !Mover->IsAlive())
				{
					break;
				}
				if (!Watcher.CanReact() || Watcher.Team == Mover->Team || Watcher.Team == ESimTeam::Neutral)
				{
					continue;
				}
				const FSimCardDef* Card = FindReactionCard(Content, Watcher, ESimReaction::Overwatch);
				// Watchful (Phase A, Snap Shot): a granted overwatch that needs no card and fires on its own.
				const bool bWatchful = !Card && Watcher.HasStatus(ESimStatus::Watchful);
				if (!Card && !bWatchful)
				{
					continue;
				}
				const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Watcher, ESimLoadout::Ranged);
				FSimUnit Before = *Mover;
				Before.Position = Previous;
				const bool bInRangeNow = SimCombatMath::CanAttackFrom(State, Profile, Watcher, Watcher.Position, *Mover);
				const bool bWasInRange = SimCombatMath::CanAttackFrom(State, Profile, Watcher, Watcher.Position, Before);
				if (!Profile.bRanged || !bInRangeNow || bWasInRange)
				{
					continue;
				}

				const int32 WatcherId = Watcher.Id;
				if (bWatchful)
				{
					State.FindUnit(WatcherId)->Budget.bReactionUsed = true;
					FSimEvent Snap = MakeEvent(State, ESimEventType::PathTriggered, WatcherId, MoverId);
					Snap.Name = FName(TEXT("SnapShot"));
					OutEvents.Add(Snap);
					OutEvents.Add(MakeReactionEvent(State, ESimReaction::Overwatch, WatcherId, MoverId));
					FSimAttackMods SnapMods;
					SnapMods.Loadout = ESimLoadout::Ranged;
					ResolveAttack(State, Content, WatcherId, MoverId, SnapMods, OutEvents);
					if (State.bAwaitingDecision)
					{
						return;
					}
					continue;
				}
				FSimDecision Decision;
				Decision.Window = ESimReactionWindow::EnteredRange;
				Decision.ReactorId = WatcherId;
				Decision.TriggerId = MoverId;
				Decision.Pos = Next;
				AddReactionOption(Decision.Options, ESimReaction::Overwatch, Card->Id);

				const int32 Choice = AskReaction(State, Decision);
				if (State.bAwaitingDecision)
				{
					return;
				}
				if (Choice == INDEX_NONE)
				{
					continue;
				}

				SpendReaction(State, Content, WatcherId, Decision.Options[Choice], OutEvents);
				OutEvents.Add(MakeReactionEvent(State, ESimReaction::Overwatch, WatcherId, MoverId));
				ResolveAttack(State, Content, WatcherId, MoverId, RulesModsFromCard(Card), OutEvents);
				if (State.bAwaitingDecision)
				{
					return;
				}
			}
		}

		const FSimUnit* Mover = State.FindUnit(MoverId);
		FSimEvent Event = MakeEvent(State, ESimEventType::Moved, MoverId);
		Event.From = StartTile;
		Event.To = Mover ? Mover->Position : StartTile;
		Event.Metres = Walked;
		OutEvents.Add(Event);
	}

	void PlaceUnit(FSimState& State, int32 SourceId, int32 UnitId, const FSimPos& To, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Unit = State.FindUnit(UnitId);
		if (!Unit || Unit->Position == To)
		{
			return;
		}
		FSimEvent Event = MakeEvent(State, ESimEventType::ForcedMove, SourceId, UnitId);
		Event.From = Unit->Position;
		Event.To = To;
		Event.Metres = SimGeo::Distance(Unit->Position, To);
		Unit->Position = To;
		if (SourceId == UnitId)
		{
			Unit->Budget.bMovedThisTurn = true;
		}
		OutEvents.Add(Event);
	}

	bool BreakIntent(FSimState& State, int32 TargetId, int32 SourceId, TArray<FSimEvent>& OutEvents)
	{
		FSimIntent* Intent = State.FindIntent(TargetId);
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Intent || !Intent->IsPending() || !Target || !Target->IsAlive())
		{
			return false;
		}
		Intent->Outcome = ESimIntentOutcome::Abandoned;
		Intent->bBroken = true;
		FSimEvent Resolved = MakeEvent(State, ESimEventType::IntentResolved, TargetId, INDEX_NONE);
		Resolved.Name = Intent->CardId;
		Resolved.Value = static_cast<int32>(ESimIntentOutcome::Abandoned);
		OutEvents.Add(Resolved);
		// The planned card stays locked for the rest of the round (both of a boss's turns), and the unit is Dazzled
		// for each turn it has left this round, whatever it planned.
		if (!Intent->CardId.IsNone())
		{
			Target->LockedCardId = Intent->CardId;
			// A spoiled card counts as one taken from it (Rob Blind), for whoever broke the plan.
			FSimUnit* Spoiler = State.FindUnit(SourceId);
			if (Spoiler && Spoiler->Team != Target->Team)
			{
				++Spoiler->StealsThisFight;
			}
			Target = State.FindUnit(TargetId);
		}
		const int32 DazzleTurns = SimFormulas::SleightDazzleTurns + (Target->Tier == ESimTier::Boss ? 1 : 0);
		ApplyStatus(State, TargetId, ESimStatus::Dazzled, DazzleTurns, SourceId, 0, OutEvents);
		return true;
	}

	bool StealCard(FSimState& State, int32 ThiefId, int32 VictimId, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Victim = State.FindUnit(VictimId);
		if (!Victim || !Victim->IsAlive() || Victim->Hand.Num() == 0 || !State.FindUnit(ThiefId))
		{
			return false;
		}
		const int32 Index = State.CardRng.RangeInclusive(0, Victim->Hand.Num() - 1);
		const FName CardId = Victim->Hand[Index];
		Victim->Hand.RemoveAt(Index);
		Victim->FreshDraws.RemoveSingle(CardId);
		if (Victim->LockedCardId == CardId)
		{
			Victim->LockedCardId = NAME_None;
		}
		// Taking the card it meant to play breaks the plan (no lock needed: the card is gone).
		FSimIntent* Intent = State.FindIntent(VictimId);
		if (Intent && Intent->IsPending() && Intent->CardId == CardId)
		{
			Intent->Outcome = ESimIntentOutcome::Abandoned;
			Intent->bBroken = true;
			FSimEvent Resolved = MakeEvent(State, ESimEventType::IntentResolved, VictimId, INDEX_NONE);
			Resolved.Name = CardId;
			Resolved.Value = static_cast<int32>(ESimIntentOutcome::Abandoned);
			OutEvents.Add(Resolved);
		}

		FSimUnit* Thief = State.FindUnit(ThiefId);
		const bool bBurned = Thief->Hand.Num() >= State.MaxHandSize;
		++Thief->StealsThisFight;
		if (bBurned)
		{
			Victim = State.FindUnit(VictimId);
			Victim->DiscardPile.Add(CardId);
		}
		else
		{
			Thief->Hand.Add(CardId);
			Thief->StolenCards.Add(CardId);
		}
		FSimEvent Event = MakeEvent(State, bBurned ? ESimEventType::CardBurned : ESimEventType::CardDrawn, ThiefId, VictimId);
		Event.Name = CardId;
		Event.Value = 1; // stolen
		OutEvents.Add(Event);
		return true;
	}

	bool FindIllusionSpot(const FSimState& State, const FSimUnit& Owner, double Radius, FSimPos& OutTile, int32& OutEnemies)
	{
		// Sixteen spots round the owner a step (1.5 m) off, in a fixed order (from straight up the map, clockwise).
		TArray<FSimPos> Candidates;
		for (int32 Index = 0; Index < 16; ++Index)
		{
			const double Angle = -0.5 * UE_DOUBLE_PI + 2.0 * UE_DOUBLE_PI * Index / 16.0;
			Candidates.Add(Owner.Position + FSimPos(FMath::Cos(Angle), FMath::Sin(Angle)) * SimGeo::TileSize);
		}
		FSimUnit Probe = Owner;
		Probe.Id = INDEX_NONE;
		bool bFound = false;
		OutEnemies = -1;
		for (const FSimPos& Tile : Candidates)
		{
			if (!SimPathfinding::CanEndOn(State, Probe, Tile))
			{
				continue;
			}
			int32 Enemies = 0;
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.IsAlive() && Unit.Team != Owner.Team && Unit.Team != ESimTeam::Neutral
					&& SimGeo::Within(SimGeo::Gap(Unit.Position, Unit.Radius, Tile, Owner.Radius), Radius))
				{
					Enemies += Unit.Tier == ESimTier::Boss ? 2 : 1;
				}
			}
			// Most enemies in reach of its taunt; the first such spot on a tie (the order is fixed).
			if (Enemies > OutEnemies)
			{
				OutEnemies = Enemies;
				OutTile = Tile;
				bFound = true;
			}
		}
		return bFound;
	}

	void FadeIllusion(FSimState& State, int32 IllusionId, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Illusion = State.FindUnit(IllusionId);
		if (!Illusion || !Illusion->bIllusion || !Illusion->IsAlive())
		{
			return;
		}
		Illusion->HP = 0;
		Illusion->Statuses.Reset();
		FSimEvent Event = MakeEvent(State, ESimEventType::UnitSummoned, Illusion->IllusionOwnerId, IllusionId);
		Event.Value = 0;
		OutEvents.Add(Event);
	}

	int32 SummonIllusion(FSimState& State, int32 OwnerId, int32 HP, int32 Rounds, double Radius, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Owner = State.FindUnit(OwnerId);
		if (!Owner || !Owner->IsAlive())
		{
			return INDEX_NONE;
		}
		// One double at a time: a new one replaces the old.
		TArray<int32> Old;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.bIllusion && Unit.IllusionOwnerId == OwnerId && Unit.IsAlive() && Unit.SummonKind.IsNone())
			{
				Old.Add(Unit.Id);
			}
		}
		for (const int32 OldId : Old)
		{
			FadeIllusion(State, OldId, OutEvents);
		}
		Owner = State.FindUnit(OwnerId);
		FSimPos Tile;
		int32 Enemies = 0;
		if (!FindIllusionSpot(State, *Owner, Radius, Tile, Enemies))
		{
			return INDEX_NONE;
		}

		// A copy of the caster in looks and defenses, with nothing to do: no cards, reactions, actions or resource.
		FSimUnit Double = *Owner;
		Double.Name = Owner->Name + TEXT("'s double");
		Double.TemplateId = FName(TEXT("decoy_double"));
		Double.bHero = false;
		Double.bIllusion = true;
		Double.IllusionOwnerId = OwnerId;
		Double.IllusionRoundsLeft = FMath::Max(1, Rounds);
		Double.Position = Tile;
		Double.Stats.MaxHP = FMath::Max(1, HP);
		Double.HP = Double.Stats.MaxHP;
		Double.Stats.Evasion += SimFormulas::IllusionEvasionBonus;
		Double.Guard = 0;
		Double.BonusArmor = 0;
		Double.ShieldWard = 0;
		Double.Budget = FSimTurnBudget();
		Double.Deck.Reset();
		Double.DrawPile.Reset();
		Double.Hand.Reset();
		Double.DiscardPile.Reset();
		Double.Statuses.Reset();
		Double.Reactions.Reset();
		Double.BasicActions.Reset();
		Double.Path = ESimPath::None;
		Double.ResourceCurrent = 0;
		Double.ResourceMax = 0;
		Double.ResourceStart = 0;
		Double.ResourcePerTurn = 0;
		Double.ResourceOnMeleeHit = 0;
		Double.ResourceOnDamaged = 0;
		Double.ResourceOnAllyDamaged = 0;
		Double.ResourceOnSupport = 0;
		Double.FreshDraws.Reset();
		Double.Omens.Reset();
		Double.StolenCards.Reset();
		Double.StealsThisFight = 0;
		Double.LockedCardId = NAME_None;
		Double.bIllusionHeldOn = false;
		Double.TurnsTaken = 1;
		FString Error;
		const int32 DoubleId = State.AddUnit(Double, Error);
		if (DoubleId == INDEX_NONE)
		{
			return INDEX_NONE;
		}
		FSimEvent Event = MakeEvent(State, ESimEventType::UnitSummoned, OwnerId, DoubleId);
		Event.Value = 1;
		Event.To = Tile;
		OutEvents.Add(Event);

		// The taunt: every enemy within Radius must come at the double (a boss for both its turns).
		TArray<int32> Taunted;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.IsAlive() && Unit.Team != Double.Team && Unit.Team != ESimTeam::Neutral
				&& SimGeo::Within(SimGeo::Gap(Unit.Position, Unit.Radius, Tile, Double.Radius), Radius))
			{
				Taunted.Add(Unit.Id);
			}
		}
		for (const int32 EnemyId : Taunted)
		{
			const FSimUnit* Enemy = State.FindUnit(EnemyId);
			const int32 Turns = 1 + (Enemy && Enemy->Tier == ESimTier::Boss ? 1 : 0);
			ApplyStatus(State, EnemyId, ESimStatus::Taunted, Turns, DoubleId, 0, OutEvents);
		}
		return DoubleId;
	}

	void GainOmens(FSimState& State, int32 UnitId, int32 Count, TArray<FSimEvent>& OutEvents)
	{
		for (int32 Index = 0; Index < Count; ++Index)
		{
			FSimUnit* Unit = State.FindUnit(UnitId);
			if (!Unit || !Unit->IsAlive() || Unit->Omens.Num() >= SimFormulas::OmenMax)
			{
				return;
			}
			const int32 Omen = State.CombatRng.RollPercent();
			Unit->Omens.Add(Omen);
			FSimEvent Event = MakeEvent(State, ESimEventType::PathTriggered, UnitId, UnitId);
			Event.Name = FName(TEXT("Omen"));
			Event.Value = Omen;
			OutEvents.Add(Event);
		}
	}

	void CreateTerrain(FSimState& State, int32 SourceId, const FSimPos& Center, double Radius, ESimTerrain Type, int32 Duration, TArray<FSimEvent>& OutEvents)
	{
		// A true circle of the new ground, as a 16-sided shape tagged so it can go again when it runs out.
		double Size = Radius;
		if (Type == ESimTerrain::Wall || Type == ESimTerrain::LowWall)
		{
			// Never wall a unit in place: the pillar shrinks to the gap before the nearest body inside it.
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.IsAlive())
				{
					Size = FMath::Min(Size, SimGeo::Distance(Unit.Position, Center) - Unit.Radius - SimGeo::Epsilon);
				}
			}
		}
		constexpr double Smallest = 0.25;
		const bool bMakes = Type != ESimTerrain::Open && Size >= Smallest;
		if (bMakes)
		{
			constexpr int32 Sides = 16;
			TArray<FSimPos> Points;
			for (int32 Index = 0; Index < Sides; ++Index)
			{
				const double Angle = 2.0 * UE_DOUBLE_PI * Index / Sides;
				Points.Add(Center + FSimPos(FMath::Cos(Angle), FMath::Sin(Angle)) * Size);
			}
			const int32 Tag = State.NextTerrainTag++;
			if (Type == ESimTerrain::Difficult)
			{
				FSimPatch& Patch = State.Grid.Patches.AddDefaulted_GetRef();
				Patch.Points = MoveTemp(Points);
				Patch.Tag = Tag;
			}
			else
			{
				FSimSolid& Solid = State.Grid.Solids.AddDefaulted_GetRef();
				Solid.Points = MoveTemp(Points);
				Solid.bLow = Type == ESimTerrain::LowWall;
				Solid.Kind = FName(Solid.bLow ? TEXT("rubble") : TEXT("pillar"));
				Solid.Tag = Tag;
			}
			State.Grid.MarkGeometryChanged();
			FSimTerrainChange Change;
			Change.Tag = Tag;
			Change.Terrain = Type;
			Change.Center = Center;
			Change.Radius = Size;
			Change.ExpiresRound = State.Round + FMath::Max(1, Duration);
			State.TerrainChanges.Add(Change);
		}

		FSimEvent Event = MakeEvent(State, ESimEventType::TerrainChanged, SourceId);
		Event.To = Center;
		Event.Value = bMakes ? 1 : 0;
		Event.Metres = bMakes ? Size : 0.0;
		OutEvents.Add(Event);
	}

	void ExpireTerrain(FSimState& State, TArray<FSimEvent>& OutEvents)
	{
		int32 Restored = 0;
		for (int32 Index = State.TerrainChanges.Num() - 1; Index >= 0; --Index)
		{
			const FSimTerrainChange& Change = State.TerrainChanges[Index];
			if (Change.ExpiresRound <= State.Round)
			{
				State.Grid.RemoveTagged(Change.Tag);
				State.TerrainChanges.RemoveAt(Index);
				++Restored;
			}
		}
		if (Restored > 0)
		{
			FSimEvent Event = MakeEvent(State, ESimEventType::TerrainChanged);
			Event.Value = -Restored;
			OutEvents.Add(Event);
		}
	}

	// ---- Phase A mechanics (Sam, 2026-12-03) ----

	namespace
	{
		/** Whether a zone made by Team acts on Unit. */
		bool RulesZoneAffects(const FSimZone& Zone, const FSimUnit& Unit)
		{
			if (!Unit.IsAlive() || Unit.Id == Zone.AnchorId)
			{
				return false;
			}
			switch (Zone.Spec.Affects)
			{
			case ESimZoneAffects::Enemies: return Unit.Team != Zone.Team && Unit.Team != ESimTeam::Neutral;
			case ESimZoneAffects::Allies:  return Unit.Team == Zone.Team;
			default:                       return true;
			}
		}

		/** Where a zone stands now: on its anchor while it carries one. */
		FSimPos RulesZoneCenter(const FSimState& State, const FSimZone& Zone)
		{
			const FSimUnit* Anchor = Zone.AnchorId != INDEX_NONE ? State.FindUnit(Zone.AnchorId) : nullptr;
			return Anchor ? Anchor->Position : Zone.Center;
		}
	}

	int32 CreateZone(FSimState& State, int32 OwnerId, FName CardId, const FSimPos& Center, int32 AnchorId, const FSimZoneSpec& Spec,
		ESimDamageKind Kind, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Owner = State.FindUnit(OwnerId);
		if (!Owner || !Spec.IsSet())
		{
			return 0;
		}
		FSimZone Zone;
		Zone.Id = State.NextZoneId++;
		Zone.OwnerId = OwnerId;
		Zone.Team = Owner->Team;
		Zone.CardId = CardId;
		Zone.Center = Center;
		Zone.AnchorId = AnchorId;
		Zone.Spec = Spec;
		Zone.Kind = Kind;
		Zone.ExpiresRound = State.Round + Spec.Rounds;
		State.Zones.Add(Zone);

		FSimEvent Event = MakeEvent(State, ESimEventType::PathTriggered, OwnerId, AnchorId);
		Event.Name = FName(TEXT("ZoneCreated"));
		Event.To = Center;
		Event.Metres = Spec.Radius;
		Event.Value = Spec.Rounds;
		Event.Status = Spec.Status;
		OutEvents.Add(Event);

		if (Spec.Terrain != ESimTerrain::Open && AnchorId == INDEX_NONE)
		{
			CreateTerrain(State, OwnerId, Center, Spec.Radius, Spec.Terrain, Spec.Rounds, OutEvents);
		}
		return Zone.Id;
	}

	bool TickZonesOn(FSimState& State, int32 UnitId, TArray<FSimEvent>& OutEvents)
	{
		// By id, as zones can come and go while one acts (a unit that drops ends its anchor's zone later, at the round's start).
		TArray<int32> ZoneIds;
		for (const FSimZone& Zone : State.Zones)
		{
			ZoneIds.Add(Zone.Id);
		}
		for (const int32 ZoneId : ZoneIds)
		{
			const FSimZone* Found = State.Zones.FindByPredicate([ZoneId](const FSimZone& Each) { return Each.Id == ZoneId; });
			const FSimUnit* Unit = State.FindUnit(UnitId);
			if (!Unit || !Unit->IsAlive() || State.bCombatOver)
			{
				return false;
			}
			if (!Found || Found->Spec.bStrikeNearest || !RulesZoneAffects(*Found, *Unit)
				|| !SimGeo::Within(SimGeo::GapToPoint(*Unit, RulesZoneCenter(State, *Found)), Found->Spec.Radius))
			{
				continue;
			}
			const FSimZone Zone = *Found;
			if (Zone.Spec.Damage.IsPositive())
			{
				const int32 Raw = SimCombatMath::TypedDamage(*Unit, Zone.Kind, SimRange::Whole(Zone.Spec.Damage.Roll(State.CombatRng)));
				DealDamage(State, Zone.OwnerId, UnitId, Raw, 0, Zone.Spec.bDirect, false, OutEvents);
				Unit = State.FindUnit(UnitId);
				if (!Unit || !Unit->IsAlive())
				{
					return false;
				}
			}
			if (Zone.Spec.Heal.IsPositive())
			{
				Heal(State, Zone.OwnerId, UnitId, SimRange::Whole(Zone.Spec.Heal.Roll(State.CombatRng)), OutEvents);
			}
			if (Zone.Spec.Guard > 0)
			{
				GainGuard(State, UnitId, Zone.Spec.Guard, OutEvents, Zone.OwnerId);
			}
			if (Zone.Spec.Status != ESimStatus::Count)
			{
				ApplyStatus(State, UnitId, Zone.Spec.Status, Zone.Spec.StatusDuration, Zone.OwnerId, Zone.Spec.Magnitude, OutEvents);
			}
		}
		const FSimUnit* Unit = State.FindUnit(UnitId);
		return Unit && Unit->IsAlive();
	}

	void PulseZones(FSimState& State, const FSimContent& Content, TArray<FSimEvent>& OutEvents)
	{
		TArray<int32> ZoneIds;
		for (const FSimZone& Zone : State.Zones)
		{
			if (Zone.Spec.bStrikeNearest)
			{
				ZoneIds.Add(Zone.Id);
			}
		}
		for (const int32 ZoneId : ZoneIds)
		{
			if (State.bCombatOver)
			{
				return;
			}
			const FSimZone* Found = State.Zones.FindByPredicate([ZoneId](const FSimZone& Each) { return Each.Id == ZoneId; });
			if (!Found)
			{
				continue;
			}
			const FSimZone Zone = *Found;
			const FSimUnit* Anchor = Zone.AnchorId != INDEX_NONE ? State.FindUnit(Zone.AnchorId) : nullptr;
			if (Zone.AnchorId != INDEX_NONE && (!Anchor || !Anchor->IsAlive()))
			{
				continue;
			}
			const FSimPos From = RulesZoneCenter(State, Zone);
			// A healing pulse goes to the most wounded it reaches, a striking one to the nearest.
			const bool bHeals = Zone.Spec.Heal.IsPositive() && !Zone.Spec.Damage.IsPositive();
			const FSimUnit* Pick = nullptr;
			double Best = 0.0;
			for (const FSimUnit& Unit : State.Units)
			{
				const double Gap = SimGeo::GapToPoint(Unit, From);
				if (!RulesZoneAffects(Zone, Unit) || !SimGeo::Within(Gap, Zone.Spec.Radius) || (Unit.bIllusion && !Unit.SummonKind.IsNone()))
				{
					continue;
				}
				const double Score = bHeals ? static_cast<double>(Unit.Stats.MaxHP - Unit.HP) : -Gap;
				if (bHeals && Score <= 0.0)
				{
					continue;
				}
				if (!Pick || Score > Best)
				{
					Pick = &Unit;
					Best = Score;
				}
			}
			if (!Pick)
			{
				continue;
			}
			const int32 PickId = Pick->Id;
			const int32 SourceId = Zone.AnchorId != INDEX_NONE ? Zone.AnchorId : Zone.OwnerId;
			FSimTrace Trace;
			Trace.Kind = ESimTraceKind::Shot;
			Trace.From = From;
			Trace.To = Pick->Position;
			Trace.UnitId = PickId;
			Trace.Metres = SimGeo::Distance(From, Pick->Position);
			OutEvents.Add(Trace.ToEvent(State.Round, SourceId, Zone.CardId));
			if (Zone.Spec.Damage.IsPositive())
			{
				const int32 Raw = SimCombatMath::TypedDamage(*Pick, Zone.Kind, SimRange::Whole(Zone.Spec.Damage.Roll(State.CombatRng)));
				DealDamage(State, SourceId, PickId, Raw, 0, Zone.Spec.bDirect, false, OutEvents);
			}
			if (Zone.Spec.Heal.IsPositive())
			{
				Heal(State, Zone.OwnerId, PickId, SimRange::Whole(Zone.Spec.Heal.Roll(State.CombatRng)), OutEvents);
			}
			if (Zone.Spec.Guard > 0)
			{
				GainGuard(State, PickId, Zone.Spec.Guard, OutEvents, Zone.OwnerId);
			}
			if (Zone.Spec.Status != ESimStatus::Count)
			{
				ApplyStatus(State, PickId, Zone.Spec.Status, Zone.Spec.StatusDuration, Zone.OwnerId, Zone.Spec.Magnitude, OutEvents);
			}
			CheckCombatOver(State, OutEvents);
		}
	}

	void ExpireZones(FSimState& State, TArray<FSimEvent>& OutEvents)
	{
		for (int32 Index = State.Zones.Num() - 1; Index >= 0; --Index)
		{
			const FSimZone& Zone = State.Zones[Index];
			const FSimUnit* Anchor = Zone.AnchorId != INDEX_NONE ? State.FindUnit(Zone.AnchorId) : nullptr;
			if (Zone.ExpiresRound <= State.Round || (Zone.AnchorId != INDEX_NONE && (!Anchor || !Anchor->IsAlive())))
			{
				FSimEvent Event = MakeEvent(State, ESimEventType::PathTriggered, Zone.OwnerId, Zone.AnchorId);
				Event.Name = FName(TEXT("ZoneExpired"));
				Event.To = Zone.Center;
				Event.Value = Zone.Id;
				OutEvents.Add(Event);
				State.Zones.RemoveAt(Index);
			}
		}
	}

	int32 SummonBody(FSimState& State, int32 OwnerId, FName Kind, int32 HP, int32 Rounds, const FSimPos& Near, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Owner = State.FindUnit(OwnerId);
		if (!Owner || !Owner->IsAlive())
		{
			return INDEX_NONE;
		}
		// One of each kind per owner: a new one replaces the old.
		TArray<int32> Old;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.bIllusion && Unit.IllusionOwnerId == OwnerId && Unit.IsAlive() && Unit.SummonKind == Kind)
			{
				Old.Add(Unit.Id);
			}
		}
		for (const int32 OldId : Old)
		{
			FadeIllusion(State, OldId, OutEvents);
		}
		Owner = State.FindUnit(OwnerId);

		FSimUnit Body = *Owner;
		Body.Name = Owner->Name + TEXT("'s ") + Kind.ToString();
		Body.TemplateId = Kind;
		Body.SummonKind = Kind;
		Body.bHero = false;
		Body.bIllusion = true;
		Body.bIllusionHeldOn = true; // no decoy's last stand
		Body.IllusionOwnerId = OwnerId;
		Body.IllusionRoundsLeft = FMath::Max(1, Rounds);
		Body.Stats.MaxHP = FMath::Max(1, HP);
		Body.HP = Body.Stats.MaxHP;
		Body.Stats.Speed = 0.0;
		Body.Guard = 0;
		Body.BonusArmor = 0;
		Body.ShieldWard = 0;
		Body.Budget = FSimTurnBudget();
		Body.Deck.Reset();
		Body.DrawPile.Reset();
		Body.Hand.Reset();
		Body.DiscardPile.Reset();
		Body.Statuses.Reset();
		Body.Reactions.Reset();
		Body.BasicActions.Reset();
		Body.Echoes.Reset();
		Body.Path = ESimPath::None;
		Body.ResourceCurrent = 0;
		Body.ResourceMax = 0;
		Body.ResourceStart = 0;
		Body.ResourcePerTurn = 0;
		Body.ResourceOnMeleeHit = 0;
		Body.ResourceOnDamaged = 0;
		Body.ResourceOnAllyDamaged = 0;
		Body.ResourceOnSupport = 0;
		Body.FreshDraws.Reset();
		Body.Omens.Reset();
		Body.StolenCards.Reset();
		Body.StealsThisFight = 0;
		Body.LockedCardId = NAME_None;
		Body.TurnsTaken = 1;
		FSimPos Spot;
		if (!SimPathfinding::NearestFreeSpot(State, Body, Near, 4.0, Spot))
		{
			return INDEX_NONE;
		}
		Body.Position = Spot;
		FString Error;
		const int32 BodyId = State.AddUnit(Body, Error);
		if (BodyId == INDEX_NONE)
		{
			return INDEX_NONE;
		}
		FSimEvent Event = MakeEvent(State, ESimEventType::UnitSummoned, OwnerId, BodyId);
		Event.Value = 1;
		Event.To = Spot;
		Event.Name = Kind;
		OutEvents.Add(Event);
		return BodyId;
	}

	void CreateWall(FSimState& State, int32 SourceId, const FSimPos& From, const FSimPos& Center, double Length, bool bLow, int32 Rounds,
		TArray<FSimEvent>& OutEvents)
	{
		const double Apart = SimGeo::Distance(From, Center);
		const FSimPos Along = Apart > SimGeo::Epsilon ? (Center - From) * (1.0 / Apart) : FSimPos(1.0, 0.0);
		const FSimPos Across(-Along.Y, Along.X);
		const double Half = FMath::Max(0.5, Length) * 0.5;
		const FSimPos A = Center - Across * Half;
		constexpr double Step = 0.1;
		const int32 Samples = FMath::Max(2, FMath::CeilToInt32(2.0 * Half / Step) + 1);
		const double Keep = SimFormulas::CardWallThickness * 0.5 + SimFormulas::CardWallClearance;
		auto Clear = [&State, Keep](const FSimPos& Point)
		{
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.IsAlive() && SimGeo::Distance(Unit.Position, Point) < Unit.Radius + Keep)
				{
					return false;
				}
			}
			return true;
		};
		const int32 Tag = State.NextTerrainTag++;
		int32 Pieces = 0;
		int32 RunStart = INDEX_NONE;
		for (int32 Index = 0; Index <= Samples; ++Index)
		{
			const double T = FMath::Min(2.0 * Half, Index * Step);
			const bool bClear = Index < Samples && Clear(A + Across * T);
			if (bClear && RunStart == INDEX_NONE)
			{
				RunStart = Index;
			}
			else if (!bClear && RunStart != INDEX_NONE)
			{
				const double T0 = RunStart * Step;
				const double T1 = FMath::Min(2.0 * Half, (Index - 1) * Step);
				if (T1 - T0 >= SimFormulas::CardWallMinPiece)
				{
					FSimWall& Wall = State.Grid.Walls.AddDefaulted_GetRef();
					Wall.A = A + Across * T0;
					Wall.B = A + Across * T1;
					Wall.Thickness = SimFormulas::CardWallThickness;
					Wall.bLow = bLow;
					Wall.Tag = Tag;
					++Pieces;
				}
				RunStart = INDEX_NONE;
			}
		}
		if (Pieces > 0)
		{
			State.Grid.MarkGeometryChanged();
			FSimTerrainChange Change;
			Change.Tag = Tag;
			Change.Terrain = bLow ? ESimTerrain::LowWall : ESimTerrain::Wall;
			Change.Center = Center;
			Change.Radius = Half;
			Change.ExpiresRound = State.Round + FMath::Max(1, Rounds);
			State.TerrainChanges.Add(Change);
		}
		FSimEvent Event = MakeEvent(State, ESimEventType::TerrainChanged, SourceId);
		Event.To = Center;
		Event.Value = Pieces > 0 ? 1 : 0;
		Event.Metres = Pieces > 0 ? Half : 0.0;
		Event.Name = FName(TEXT("Wall"));
		OutEvents.Add(Event);
	}

	int32 Purge(FSimState& State, int32 SourceId, int32 TargetId, int32 Count, bool bGuard, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target || !Target->IsAlive())
		{
			return 0;
		}
		TArray<ESimStatus> Helpful;
		for (const FSimStatusInstance& Instance : Target->Statuses)
		{
			if (RulesIsHelpfulStatus(Instance.Status))
			{
				Helpful.AddUnique(Instance.Status);
			}
		}
		const int32 Removed = Count > 0 ? FMath::Min(Count, Helpful.Num()) : Helpful.Num();
		for (int32 Index = 0; Index < Removed; ++Index)
		{
			RemoveStatus(State, TargetId, Helpful[Index], OutEvents);
		}
		Target = State.FindUnit(TargetId);
		int32 Stripped = 0;
		if (bGuard && Target && Target->Guard > 0)
		{
			Stripped = Target->Guard;
			Target->Guard = 0;
		}
		if (Removed > 0 || Stripped > 0)
		{
			FSimEvent Event = MakeEvent(State, ESimEventType::PathTriggered, SourceId, TargetId);
			Event.Name = FName(TEXT("Purge"));
			Event.Value = Removed;
			Event.Total = Stripped;
			OutEvents.Add(Event);
		}
		return Removed;
	}

	bool Detonate(FSimState& State, int32 SourceId, int32 TargetId, ESimDamageKind Kind, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Target = State.FindUnit(TargetId);
		const FSimStatusInstance* Charge = Target ? Target->FindStatus(ESimStatus::Primed) : nullptr;
		if (!Charge)
		{
			return false;
		}
		const int32 Burst = FMath::Max(1, Charge->Magnitude);
		const ESimTeam Side = Target->Team;
		const FSimPos At = Target->Position;
		const double Radius = Target->Radius;
		RemoveStatus(State, TargetId, ESimStatus::Primed, OutEvents);
		FSimEvent Event = MakeEvent(State, ESimEventType::PathTriggered, SourceId, TargetId);
		Event.Name = FName(TEXT("Detonate"));
		Event.Value = Burst;
		Event.To = At;
		OutEvents.Add(Event);
		FSimTrace Blast;
		Blast.Kind = ESimTraceKind::Burst;
		Blast.From = Blast.To = At;
		Blast.Metres = SimFormulas::DetonateRadius + Radius;
		Blast.UnitId = TargetId;
		OutEvents.Add(Blast.ToEvent(State.Round, SourceId, FName(TEXT("Detonate"))));
		TArray<int32> Caught;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.IsAlive() && Unit.Team == Side && (Unit.Id == TargetId || SimGeo::Within(SimGeo::Gap(Unit.Position, Unit.Radius, At, Radius), SimFormulas::DetonateRadius)))
			{
				Caught.Add(Unit.Id);
			}
		}
		for (const int32 CaughtId : Caught)
		{
			const FSimUnit* Unit = State.FindUnit(CaughtId);
			if (Unit && Unit->IsAlive() && !State.bCombatOver)
			{
				DealDamage(State, SourceId, CaughtId, SimCombatMath::TypedDamage(*Unit, Kind, Burst), 0, false, false, OutEvents);
			}
		}
		return true;
	}

	void CarryOverkill(FSimState& State, int32 SourceId, int32 FallenId, int32 Excess, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Fallen = State.FindUnit(FallenId);
		if (!Fallen || Excess <= 0 || State.bCombatOver)
		{
			return;
		}
		const FSimUnit* Next = nullptr;
		double Nearest = 0.0;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.Id == FallenId || !Unit.IsAlive() || Unit.Team != Fallen->Team)
			{
				continue;
			}
			const double Gap = SimGeo::Gap(Unit, *Fallen);
			if (SimGeo::Within(Gap, SimFormulas::OverkillRange) && (!Next || Gap < Nearest))
			{
				Next = &Unit;
				Nearest = Gap;
			}
		}
		if (!Next)
		{
			return;
		}
		const int32 NextId = Next->Id;
		FSimTrace Carry;
		Carry.Kind = ESimTraceKind::Shot;
		Carry.From = Fallen->Position;
		Carry.To = Next->Position;
		Carry.UnitId = NextId;
		Carry.Metres = SimGeo::Distance(Fallen->Position, Next->Position);
		OutEvents.Add(Carry.ToEvent(State.Round, SourceId, FName(TEXT("Overkill"))));
		FSimEvent Event = MakeEvent(State, ESimEventType::PathTriggered, SourceId, NextId);
		Event.Name = FName(TEXT("Overkill"));
		Event.Value = Excess;
		OutEvents.Add(Event);
		DealDamage(State, SourceId, NextId, Excess, 0, true, false, OutEvents);
	}

	bool TryCounterspell(FSimState& State, int32 CasterId, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Caster = State.FindUnit(CasterId);
		if (!Caster)
		{
			return false;
		}
		for (FSimUnit& Unit : State.Units)
		{
			if (Unit.Team == Caster->Team || Unit.Team == ESimTeam::Neutral || !Unit.HasStatus(ESimStatus::Counterspelling) || !Unit.CanReact()
				|| !SimGeo::Within(SimGeo::Gap(Unit, *Caster), SimFormulas::CounterspellRange))
			{
				continue;
			}
			const int32 StopperId = Unit.Id;
			Unit.Budget.bReactionUsed = true;
			RemoveStatus(State, StopperId, ESimStatus::Counterspelling, OutEvents);
			FSimEvent Event = MakeEvent(State, ESimEventType::PathTriggered, StopperId, CasterId);
			Event.Name = FName(TEXT("Counterspell"));
			OutEvents.Add(Event);
			return true;
		}
		return false;
	}
}
