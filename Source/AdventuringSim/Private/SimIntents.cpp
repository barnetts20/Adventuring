// Adventuring - headless rules core.

#include "SimIntents.h"

#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimRules.h"
#include "SimState.h"
#include "SimUnit.h"

namespace
{
	/** Living opponents it can see: a Hidden one only from next to it (tuning pass 12). */
	bool IntentPlanIsEnemy(const FSimUnit& Unit, const FSimUnit& Other)
	{
		return Other.IsAlive() && Other.Team != Unit.Team && Other.Team != ESimTeam::Neutral
			&& (!Other.HasStatus(ESimStatus::Hidden) || SimGeo::Adjacent(Unit, Other));
	}

	/** Movement the unit will have on its next turn. */
	double IntentPlanMovement(const FSimUnit& Unit)
	{
		if (Unit.HasStatus(ESimStatus::Rooted))
		{
			return 0;
		}
		return Unit.HasStatus(ESimStatus::Slowed) ? Unit.Stats.Speed / 2.0 : Unit.Stats.Speed;
	}

	/** Target preference on top of raw value: finish off the wounded. */
	double IntentPlanFocus(const FSimUnit& Target)
	{
		return Target.IsBloodied() ? 1.25 : 1.0;
	}

	void IntentResolve(FSimState& State, FSimIntent& Intent, ESimIntentOutcome Outcome, int32 ActualTargetId, TArray<FSimEvent>& OutEvents)
	{
		Intent.Outcome = Outcome;
		FSimEvent Event = SimRules::MakeEvent(State, ESimEventType::IntentResolved, Intent.UnitId, ActualTargetId);
		Event.Name = Intent.CardId;
		Event.Value = static_cast<int32>(Outcome);
		OutEvents.Add(Event);
	}

	void IntentCommit(FSimState& State, const FSimContent& Content, const FSimUnit& Unit, TArray<FSimEvent>& OutEvents)
	{
		FSimIntent Intent;
		if (!SimIntents::PlanIntent(State, Content, Unit, Intent))
		{
			return;
		}
		// Read the Field: a Warlord nearby sees the plan coming.
		for (const FSimUnit& Other : State.Units)
		{
			if (Other.IsAlive() && Other.Team != Unit.Team && Other.Path == ESimPath::BattleCommand
				&& SimGeo::Within(SimGeo::Gap(Other, Unit), SimFormulas::ReadTheFieldRange))
			{
				Intent.bRevealed = true;
				break;
			}
		}
		FSimEvent Event = SimRules::MakeEvent(State, ESimEventType::IntentCommitted, Unit.Id, Intent.TargetId);
		Event.Name = Intent.CardId;
		Event.Value = FMath::RoundToInt(Intent.Value);

		if (FSimIntent* Existing = State.FindIntent(Unit.Id))
		{
			*Existing = Intent;
		}
		else
		{
			State.Intents.Add(Intent);
		}
		OutEvents.Add(Event);
	}
}

namespace SimIntents
{
	bool IsIntentCard(const FSimCardDef& Card)
	{
		return Card.Slot == ESimCardSlot::Primary
			&& (Card.Target == ESimCardTarget::Enemy || Card.Target == ESimCardTarget::Self)
			&& !Card.HasEffect(ESimEffectType::Move);
	}

	bool PlanIntent(const FSimState& State, const FSimContent& Content, const FSimUnit& Unit, FSimIntent& OutIntent)
	{
		OutIntent = FSimIntent();
		OutIntent.UnitId = Unit.Id;
		OutIntent.Round = State.Round;
		if (!Unit.IsAlive())
		{
			return false;
		}

		// Plan as the unit will be at the start of its turn.
		FSimUnit Probe = Unit;
		Probe.Budget = FSimTurnBudget();
		Probe.Budget.MoveLeft = IntentPlanMovement(Unit);
		Probe.ResourceCurrent = FMath::Min(Unit.ResourceMax, Unit.ResourceCurrent + FMath::Max(0, Unit.ResourcePerTurn));

		const double Movement = Probe.Budget.MoveLeft;
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Unit);
		const FSimUnit* TauntSource = State.FindUnit(SimCombatMath::GetTauntSourceId(State, Unit));
		if (TauntSource && !TauntSource->IsAlive())
		{
			TauntSource = nullptr;
		}

		bool bFound = false;
		double BestValue = -1.0;
		auto Consider = [&](FName CardId, int32 TargetId, double Value)
		{
			if (SimCards::ValueBeats(Value, BestValue))
			{
				BestValue = Value;
				OutIntent.CardId = CardId;
				OutIntent.TargetId = TargetId;
				OutIntent.Value = static_cast<float>(Value);
				bFound = true;
			}
		};

		// The basic attack.
		if (Profile.IsValid())
		{
			for (const FSimUnit& Other : State.Units)
			{
				if (!IntentPlanIsEnemy(Unit, Other) || (TauntSource && TauntSource->Id != Other.Id))
				{
					continue;
				}
				const double Distance = SimGeo::Gap(Unit, Other) / SimGeo::TileSize;
				if (!SimGeo::Within(SimGeo::Gap(Unit, Other), Movement + Profile.Range))
				{
					continue;
				}
				// A hair of distance as a tie-breaker: prefer the target we don't have to walk to.
				Consider(NAME_None, Other.Id, SimCards::EstimateBasicAttack(State, Content, Probe, Other) * IntentPlanFocus(Other) - 0.01 * Distance);
			}
		}

