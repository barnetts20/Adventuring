// Adventuring - headless rules core.

#include "SimFightRunner.h"

#include "SimCombat.h"
#include "SimController.h"
#include "SimState.h"
#include "SimUnit.h"

namespace
{
	int32 SumPartyHP(const FSimState& State)
	{
		int32 Total = 0;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.Team == ESimTeam::Party && !Unit.bIllusion)
			{
				Total += FMath::Max(0, Unit.HP);
			}
		}
		return Total;
	}

	void TallyUnits(FSimFightResult& Result, const FSimState& State, const TArray<FSimEvent>& Events)
	{
		Result.UnitStats.Reset();
		TMap<int32, int32> IndexById;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.bIllusion)
			{
				continue; // Decoy Double: not a combatant in the stats (what it soaks shows as hits the party didn't take)
			}
			FSimUnitFightStats Stats;
			Stats.UnitId = Unit.Id;
			Stats.Name = Unit.Name;
			Stats.Team = Unit.Team;
			Stats.Path = Unit.Path;
			Stats.bAlive = Unit.IsAlive();
			IndexById.Add(Unit.Id, Result.UnitStats.Add(Stats));
		}
		auto Find = [&Result, &IndexById](int32 UnitId) -> FSimUnitFightStats*
		{
			const int32* Index = IndexById.Find(UnitId);
			return Index ? &Result.UnitStats[*Index] : nullptr;
		};

		for (int32 Index = 0; Index < Events.Num(); ++Index)
		{
			const FSimEvent& Event = Events[Index];
			FSimUnitFightStats* Source = Find(Event.SourceId);
			FSimUnitFightStats* Target = Find(Event.TargetId);
			const bool bOpposed = Source && Target && Source->Team != Target->Team;
			switch (Event.Type)
			{
			case ESimEventType::Damaged:
			{
				const int32 Landed = Event.Value + Event.Absorbed;
				if (bOpposed)
				{
					Source->DamageDealt += Landed;
				}
				if (Target)
				{
					Target->DamageTaken += Landed;
				}
				break;
			}
			case ESimEventType::UnitDowned:
				if (bOpposed)
				{
					++Source->Downs;
				}
				break;
			case ESimEventType::TurnStarted:
				if (Source)
				{
					++Source->Turns;
				}
				break;
			case ESimEventType::CardPlayed:
				if (Source)
				{
					++Source->CardsPlayed;
				}
				break;
			case ESimEventType::ReactionUsed:
			case ESimEventType::OpportunityAttack:
				if (Source)
				{
					++Source->ReactionsUsed;
					Source->WardingPrayers += Event.Type == ESimEventType::ReactionUsed && Event.Name == FName(SimEnums::ToString(ESimReaction::WardingPrayer)) ? 1 : 0;
				}
				break;
			case ESimEventType::DamagePrevented:
				if (Source)
				{
					Source->DamagePrevented += Event.Value;
					Source->BlowsTakenForAllies += Event.bHit ? 1 : 0;
				}
				break;
			case ESimEventType::Healed:
				if (Source && Target && Source->Team == Target->Team)
				{
					Source->HealingDone += Event.Value;
				}
				break;
			case ESimEventType::GuardGained:
				// SourceId is the guarded unit, TargetId the giver.
				if (Source && Target && Source->Team == Target->Team && Event.SourceId != Event.TargetId)
				{
					Target->GuardGiven += Event.Value;
				}
				break;
			case ESimEventType::PathTriggered:
				if (Source && Event.Name == FName(TEXT("Foretell")))
				{
					++Source->ForetellsFired;
					// Prevented: the blow it fired for didn't drop the ally (no down before the ally's next hit).
					bool bDowned = false;
					for (int32 Later = Index + 1; Later < Events.Num(); ++Later)
					{
						const FSimEvent& Next = Events[Later];
						if (Next.Type == ESimEventType::UnitDowned && Next.TargetId == Event.TargetId)
						{
							bDowned = true;
							break;
						}
						if (Next.Type == ESimEventType::Damaged && Next.TargetId == Event.TargetId)
						{
							bDowned = Later + 1 < Events.Num() && Events[Later + 1].Type == ESimEventType::UnitDowned && Events[Later + 1].TargetId == Event.TargetId;
							break;
						}
					}
					Source->DownsPrevented += bDowned ? 0 : 1;
				}
				else if (Source && Event.Name == FName(TEXT("Redemption")))
				{
					++Source->Redemptions;
				}
				else if (Source && Event.Name == FName(TEXT("DivineBoost")))
				{
					++Source->DivineBoosts;
				}
				break;
			case ESimEventType::TurnUnderControl:
				if (bOpposed)
				{
					++Source->ControlTurns;
				}
				break;
			default:
				break;
			}
		}
	}

	void Tally(FSimFightResult& Result, const FSimState& State, const TArray<FSimEvent>& Events)
	{
		TSet<int32> PartyTurnsWithCard; // key: round * 1000 + unit id
		for (const FSimEvent& Event : Events)
		{
			const FSimUnit* Source = State.FindUnit(Event.SourceId);
			const bool bParty = Source && Source->Team == ESimTeam::Party;
			switch (Event.Type)
			{
			case ESimEventType::AttackRolled:
				++Result.Attacks;
				Result.Hits += Event.bHit ? 1 : 0;
				Result.Crits += Event.bCrit ? 1 : 0;
				break;
			case ESimEventType::OpportunityAttack:
				++Result.OpportunityAttacks;
				++Result.ReactionsUsed;
				break;
			case ESimEventType::ReactionUsed:
				++Result.ReactionsUsed;
				break;
			case ESimEventType::IntentCommitted:
				++Result.IntentsCommitted;
				break;
			case ESimEventType::IntentResolved:
				switch (static_cast<ESimIntentOutcome>(Event.Value))
				{
				case ESimIntentOutcome::Kept:       ++Result.IntentsKept; break;
				case ESimIntentOutcome::Retargeted: ++Result.IntentsRetargeted; break;
				case ESimIntentOutcome::Fallback:   ++Result.IntentsFallback; break;
				case ESimIntentOutcome::Abandoned:  ++Result.IntentsAbandoned; break;
				default: break;
				}
				break;
			case ESimEventType::TurnStarted:
				Result.PartyTurns += bParty ? 1 : 0;
				break;
			case ESimEventType::CardPlayed:
				if (bParty)
				{
					++Result.PartyCardsPlayed;
					PartyTurnsWithCard.Add(Event.Round * 1000 + Event.SourceId);
				}
				else
				{
					++Result.EnemyCardsPlayed;
				}
				break;
			default:
				break;
			}
		}
		Result.PartyTurnsWithCard = PartyTurnsWithCard.Num();
	}
}

