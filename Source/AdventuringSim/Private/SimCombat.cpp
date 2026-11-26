// Adventuring - headless rules core.

#include "SimCombat.h"

#include "SimCardDefs.h"
#include "SimCards.h"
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
	/**
	 * Start of a unit's turn: budget reset, resource regen, Guard drops, then
	 * Poisoned ticks and Stunned skips the turn. Returns false if the unit
	 * can't act this turn (down or stunned).
	 */
	bool BeginUnitTurn(FSimState& State, int32 UnitId, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Unit = State.FindUnit(UnitId);
		if (!Unit || !Unit->IsAlive())
		{
			return false;
		}

		const bool bReactionUsed = Unit->Budget.bReactionUsed;
		Unit->Budget = FSimTurnBudget();
		Unit->Budget.bReactionUsed = bReactionUsed; // reactions refresh per round, not per turn
		Unit->Budget.MoveLeft = Unit->Stats.Speed;
		if (Unit->HasStatus(ESimStatus::Slowed))
		{
			Unit->Budget.MoveLeft = Unit->Stats.Speed / 2;
		}
		if (Unit->HasStatus(ESimStatus::Rooted))
		{
			Unit->Budget.MoveLeft = 0;
		}
		Unit->Guard = 0; // Brace and similar Guard last until the start of your next turn

		OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::TurnStarted, UnitId));

		if (Unit->ResourcePerTurn > 0)
		{
			SimRules::ChangeResource(State, UnitId, Unit->ResourcePerTurn, OutEvents);
		}

		Unit = State.FindUnit(UnitId);
		if (const FSimStatusInstance* Poison = Unit->FindStatus(ESimStatus::Poisoned))
		{
			const int32 Damage = Poison->Magnitude > 0 ? Poison->Magnitude : SimFormulas::DefaultPoisonDamage;
			SimRules::DealDamage(State, Poison->SourceId, UnitId, Damage, 0, true, false, OutEvents);
			Unit = State.FindUnit(UnitId);
			if (!Unit || !Unit->IsAlive())
			{
				return false;
			}
		}

		if (Unit->HasStatus(ESimStatus::Stunned))
		{
			Unit->Budget.bTurnEnded = true;
			OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::TurnSkipped, UnitId));
			SimRules::TickStatuses(State, UnitId, OutEvents);
			OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::TurnEnded, UnitId));
			return false;
		}
		return true;
	}

	void BeginRound(FSimState& State, TArray<FSimEvent>& OutEvents)
	{
		++State.Round;
		for (FSimUnit& Unit : State.Units)
		{
			Unit.Budget.bReactionUsed = false;
		}
		OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::RoundStarted));

		SimRules::ExpireTerrain(State, OutEvents);

		// Draw rhythm: 1 card every DrawInterval rounds (rounds 4, 7, 10 ... by default).
		if (State.Round > 1 && State.DrawInterval > 0 && (State.Round - 1) % State.DrawInterval == 0)
		{
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.IsAlive())
				{
					SimRules::DrawCards(State, Unit.Id, 1, OutEvents);
				}
			}
		}
	}

	/**
	 * Starts the turn group at or after Start, wrapping into a new round when the
	 * order runs out. Skips groups where nobody can act (all down or stunned).
	 */
	void BeginGroupAt(FSimState& State, int32 Start, TArray<FSimEvent>& OutEvents)
	{
		// Bounded: a few passes over the order is enough even if everyone is stunned for a round.
		const int32 MaxAttempts = 4 * State.InitiativeOrder.Num() + 4;
		for (int32 Attempt = 0; Attempt < MaxAttempts && !State.bCombatOver; ++Attempt)
		{
			if (Start >= State.InitiativeOrder.Num())
			{
				BeginRound(State, OutEvents);
				Start = 0;
			}

			const FSimUnit* First = State.FindUnit(State.InitiativeOrder[Start]);
			if (!First || !First->IsAlive())
			{
				++Start;
				continue;
			}

			State.GroupStart = Start;
			State.GroupEnd = SimCombat::FindGroupEnd(State, Start);

			bool bAnyoneActs = false;
			for (int32 Index = State.GroupStart; Index < State.GroupEnd; ++Index)
			{
				bAnyoneActs |= BeginUnitTurn(State, State.InitiativeOrder[Index], OutEvents);
				if (SimRules::CheckCombatOver(State, OutEvents))
				{
					return;
				}
			}
			if (bAnyoneActs)
			{
				return;
			}
			Start = State.GroupEnd;
		}
	}

	/** If everyone in the current group is done (or down), move on to the next group. */
	void AdvanceIfGroupDone(FSimState& State, TArray<FSimEvent>& OutEvents)
	{
		if (State.bCombatOver)
		{
			return;
		}
		for (int32 Index = State.GroupStart; Index < State.GroupEnd; ++Index)
		{
			const FSimUnit* Unit = State.FindUnit(State.InitiativeOrder[Index]);
			if (Unit && Unit->IsAlive() && !Unit->Budget.bTurnEnded)
			{
				return;
			}
		}
		BeginGroupAt(State, State.GroupEnd, OutEvents);
	}

	FSimUnit* GetActiveActor(FSimState& State, int32 ActorId, FString& OutError)
	{
		if (!State.bCombatStarted)
		{
			OutError = TEXT("combat hasn't started");
			return nullptr;
		}
		if (State.bCombatOver)
		{
			OutError = TEXT("combat is over");
			return nullptr;
		}

		FSimUnit* Actor = State.FindUnit(ActorId);
		if (!Actor || !Actor->IsAlive())
		{
			OutError = FString::Printf(TEXT("unit #%d can't act (missing or down)"), ActorId);
			return nullptr;
		}

		const int32 OrderIndex = State.InitiativeOrder.IndexOfByKey(ActorId);
		if (OrderIndex < State.GroupStart || OrderIndex >= State.GroupEnd)
		{
			OutError = FString::Printf(TEXT("it isn't %s's turn"), *Actor->Name);
			return nullptr;
		}
		if (Actor->Budget.bTurnEnded)
		{
			OutError = FString::Printf(TEXT("%s already ended their turn"), *Actor->Name);
			return nullptr;
		}
		return Actor;
	}

	bool ApplyMoveCommand(FSimState& State, const FSimContent& Content, FSimUnit& Actor, const FSimCommand& Command,
		TArray<FSimEvent>& OutEvents, FString& OutError)
	{
		if (Actor.HasStatus(ESimStatus::Rooted))
		{
			OutError = FString::Printf(TEXT("%s is Rooted"), *Actor.Name);
			return false;
		}
		const int32 Cost = SimPathfinding::ValidatePath(State, Actor, Command.Path, Actor.Budget.MoveLeft, OutError);
		if (Cost < 0)
		{
			return false;
		}
		SimRules::MoveAlongPath(State, Content, Actor.Id, Command.Path, true, true, OutEvents);
		return true;
	}

	bool ApplyAttackCommand(FSimState& State, const FSimContent& Content, FSimUnit& Actor, const FSimCommand& Command,
		TArray<FSimEvent>& OutEvents, FString& OutError)
	{
		if (Actor.Budget.bPrimaryUsed)
		{
			OutError = TEXT("primary action already used");
			return false;
		}
		const FSimUnit* Target = State.FindUnit(Command.TargetId);
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Actor);
		if (!Target || !SimCombatMath::CanAttackFrom(State, Profile, Actor, Actor.Position, *Target))
		{
			OutError = FString::Printf(TEXT("%s can't attack unit #%d from here"), *Actor.Name, Command.TargetId);
			return false;
		}

		const FSimUnit* TauntSource = State.FindUnit(SimCombatMath::GetTauntSourceId(State, Actor));
		if (TauntSource && TauntSource->Id != Target->Id && SimCombatMath::CanAttackFrom(State, Profile, Actor, Actor.Position, *TauntSource))
		{
			OutError = FString::Printf(TEXT("%s is Taunted and must attack %s"), *Actor.Name, *TauntSource->Name);
			return false;
		}

		Actor.Budget.bPrimaryUsed = true;
		SimRules::ResolveAttack(State, Content, Actor.Id, Command.TargetId, FSimAttackMods(), OutEvents);
		return true;
	}

	bool ApplyPlayCardCommand(FSimState& State, const FSimContent& Content, FSimUnit& Actor, const FSimCommand& Command,
		TArray<FSimEvent>& OutEvents, FString& OutError)
	{
		const FSimCardDef* Card = Content.FindCard(Command.CardId);
		if (!Card)
		{
			OutError = FString::Printf(TEXT("unknown card '%s'"), *Command.CardId.ToString());
			return false;
		}
		if (!SimCards::CanPlayNow(State, Content, Actor, *Card, OutError)
			|| !SimCards::ValidateTarget(State, Content, Actor, *Card, Command.TargetId, Command.TargetTile, OutError))
		{
			return false;
		}
		SimCards::Resolve(State, Content, Actor.Id, *Card, Command.TargetId, Command.TargetTile, OutEvents);
		return true;
	}
}

