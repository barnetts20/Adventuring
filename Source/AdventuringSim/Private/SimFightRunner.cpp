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
			if (Unit.Team == ESimTeam::Party)
			{
				Total += FMath::Max(0, Unit.HP);
			}
		}
		return Total;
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

	TArray<FSimEvent> Events;
	SimCombat::StartCombat(State, Events);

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
		if (!SimCombat::ApplyCommand(State, Content, Command, Events, Error))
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

	if (Options.bKeepEvents)
	{
		Result.Events = MoveTemp(Events);
	}
	return Result;
}
