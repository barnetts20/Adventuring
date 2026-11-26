// Adventuring - headless rules core.

#include "SimRules.h"

#include "SimCardDefs.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimState.h"
#include "SimUnit.h"

namespace
{
	/** Enemies that lose reach on Mover when it steps From -> To and can still react. */
	void CollectOpportunityAttackers(const FSimState& State, const FSimContent& Content, const FSimUnit& Mover,
		const FIntPoint& From, const FIntPoint& To, TArray<int32>& OutAttackers)
	{
		OutAttackers.Reset();
		for (const FSimUnit& Other : State.Units)
		{
			if (!Other.CanReact() || Other.Team == Mover.Team || Other.Team == ESimTeam::Neutral)
			{
				continue;
			}
			const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Other);
			if (!Profile.IsValid() || Profile.bRanged)
			{
				continue;
			}
			const bool bWasInReach = FSimGrid::Distance(Other.Position, From) <= Profile.Range;
			const bool bStillInReach = FSimGrid::Distance(Other.Position, To) <= Profile.Range;
			if (bWasInReach && !bStillInReach)
			{
				OutAttackers.Add(Other.Id);
			}
		}
	}

	int32 RollAttackDamage(const FSimAttackProfile& Profile, const FSimAttackMods& Mods, bool bCrit, FSimRng& Rng)
	{
		const int32 Passes = bCrit ? 2 : 1;
		int32 Total = 0;
		for (int32 Pass = 0; Pass < Passes; ++Pass)
		{
			if (Mods.WeaponDice > 0 && Profile.Damage.Count > 0)
			{
				Total += Rng.RollDice(Profile.Damage.Count * Mods.WeaponDice, Profile.Damage.Sides);
			}
			if (Mods.ExtraDice.Count > 0)
			{
				Total += Rng.RollDice(Mods.ExtraDice.Count, Mods.ExtraDice.Sides);
			}
		}
		if (Mods.WeaponDice > 0)
		{
			Total += Profile.Damage.Bonus;
		}
		Total += Mods.ExtraDice.Bonus;
		if (Mods.bAddDamageBonus)
		{
			Total += Profile.DamageBonus;
		}
		if (Mods.bHalfDamage)
		{
			Total /= 2;
		}
		return FMath::Max(0, Total);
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
	 * to it, when the attacker was Hidden, or when the target hasn't taken a turn yet this fight.
	 */
	bool RulesHasOpening(const FSimState& State, const FSimUnit& Attacker, const FSimUnit& Target, bool bAttackerWasHidden)
	{
		if (bAttackerWasHidden || Target.TurnsTaken == 0)
		{
			return true;
		}
		for (const FSimUnit& Ally : State.Units)
		{
			if (Ally.Id != Attacker.Id && Ally.Team == Attacker.Team && Ally.IsAlive() && FSimGrid::Distance(Ally.Position, Target.Position) <= 1)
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
				Mods.WeaponDice = Effect.WeaponDice;
				Mods.ExtraDice = Effect.Dice;
				Mods.Accuracy = Effect.Accuracy;
				Mods.Piercing = Effect.Piercing;
				Mods.bAddDamageBonus = Effect.bAddModifier;
				Mods.bHalfDamage = Effect.bHalfDamage;
				break;
			}
		}
		return Mods;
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
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Attacker);
		int32 Accuracy = Profile.Accuracy + Mods.Accuracy;
		if (Profile.bRanged && SimCombatMath::IsEngaged(State, Attacker))
		{
			Accuracy -= SimFormulas::RangedWhileEngagedPenalty;
		}
		if (const FSimStatusInstance* Mark = Attacker.FindStatus(ESimStatus::Marked))
		{
			if (Mark->SourceId != Target.Id)
			{
				Accuracy -= SimFormulas::MarkedAccuracyPenalty;
			}
		}
		if (Attacker.HasStatus(ESimStatus::Hidden))
		{
			Accuracy += SimFormulas::HiddenAttackBonus;
		}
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

		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, *Attacker);
		const bool bMelee = !Profile.bRanged;

		// ---- Window: attack declared (Dodge) ----
		int32 EvasionBonus = 0;
		if (Target->CanReact() && Target->HasReaction(ESimReaction::Dodge))
		{
			FSimDecision Decision;
			Decision.Window = ESimReactionWindow::AttackDeclared;
			Decision.ReactorId = TargetId;
			Decision.TriggerId = AttackerId;
			Decision.TargetId = TargetId;
			Decision.bMeleeAttack = bMelee;
			AddReactionOption(Decision.Options, ESimReaction::Dodge);

			const int32 Choice = AskReaction(State, Decision);
			if (State.bAwaitingDecision)
			{
				return Outcome;
			}
			if (Choice != INDEX_NONE)
			{
				SpendReaction(State, Content, TargetId, Decision.Options[Choice], OutEvents);
				EvasionBonus += SimFormulas::DodgeEvasionBonus;
				FSimEvent Event = MakeReactionEvent(State, ESimReaction::Dodge, TargetId, AttackerId);
				Event.Value = SimFormulas::DodgeEvasionBonus;
				OutEvents.Add(Event);
			}
		}

		// ---- The roll ----
		Attacker = State.FindUnit(AttackerId);
		Target = State.FindUnit(TargetId);
		const bool bAttackerWasHidden = Attacker->HasStatus(ESimStatus::Hidden);
		const int32 Accuracy = AttackAccuracy(State, Content, *Attacker, *Target, Mods);
		const bool bCover = Profile.bRanged && SimCombatMath::HasCover(State.Grid, Attacker->Position, Target->Position);
		const int32 Evasion = Target->Stats.Evasion + EvasionBonus + (bCover ? SimFormulas::HalfCoverEvasionBonus : 0);

		const int32 Natural = State.CombatRng.RollDie(20);
		const FSimAttackRoll Roll = SimCombatMath::ResolveAttackRoll(Natural, Accuracy, Evasion, Profile.CritRangeMin);

		FSimEvent AttackEvent = MakeEvent(State, ESimEventType::AttackRolled, AttackerId, TargetId);
		AttackEvent.Roll = Roll.Natural;
		AttackEvent.Total = Roll.Total;
		AttackEvent.Against = Roll.Evasion;
		AttackEvent.bHit = Roll.bHit;
		AttackEvent.bCrit = Roll.bCrit;
		AttackEvent.bCover = bCover;
		OutEvents.Add(AttackEvent);

		Outcome.bRolled = true;
		Outcome.bHit = Roll.bHit;
		Outcome.bCrit = Roll.bCrit;
		Outcome.Natural = Roll.Natural;

		// Attacking gives away your position, hit or miss.
		if (Attacker->HasStatus(ESimStatus::Hidden))
		{
			RemoveStatus(State, AttackerId, ESimStatus::Hidden, OutEvents);
		}

		if (!Roll.bHit)
		{
			return Outcome;
		}

		// ---- Window: attack hit (Parry, Protective Instinct, Intercept) ----
		// The target is asked first, then its adjacent allies in unit order.
		TArray<int32> Reactors;
		Reactors.Add(TargetId);
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.Id != TargetId && Unit.Team == Target->Team && Unit.IsAlive() && FSimGrid::Distance(Unit.Position, Target->Position) <= 1)
			{
				Reactors.Add(Unit.Id);
			}
		}

		int32 DamageTargetId = TargetId;
		int32 Reduction = 0;
		bool bHalf = false;
		bool bRedirected = false;
		int32 CounterId = INDEX_NONE;
		/** Who gets the credit for damage stopped by Parry or Protective Instinct (metrics only). */
		int32 ProtectorId = INDEX_NONE;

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
			Decision.AttackTotal = Roll.Total;
			Decision.Natural = Roll.Natural;
			Decision.bMeleeAttack = bMelee;

			if (ReactorId == TargetId)
			{
				if (bMelee && Reactor->HasReaction(ESimReaction::Parry))
				{
					AddReactionOption(Decision.Options, ESimReaction::Parry);
				}
				if (Reactor->HasReaction(ESimReaction::ProtectiveInstinct))
				{
					AddReactionOption(Decision.Options, ESimReaction::ProtectiveInstinct);
				}
			}
			else if (!bRedirected)
			{
				if (Reactor->HasReaction(ESimReaction::ProtectiveInstinct))
				{
					AddReactionOption(Decision.Options, ESimReaction::ProtectiveInstinct);
				}
				if (const FSimCardDef* Card = FindReactionCard(Content, *Reactor, ESimReaction::Intercept))
				{
					AddReactionOption(Decision.Options, ESimReaction::Intercept, Card->Id);
				}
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

			case ESimReaction::Intercept:
				DamageTargetId = ReactorId;
				bRedirected = true;
				ProtectorId = ReactorId;
				OutEvents.Add(Event);
				ApplyStatus(State, AttackerId, ESimStatus::Taunted, 2, ReactorId, 0, OutEvents);
				break;

			case ESimReaction::ProtectiveInstinct:
			{
				// Roll to hit against the attack roll; beat it to take the blow at half damage and counter.
				const int32 PINatural = State.CombatRng.RollDie(20);
				const int32 PITotal = PINatural + Reactor->Stats.Accuracy;
				const bool bWon = PITotal > Roll.Total;
				Event.Roll = PINatural;
				Event.Total = PITotal;
				Event.Against = Roll.Total;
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

		// ---- Path bonus (Exploit Opening, Steady Aim): once per turn, +1[W] ----
		FSimAttackMods DamageMods = Mods;
		if (FSimUnit* PathUser = State.FindUnit(AttackerId))
		{
			const FSimUnit* Original = State.FindUnit(TargetId);
			bool bPathBonus = false;
			if (!PathUser->Budget.bPathBonusUsed && DamageMods.WeaponDice > 0 && Original)
			{
				if (PathUser->Path == ESimPath::ExploitOpening && bMelee)
				{
					bPathBonus = RulesHasOpening(State, *PathUser, *Original, bAttackerWasHidden);
				}
				else if (PathUser->Path == ESimPath::SteadyAim && !bMelee)
				{
					const int32 MyHeight = State.Grid.GetTile(PathUser->Position).Elevation;
					const int32 TheirHeight = State.Grid.GetTile(Original->Position).Elevation;
					bPathBonus = !PathUser->Budget.bMovedThisTurn || MyHeight > TheirHeight;
				}
			}
			if (bPathBonus)
			{
				PathUser->Budget.bPathBonusUsed = true;
				DamageMods.WeaponDice += 1;
				FSimEvent PathEvent = MakeEvent(State, ESimEventType::PathTriggered, AttackerId, TargetId);
				PathEvent.Name = FName(SimEnums::ToString(PathUser->Path));
				PathEvent.Value = 1;
				OutEvents.Add(PathEvent);
			}
		}

		// ---- Damage ----
		const int32 RawRolled = RollAttackDamage(Profile, DamageMods, Roll.bCrit, State.CombatRng);
		int32 Raw = RawRolled;
		if (bHalf)
		{
			Raw /= 2;
		}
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
		const int32 Landed = DealDamage(State, AttackerId, DamageTargetId, Raw, Profile.Piercing + Mods.Piercing, false, Roll.bCrit, OutEvents);

		// Fury: landing melee damage builds the attacker's resource.
		if (const FSimUnit* Striker = State.FindUnit(AttackerId))
		{
			if (bMelee && Landed > 0 && Striker->IsAlive() && Striker->ResourceOnMeleeHit > 0)
			{
				ChangeResource(State, AttackerId, Striker->ResourceOnMeleeHit, OutEvents);
			}
		}

		Victim = State.FindUnit(DamageTargetId);
		Outcome.HPLost = Victim ? HPBefore - Victim->HP : 0;
		Outcome.bDowned = Victim && !Victim->IsAlive();

		// ---- Protective Instinct counter: a basic attack without the damage bonus, if the attacker is in reach ----
		if (CounterId != INDEX_NONE && !State.bCombatOver)
		{
			const FSimUnit* Counter = State.FindUnit(CounterId);
			Attacker = State.FindUnit(AttackerId);
			if (Counter && Attacker && Counter->IsAlive() && Attacker->IsAlive()
				&& SimCombatMath::CanAttackFrom(State, SimCombatMath::GetAttackProfile(Content, *Counter), *Counter, Counter->Position, *Attacker))
			{
				FSimAttackMods CounterMods;
				CounterMods.bAddDamageBonus = false;
				ResolveAttack(State, Content, CounterId, AttackerId, CounterMods, OutEvents);
			}
		}
		return Outcome;
	}

	int32 DealDamage(FSimState& State, int32 SourceId, int32 TargetId, int32 Raw, int32 Piercing, bool bDirect, bool bCrit, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target || !Target->IsAlive())
		{
			return 0;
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
			ArmorApplied = FMath::Max(0, Target->Stats.Armor - Piercing);
			Damage = SimCombatMath::ApplyDamage(*Target, SimFormulas::MitigatedDamage(Raw, Target->Stats.Armor, Piercing));
		}

		FSimEvent Event = MakeEvent(State, ESimEventType::Damaged, SourceId, TargetId);
		Event.Value = Damage.HPLost;
		Event.Total = Raw;
		Event.Against = ArmorApplied;
		Event.Absorbed = Damage.AbsorbedByGuard;
		Event.bCrit = bCrit;
		OutEvents.Add(Event);

		const int32 Landed = Damage.HPLost + Damage.AbsorbedByGuard;
		if (Damage.bDowned)
		{
			Target->Statuses.Reset();
			Target->Guard = 0;
			OutEvents.Add(MakeEvent(State, ESimEventType::UnitDowned, SourceId, TargetId));
		}
		else if (Landed > 0 && Target->ResourceOnDamaged > 0)
		{
			ChangeResource(State, TargetId, Target->ResourceOnDamaged, OutEvents);
		}
		return Landed;
	}

	void Heal(FSimState& State, int32 SourceId, int32 TargetId, int32 Amount, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target || !Target->IsAlive() || Amount <= 0)
		{
			return;
		}
		const int32 Restored = FMath::Min(Amount, Target->Stats.MaxHP - Target->HP);
		Target->HP += Restored;

		FSimEvent Event = MakeEvent(State, ESimEventType::Healed, SourceId, TargetId);
		Event.Value = Restored;
		OutEvents.Add(Event);
	}

	void GainGuard(FSimState& State, int32 UnitId, int32 Amount, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Unit = State.FindUnit(UnitId);
		if (!Unit || !Unit->IsAlive() || Amount <= 0)
		{
			return;
		}
		Unit->Guard += Amount;

		FSimEvent Event = MakeEvent(State, ESimEventType::GuardGained, UnitId);
		Event.Value = Amount;
		OutEvents.Add(Event);
	}

	void ApplyStatus(FSimState& State, int32 TargetId, ESimStatus Status, int32 Duration, int32 SourceId, int32 Magnitude, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target || !Target->IsAlive() || Status == ESimStatus::Count)
		{
			return;
		}

		FSimStatusInstance* Existing = Target->Statuses.FindByPredicate([Status](const FSimStatusInstance& Instance) { return Instance.Status == Status; });
		if (Existing)
		{
			Existing->Duration = FMath::Max(Existing->Duration, Duration);
			Existing->SourceId = SourceId;
			Existing->Magnitude = FMath::Max(Existing->Magnitude, Magnitude);
		}
		else
		{
			FSimStatusInstance Instance;
			Instance.Status = Status;
			Instance.Duration = FMath::Max(1, Duration);
			Instance.SourceId = SourceId;
			Instance.Magnitude = Magnitude;
			Target->Statuses.Add(Instance);
		}

		// Rooted and Slowed bite immediately if applied during the unit's own turn.
		if (Status == ESimStatus::Rooted)
		{
			Target->Budget.MoveLeft = 0;
		}

		FSimEvent Event = MakeEvent(State, ESimEventType::StatusApplied, SourceId, TargetId);
		Event.Status = Status;
		Event.Value = Duration;
		OutEvents.Add(Event);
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
			// Hidden lasts until broken, not by turns.
			if (Instance.Status == ESimStatus::Hidden)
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

	void MoveAlongPath(FSimState& State, const FSimContent& Content, int32 MoverId, const TArray<FIntPoint>& Path,
		bool bSpendMovement, bool bProvoke, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Start = State.FindUnit(MoverId);
		if (!Start)
		{
			return;
		}
		const FIntPoint StartTile = Start->Position;
		int32 Steps = 0;

		for (const FIntPoint& Next : Path)
		{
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
					Decision.Tile = Mover->Position;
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

			const FIntPoint Previous = Mover->Position;
			if (bSpendMovement)
			{
				Mover->Budget.MoveLeft -= State.Grid.GetTile(Next).MoveCost();
			}
			Mover->Budget.bMovedThisTurn = true;
			Mover->Position = Next;
			++Steps;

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
				if (!Card)
				{
					continue;
				}
				const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Watcher);
				FSimUnit Before = *Mover;
				Before.Position = Previous;
				const bool bInRangeNow = SimCombatMath::CanAttackFrom(State, Profile, Watcher, Watcher.Position, *Mover);
				const bool bWasInRange = SimCombatMath::CanAttackFrom(State, Profile, Watcher, Watcher.Position, Before);
				if (!Profile.bRanged || !bInRangeNow || bWasInRange)
				{
					continue;
				}

				const int32 WatcherId = Watcher.Id;
				FSimDecision Decision;
				Decision.Window = ESimReactionWindow::EnteredRange;
				Decision.ReactorId = WatcherId;
				Decision.TriggerId = MoverId;
				Decision.Tile = Next;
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
		Event.Value = Steps;
		OutEvents.Add(Event);
	}

	void PlaceUnit(FSimState& State, int32 SourceId, int32 UnitId, const FIntPoint& To, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Unit = State.FindUnit(UnitId);
		if (!Unit || Unit->Position == To)
		{
			return;
		}
		FSimEvent Event = MakeEvent(State, ESimEventType::ForcedMove, SourceId, UnitId);
		Event.From = Unit->Position;
		Event.To = To;
		Event.Value = FSimGrid::Distance(Unit->Position, To);
		Unit->Position = To;
		if (SourceId == UnitId)
		{
			Unit->Budget.bMovedThisTurn = true;
		}
		OutEvents.Add(Event);
	}

	void CreateTerrain(FSimState& State, int32 SourceId, const FIntPoint& Center, int32 Radius, ESimTileType Type, int32 Duration, TArray<FSimEvent>& OutEvents)
	{
		int32 Changed = 0;
		for (int32 Y = Center.Y - Radius; Y <= Center.Y + Radius; ++Y)
		{
			for (int32 X = Center.X - Radius; X <= Center.X + Radius; ++X)
			{
				const FIntPoint Tile(X, Y);
				if (!State.Grid.IsInBounds(Tile) || State.Grid.GetTile(Tile).Type != ESimTileType::Open)
				{
					continue;
				}
				// Never wall a unit in place.
				if (Type != ESimTileType::Open && Type != ESimTileType::Difficult && State.IsOccupied(Tile))
				{
					continue;
				}
				FSimTerrainChange Change;
				Change.Tile = Tile;
				Change.Original = ESimTileType::Open;
				Change.ExpiresRound = State.Round + FMath::Max(1, Duration);
				State.TerrainChanges.Add(Change);
				State.Grid.GetTile(Tile).Type = Type;
				++Changed;
			}
		}

		FSimEvent Event = MakeEvent(State, ESimEventType::TerrainChanged, SourceId);
		Event.To = Center;
		Event.Value = Changed;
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
				State.Grid.GetTile(Change.Tile).Type = Change.Original;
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
}