		// Cards in hand.
		FString Ignored;
		for (const FName CardId : Unit.Hand)
		{
			const FSimCardDef* Card = Content.FindCard(CardId);
			if (!Card || !IsIntentCard(*Card) || !SimCards::CanPlayNow(State, Content, Probe, *Card, Ignored))
			{
				continue;
			}

			if (Card->Target == ESimCardTarget::Self)
			{
				FSimCardTargetOption Option;
				Option.TargetId = Unit.Id;
				Consider(CardId, INDEX_NONE, SimCards::EstimateValue(State, Content, Probe, *Card, Option));
				continue;
			}

			const double Reach = SimCards::GetReach(Content, Probe, *Card);
			for (const FSimUnit& Other : State.Units)
			{
				if (!IntentPlanIsEnemy(Unit, Other) || (Card->IsAttack() && TauntSource && TauntSource->Id != Other.Id))
				{
					continue;
				}
				const double Distance = SimGeo::Gap(Unit, Other) / SimGeo::TileSize;
				if (!SimGeo::Within(SimGeo::Gap(Unit, Other), Movement + Reach))
				{
					continue;
				}
				FSimCardTargetOption Option;
				Option.TargetId = Other.Id;
				Consider(CardId, Other.Id, SimCards::EstimateValue(State, Content, Probe, *Card, Option) * IntentPlanFocus(Other) - 0.01 * Distance);
			}
		}

		if (bFound)
		{
			return true;
		}

		// Nobody in reach this round: march on the nearest enemy (the taunter, if Taunted).
		const FSimUnit* Nearest = TauntSource;
		if (!Nearest)
		{
			double BestDistance = TNumericLimits<double>::Max();
			for (const FSimUnit& Other : State.Units)
			{
				const double Distance = SimGeo::Gap(Unit, Other);
				if (IntentPlanIsEnemy(Unit, Other) && Distance < BestDistance - SimGeo::Epsilon)
				{
					BestDistance = Distance;
					Nearest = &Other;
				}
			}
		}
		if (!Nearest || !Profile.IsValid())
		{
			return false;
		}
		OutIntent.CardId = NAME_None;
		OutIntent.TargetId = Nearest->Id;
		OutIntent.Value = 0.f;
		return true;
	}

	void CommitIntents(FSimState& State, const FSimContent& Content, TArray<FSimEvent>& OutEvents)
	{
		for (FSimIntent& Intent : State.Intents)
		{
			if (Intent.IsPending())
			{
				IntentResolve(State, Intent, ESimIntentOutcome::Abandoned, INDEX_NONE, OutEvents);
			}
		}
		State.Intents.Reset();

		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.Team == ESimTeam::Enemy && Unit.IsAlive())
			{
				IntentCommit(State, Content, Unit, OutEvents);
			}
		}
	}

	void OnTurnStarted(FSimState& State, const FSimContent& Content, int32 UnitId, TArray<FSimEvent>& OutEvents)
	{
		const FSimUnit* Unit = State.FindUnit(UnitId);
		const FSimIntent* Intent = State.FindIntent(UnitId);
		if (Unit && Unit->Team == ESimTeam::Enemy && Unit->IsAlive() && Intent && !Intent->IsPending() && !Intent->bBroken && Intent->Round == State.Round)
		{
			IntentCommit(State, Content, *Unit, OutEvents);
		}
	}

	void NoteCommand(FSimState& State, const FSimContent& Content, const FSimCommand& Command, bool bPrimaryUsedBefore,
		TArray<FSimEvent>& OutEvents)
	{
		FSimIntent* Intent = State.FindIntent(Command.ActorId);
		const FSimUnit* Actor = State.FindUnit(Command.ActorId);
		if (!Intent || !Intent->IsPending() || !Actor)
		{
			return;
		}

		const bool bUsedPrimary = !bPrimaryUsedBefore && Actor->Budget.bPrimaryUsed;
		const bool bIntendedAction =
			(Command.Type == ESimCommandType::Attack && Intent->IsBasicAttack())
			|| (Command.Type == ESimCommandType::PlayCard && !Intent->IsBasicAttack() && Command.CardId == Intent->CardId);

		if (bIntendedAction)
		{
			const bool bSameTarget = Intent->TargetId == INDEX_NONE || Intent->TargetId == Command.TargetId;
			IntentResolve(State, *Intent, bSameTarget ? ESimIntentOutcome::Kept : ESimIntentOutcome::Retargeted, Command.TargetId, OutEvents);
		}
		else if (bUsedPrimary)
		{
			IntentResolve(State, *Intent, ESimIntentOutcome::Fallback, Command.TargetId, OutEvents);
		}
	}

	void NoteTurnEnded(FSimState& State, int32 UnitId, TArray<FSimEvent>& OutEvents)
	{
		FSimIntent* Intent = State.FindIntent(UnitId);
		if (Intent && Intent->IsPending())
		{
			IntentResolve(State, *Intent, ESimIntentOutcome::Abandoned, INDEX_NONE, OutEvents);
		}
	}

	const TCHAR* ToString(ESimIntentOutcome Outcome)
	{
		switch (Outcome)
		{
		case ESimIntentOutcome::Pending:    return TEXT("Pending");
		case ESimIntentOutcome::Kept:       return TEXT("Kept");
		case ESimIntentOutcome::Retargeted: return TEXT("Retargeted");
		case ESimIntentOutcome::Fallback:   return TEXT("Fallback");
		case ESimIntentOutcome::Abandoned:  return TEXT("Abandoned");
		default:                            return TEXT("?");
		}
	}
}