namespace SimCombat
{
	void SortInitiativeOrder(FSimState& State)
	{
		State.InitiativeOrder.Reset();
		for (const FSimUnit& Unit : State.Units)
		{
			State.InitiativeOrder.Add(Unit.Id);
		}

		State.InitiativeOrder.Sort([&State](int32 A, int32 B)
		{
			const FSimUnit* UnitA = State.FindUnit(A);
			const FSimUnit* UnitB = State.FindUnit(B);
			if (UnitA->Initiative != UnitB->Initiative)
			{
				return UnitA->Initiative > UnitB->Initiative;
			}
			const int32 AgilityA = UnitA->Attributes.Get(ESimAttribute::Agility);
			const int32 AgilityB = UnitB->Attributes.Get(ESimAttribute::Agility);
			if (AgilityA != AgilityB)
			{
				return AgilityA > AgilityB;
			}
			return A < B;
		});
	}

	int32 FindGroupEnd(const FSimState& State, int32 Start)
	{
		const FSimUnit* First = State.FindUnit(State.InitiativeOrder[Start]);
		if (!First || First->Team != ESimTeam::Party)
		{
			return Start + 1;
		}

		// Party members next to each other in the order act together. Downed units don't break a run.
		int32 End = Start + 1;
		while (End < State.InitiativeOrder.Num())
		{
			const FSimUnit* Next = State.FindUnit(State.InitiativeOrder[End]);
			if (Next && Next->IsAlive() && Next->Team != ESimTeam::Party)
			{
				break;
			}
			++End;
		}
		return End;
	}