FSimFightResult FSimFightRunner::Run(FSimState& State, const FSimContent& Content, ISimController& PartyController,
	ISimController& EnemyController, const FOptions& Options)
{
	FSimFightResult Result;
	Result.PartyHPStart = SumPartyHP(State);
	Result.PartyPromptsByReaction.Init(0, SimReactionKinds);
	Result.PartyChosenByReaction.Init(0, SimReactionKinds);

	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Content, Events);

	// Per-unit extras the events don't carry: basic attacks and round-by-round snapshots.
	TMap<int32, int32> BasicAttacks;
	TMap<int32, TArray<int32>> ResourceByRound;
	TMap<int32, TArray<int32>> HandByRound;
	auto Snapshot = [&State, &ResourceByRound, &HandByRound]()
	{
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.IsAlive())
			{
				ResourceByRound.FindOrAdd(Unit.Id).Add(Unit.ResourceCurrent);
				HandByRound.FindOrAdd(Unit.Id).Add(Unit.Hand.Num());
			}
		}
	};
	Snapshot();

	TMap<int32, int32> CommandsThisTurn;
	int32 LastRound = State.Round;

	while (!SimCombat::IsOver(State))
	{
		if (State.Round > Options.MaxRounds)
		{
			Result.bTimedOut = true;
			break;
		}
		if (State.Round != LastRound)
		{
			CommandsThisTurn.Reset();
			LastRound = State.Round;
			Snapshot();
		}

		TArray<int32> Active;
		SimCombat::GetActiveUnits(State, Active);
		if (Active.Num() == 0)
		{
			// Shouldn't happen while combat is running; bail out rather than spin.
			Result.bTimedOut = true;
			break;
		}

		// Grouped turns: the sim acts for each member in initiative order. In co-op they act at the same time.
		const int32 UnitId = Active[0];
		const FSimUnit* Unit = State.FindUnit(UnitId);
		ISimController& Controller = (Unit && Unit->Team == ESimTeam::Party) ? PartyController : EnemyController;

		int32& Count = CommandsThisTurn.FindOrAdd(UnitId);
		FSimCommand Command = (++Count > Options.MaxCommandsPerTurn)
			? FSimCommand::MakeEndTurn(UnitId)
			: Controller.ChooseCommand(State, Content, UnitId);
		Command.ActorId = UnitId;

		FString Error;
		const int32 EventStart = Events.Num();

		// Decision stack: ask the reacting unit's controller, resubmit with the answer, repeat.
		ESimApplyResult Applied = ESimApplyResult::Rejected;
		for (int32 Answers = 0; Answers <= Options.MaxDecisionsPerCommand; ++Answers)
		{
			FSimDecision Decision;
			FSimState DecisionState;
			Applied = SimCombat::ApplyCommandEx(State, Content, Command, Events, Error, Decision, &DecisionState);
			if (Applied != ESimApplyResult::NeedsDecision)
			{
				break;
			}
			const FSimUnit* Reactor = DecisionState.FindUnit(Decision.ReactorId);
			const bool bPartyReactor = Reactor && Reactor->Team == ESimTeam::Party;
			(bPartyReactor ? Result.PartyReactionPrompts : Result.EnemyReactionPrompts) += 1;
			ISimController& Reacting = bPartyReactor ? PartyController : EnemyController;
			const int32 Answer = Reacting.ChooseReaction(DecisionState, Content, Decision);
			if (bPartyReactor)
			{
				// Count each reaction kind once per prompt, even when two cards offer the same one.
				TArray<int32, TInlineAllocator<4>> Offered;
				for (const FSimReactionOption& Option : Decision.Options)
				{
					Offered.AddUnique(static_cast<int32>(Option.Reaction));
				}
				for (const int32 Kind : Offered)
				{
					if (Result.PartyPromptsByReaction.IsValidIndex(Kind))
					{
						++Result.PartyPromptsByReaction[Kind];
					}
				}
				if (Decision.Options.IsValidIndex(Answer))
				{
					const int32 Kind = static_cast<int32>(Decision.Options[Answer].Reaction);
					if (Result.PartyChosenByReaction.IsValidIndex(Kind))
					{
						++Result.PartyChosenByReaction[Kind];
					}
				}
			}
			Command.ReactionAnswers.Add(Answer);
		}
		if (Applied == ESimApplyResult::NeedsDecision)
		{
			Error = TEXT("too many reaction decisions");
		}

		if (Applied == ESimApplyResult::Applied && Command.Type == ESimCommandType::Attack)
		{
			++BasicAttacks.FindOrAdd(UnitId);
		}
		if (Applied != ESimApplyResult::Applied)
		{
			++Result.RejectedCommands;
			if (Result.FirstRejection.IsEmpty())
			{
				Result.FirstRejection = FString::Printf(TEXT("%s: %s"), *Command.ToString(), *Error);
			}
			SimCombat::ApplyCommand(State, Content, FSimCommand::MakeEndTurn(UnitId), Events, Error);
		}
		++Result.Commands;

		// A unit's turn counter resets when its turn ends.
		for (int32 Index = EventStart; Index < Events.Num(); ++Index)
		{
			if (Events[Index].Type == ESimEventType::TurnEnded)
			{
				CommandsThisTurn.Remove(Events[Index].SourceId);
			}
		}
	}

	Result.Winner = State.Winner;
	Result.Rounds = State.Round;
	Result.PartyHPEnd = SumPartyHP(State);
	Result.PartyAlive = State.CountLiving(ESimTeam::Party);
	Result.EnemyAlive = State.CountLiving(ESimTeam::Enemy);
	Tally(Result, State, Events);
	TallyUnits(Result, State, Events);
	for (FSimUnitFightStats& Stats : Result.UnitStats)
	{
		Stats.BasicAttacks = BasicAttacks.FindRef(Stats.UnitId);
		if (const TArray<int32>* Resource = ResourceByRound.Find(Stats.UnitId))
		{
			Stats.ResourceByRound = *Resource;
		}
		if (const TArray<int32>* Hand = HandByRound.Find(Stats.UnitId))
		{
			Stats.HandByRound = *Hand;
		}
	}

	if (Options.bKeepEvents)
	{
		Result.Events = MoveTemp(Events);
	}
	return Result;
}