	void StartCombat(FSimState& State, TArray<FSimEvent>& OutEvents)
	{
		State.bCombatStarted = true;
		State.bCombatOver = false;
		State.Winner = ESimTeam::Neutral;
		State.Round = 0;

		OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::CombatStarted));

		for (FSimUnit& Unit : State.Units)
		{
			const int32 Natural = State.CombatRng.RollDie(20);
			Unit.Initiative = Natural + Unit.Stats.InitiativeBonus;
			Unit.Budget = FSimTurnBudget();
			Unit.Statuses.Reset();
			Unit.ResourceCurrent = Unit.ResourceStart < 0 ? Unit.ResourceMax : FMath::Clamp(Unit.ResourceStart, 0, Unit.ResourceMax);

			FSimEvent Event = SimRules::MakeEvent(State, ESimEventType::InitiativeRolled, Unit.Id);
			Event.Roll = Natural;
			Event.Value = Unit.Initiative;
			OutEvents.Add(Event);
		}

		// Opening hands: shuffle and draw in unit order, on the card stream.
		for (int32 Index = 0; Index < State.Units.Num(); ++Index)
		{
			const int32 UnitId = State.Units[Index].Id;
			SimRules::ResetDeck(State, UnitId);
			SimRules::DrawCards(State, UnitId, State.OpeningHandSize, OutEvents);
		}

		SortInitiativeOrder(State);

		if (SimRules::CheckCombatOver(State, OutEvents))
		{
			return;
		}
		BeginGroupAt(State, State.InitiativeOrder.Num(), OutEvents); // starts round 1 at index 0
	}

	void GetActiveUnits(const FSimState& State, TArray<int32>& OutUnitIds)
	{
		OutUnitIds.Reset();
		if (!State.bCombatStarted || State.bCombatOver)
		{
			return;
		}
		for (int32 Index = State.GroupStart; Index < State.GroupEnd; ++Index)
		{
			const FSimUnit* Unit = State.FindUnit(State.InitiativeOrder[Index]);
			if (Unit && Unit->IsAlive() && !Unit->Budget.bTurnEnded)
			{
				OutUnitIds.Add(Unit->Id);
			}
		}
	}

	bool ApplyCommand(FSimState& State, const FSimContent& Content, const FSimCommand& Command,
		TArray<FSimEvent>& OutEvents, FString& OutError)
	{
		FSimUnit* Actor = GetActiveActor(State, Command.ActorId, OutError);
		if (!Actor)
		{
			return false;
		}

		switch (Command.Type)
		{
		case ESimCommandType::Move:
			if (!ApplyMoveCommand(State, Content, *Actor, Command, OutEvents, OutError))
			{
				return false;
			}
			break;

		case ESimCommandType::Attack:
			if (!ApplyAttackCommand(State, Content, *Actor, Command, OutEvents, OutError))
			{
				return false;
			}
			break;

		case ESimCommandType::PlayCard:
			if (!ApplyPlayCardCommand(State, Content, *Actor, Command, OutEvents, OutError))
			{
				return false;
			}
			break;

		case ESimCommandType::Brace:
		{
			if (Actor->Budget.bQuickUsed)
			{
				OutError = TEXT("quick action already used");
				return false;
			}
			Actor->Budget.bQuickUsed = true;
			SimRules::GainGuard(State, Actor->Id, SimFormulas::BraceGuard(Actor->Stats.Proficiency), OutEvents);
			break;
		}

		case ESimCommandType::EndTurn:
		{
			Actor->Budget.bTurnEnded = true;
			SimRules::TickStatuses(State, Actor->Id, OutEvents);
			OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::TurnEnded, Command.ActorId));
			break;
		}

		default:
			OutError = TEXT("unknown command type");
			return false;
		}

		if (!SimRules::CheckCombatOver(State, OutEvents))
		{
			AdvanceIfGroupDone(State, OutEvents);
		}
		return true;
	}

	bool IsOver(const FSimState& State)
	{
		return State.bCombatOver;
	}
}
