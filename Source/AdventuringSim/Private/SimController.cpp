// Adventuring - headless rules core.

#include "SimController.h"

#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimGrid.h"
#include "SimIntents.h"
#include "SimPathfinding.h"
#include "SimState.h"
#include "SimUnit.h"
#include "Templates/Function.h"

namespace
{
	/** Plays below this value aren't worth a card (roughly 1 HP of expected damage). */
	constexpr double AIMinCardValue = 0.75;

	/** Lowest HP first, then lowest id: a deterministic "finish them" preference. Taunted units take their taunter if they can. */
	const FSimUnit* PickWeakestTarget(const FSimState& State, const FSimAttackProfile& Profile, const FSimUnit& Unit, const FIntPoint& From)
	{
		if (const FSimUnit* TauntSource = State.FindUnit(SimCombatMath::GetTauntSourceId(State, Unit)))
		{
			if (SimCombatMath::CanAttackFrom(State, Profile, Unit, From, *TauntSource))
			{
				return TauntSource;
			}
		}

		const FSimUnit* Best = nullptr;
		for (const FSimUnit& Other : State.Units)
		{
			if (!SimCombatMath::CanAttackFrom(State, Profile, Unit, From, Other))
			{
				continue;
			}
			if (!Best || Other.HP < Best->HP || (Other.HP == Best->HP && Other.Id < Best->Id))
			{
				Best = &Other;
			}
		}
		return Best;
	}

	int32 DistanceToNearestEnemy(const FSimState& State, const FSimUnit& Unit, const FIntPoint& From)
	{
		int32 Best = MAX_int32;
		for (const FSimUnit& Other : State.Units)
		{
			if (Other.IsAlive() && Other.Team != Unit.Team && Other.Team != ESimTeam::Neutral)
			{
				Best = FMath::Min(Best, FSimGrid::Distance(From, Other.Position));
			}
		}
		return Best;
	}

	/** Cuts a full path down to what this turn's movement allows, ending on a free tile. */
	void TrimPathToBudget(const FSimState& State, const FSimUnit& Unit, const TArray<FIntPoint>& FullPath, TArray<FIntPoint>& OutPath)
	{
		OutPath.Reset();
		int32 Spent = 0;
		int32 LastFreeIndex = INDEX_NONE;
		for (int32 Index = 0; Index < FullPath.Num(); ++Index)
		{
			Spent += SimPathfinding::StepCost(State, FullPath[Index]);
			if (Spent > Unit.Budget.MoveLeft)
			{
				break;
			}
			if (SimPathfinding::CanEndOn(State, Unit, FullPath[Index]))
			{
				LastFreeIndex = Index;
			}
		}
		for (int32 Index = 0; Index <= LastFreeIndex; ++Index)
		{
			OutPath.Add(FullPath[Index]);
		}
	}

	/** Path toward the cheapest tile from which Unit could attack someone, or toward the nearest enemy. */
	bool FindApproachPath(const FSimState& State, const FSimAttackProfile& Profile, const FSimUnit& Unit, TArray<FIntPoint>& OutPath)
	{
		FSimPathMap Map;
		SimPathfinding::BuildPathMap(State, Unit, -1, Map);

		// Deterministic iteration: sort candidate tiles by (cost, distance to enemy, y, x).
		TArray<FIntPoint> Tiles;
		Map.Cost.GenerateKeyArray(Tiles);

		FIntPoint BestAttackTile(-1, -1);
		int32 BestAttackCost = MAX_int32;
		FIntPoint BestApproachTile(-1, -1);
		int32 BestApproachDistance = MAX_int32;
		int32 BestApproachCost = MAX_int32;

		auto IsBetterTie = [](const FIntPoint& A, const FIntPoint& B)
		{
			return A.Y < B.Y || (A.Y == B.Y && A.X < B.X);
		};

		for (const FIntPoint& Tile : Tiles)
		{
			if (Tile == Unit.Position || !SimPathfinding::CanEndOn(State, Unit, Tile))
			{
				continue;
			}
			const int32 Cost = Map.GetCost(Tile);

			if (PickWeakestTarget(State, Profile, Unit, Tile))
			{
				if (Cost < BestAttackCost || (Cost == BestAttackCost && IsBetterTie(Tile, BestAttackTile)))
				{
					BestAttackCost = Cost;
					BestAttackTile = Tile;
				}
			}

			const int32 Distance = DistanceToNearestEnemy(State, Unit, Tile);
			if (Distance < BestApproachDistance
				|| (Distance == BestApproachDistance && Cost < BestApproachCost)
				|| (Distance == BestApproachDistance && Cost == BestApproachCost && IsBetterTie(Tile, BestApproachTile)))
			{
				BestApproachDistance = Distance;
				BestApproachCost = Cost;
				BestApproachTile = Tile;
			}
		}

		const FIntPoint Goal = BestAttackCost != MAX_int32 ? BestAttackTile : BestApproachTile;
		if (Goal.X < 0)
		{
			return false;
		}

		// Don't wander if the fallback wouldn't get us any closer.
		if (BestAttackCost == MAX_int32 && BestApproachDistance >= DistanceToNearestEnemy(State, Unit, Unit.Position))
		{
			return false;
		}

		TArray<FIntPoint> FullPath;
		if (!Map.GetPath(Goal, FullPath))
		{
			return false;
		}
		TrimPathToBudget(State, Unit, FullPath, OutPath);
		return OutPath.Num() > 0;
	}
}

namespace
{
	/** Best card play in hand, either only cards with a Move effect or only cards without. */
	bool PickBestCard(const FSimState& State, const FSimContent& Content, const FSimUnit& Unit, bool bMovementCards,
		double& InOutBestValue, FSimCommand& OutCommand)
	{
		bool bFound = false;
		FString Ignored;
		for (const FName CardId : Unit.Hand)
		{
			const FSimCardDef* Card = Content.FindCard(CardId);
			if (!Card || Card->HasEffect(ESimEffectType::Move) != bMovementCards || !SimCards::CanPlayNow(State, Content, Unit, *Card, Ignored))
			{
				continue;
			}

			TArray<FSimCardTargetOption> Options;
			SimCards::ListTargets(State, Content, Unit, *Card, Options);
			for (const FSimCardTargetOption& Option : Options)
			{
				const double Value = SimCards::EstimateValue(State, Content, Unit, *Card, Option);
				if (Value > InOutBestValue)
				{
					InOutBestValue = Value;
					OutCommand = FSimCommand::MakePlayCard(Unit.Id, CardId, Option.TargetId, Option.Tile);
					bFound = true;
				}
			}
		}
		return bFound;
	}
}

namespace
{
	/** Cheapest path (within this turn's movement) to a tile where CanActFrom holds. */
	bool AIIntentPathTo(const FSimState& State, const FSimUnit& Unit, TFunctionRef<bool(const FIntPoint&)> CanActFrom, TArray<FIntPoint>& OutPath)
	{
		OutPath.Reset();
		if (Unit.Budget.MoveLeft <= 0)
		{
			return false;
		}
		FSimPathMap Map;
		SimPathfinding::BuildPathMap(State, Unit, Unit.Budget.MoveLeft, Map);
		TArray<FIntPoint> Tiles;
		Map.Cost.GenerateKeyArray(Tiles);

		FIntPoint Best(-1, -1);
		int32 BestCost = MAX_int32;
		for (const FIntPoint& Tile : Tiles)
		{
			if (Tile == Unit.Position || !SimPathfinding::CanEndOn(State, Unit, Tile))
			{
				continue;
			}
			const int32 Cost = Map.GetCost(Tile);
			const bool bBetter = Cost < BestCost || (Cost == BestCost && (Tile.Y < Best.Y || (Tile.Y == Best.Y && Tile.X < Best.X)));
			if (bBetter && Cost <= Unit.Budget.MoveLeft && CanActFrom(Tile))
			{
				Best = Tile;
				BestCost = Cost;
			}
		}
		if (Best.X < 0)
		{
			return false;
		}
		TArray<FIntPoint> FullPath;
		if (!Map.GetPath(Best, FullPath))
		{
			return false;
		}
		TrimPathToBudget(State, Unit, FullPath, OutPath);
		return OutPath.Num() > 0 && OutPath.Last() == Best;
	}

	/**
	 * Plays the unit's committed intent: right away if it can, else walk to a tile it can play it
	 * from, else retarget the same card at whoever it can reach now. False: fall back to the usual logic.
	 */
	bool AIFollowIntent(const FSimState& State, const FSimContent& Content, const FSimUnit& Unit, const FSimIntent& Intent, FSimCommand& OutCommand)
	{
		const FSimUnit* Target = State.FindUnit(Intent.TargetId);
		const bool bTargetAlive = Target && Target->IsAlive();
		FString Ignored;

		if (Intent.IsBasicAttack())
		{
			const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Unit);
			if (!Profile.IsValid() || !bTargetAlive)
			{
				return false;
			}
			// Taunt overrides the plan when the taunter can be hit.
			const FSimUnit* TauntSource = State.FindUnit(SimCombatMath::GetTauntSourceId(State, Unit));
			if (TauntSource && TauntSource->Id != Target->Id && SimCombatMath::CanAttackFrom(State, Profile, Unit, Unit.Position, *TauntSource))
			{
				return false;
			}
			if (SimCombatMath::CanAttackFrom(State, Profile, Unit, Unit.Position, *Target))
			{
				OutCommand = FSimCommand::MakeAttack(Unit.Id, Target->Id);
				return true;
			}
			TArray<FIntPoint> Path;
			if (AIIntentPathTo(State, Unit, [&](const FIntPoint& Tile) { return SimCombatMath::CanAttackFrom(State, Profile, Unit, Tile, *Target); }, Path))
			{
				OutCommand = FSimCommand::MakeMove(Unit.Id, Path);
				return true;
			}
			// Can't reach it this turn. If nobody else is in reach either, keep marching on the intended target.
			if (!PickWeakestTarget(State, Profile, Unit, Unit.Position)
				&& FindApproachPath(State, Profile, Unit, Path) && !PickWeakestTarget(State, Profile, Unit, Path.Last()))
			{
				FSimPathMap Map;
				SimPathfinding::BuildPathMap(State, Unit, -1, Map);
				FIntPoint Goal(-1, -1);
				int32 BestDistance = MAX_int32;
				TArray<FIntPoint> Tiles;
				Map.Cost.GenerateKeyArray(Tiles);
				for (const FIntPoint& Tile : Tiles)
				{
					const int32 Distance = FSimGrid::Distance(Tile, Target->Position);
					if (SimPathfinding::CanEndOn(State, Unit, Tile)
						&& (Distance < BestDistance || (Distance == BestDistance && (Tile.Y < Goal.Y || (Tile.Y == Goal.Y && Tile.X < Goal.X)))))
					{
						BestDistance = Distance;
						Goal = Tile;
					}
				}
				TArray<FIntPoint> FullPath;
				if (Goal.X >= 0 && BestDistance < FSimGrid::Distance(Unit.Position, Target->Position) && Map.GetPath(Goal, FullPath))
				{
					TrimPathToBudget(State, Unit, FullPath, Path);
					if (Path.Num() > 0)
					{
						OutCommand = FSimCommand::MakeMove(Unit.Id, Path);
						return true;
					}
				}
			}
			return false;
		}

		const FSimCardDef* Card = Content.FindCard(Intent.CardId);
		if (!Card || !Unit.Hand.Contains(Intent.CardId) || !SimCards::CanPlayNow(State, Content, Unit, *Card, Ignored))
		{
			return false;
		}

		if (Card->Target == ESimCardTarget::Self)
		{
			FSimCardTargetOption Option;
			Option.TargetId = Unit.Id;
			if (SimCards::EstimateValue(State, Content, Unit, *Card, Option) < AIMinCardValue)
			{
				return false; // e.g. Whirlwind with nobody left next to us
			}
			OutCommand = FSimCommand::MakePlayCard(Unit.Id, Card->Id, Unit.Id);
			return true;
		}

		// As planned, from here.
		if (bTargetAlive && SimCards::ValidateTarget(State, Content, Unit, *Card, Target->Id, FIntPoint(-1, -1), Ignored))
		{
			OutCommand = FSimCommand::MakePlayCard(Unit.Id, Card->Id, Target->Id);
			return true;
		}

		// As planned, after walking into range.
		TArray<FIntPoint> Path;
		if (bTargetAlive && AIIntentPathTo(State, Unit, [&](const FIntPoint& Tile)
			{
				FSimUnit Probe = Unit;
				Probe.Position = Tile;
				FString ProbeError;
				return SimCards::ValidateTarget(State, Content, Probe, *Card, Target->Id, FIntPoint(-1, -1), ProbeError);
			}, Path))
		{
			OutCommand = FSimCommand::MakeMove(Unit.Id, Path);
			return true;
		}

		// Same card, someone else in reach right now.
		TArray<FSimCardTargetOption> Options;
		SimCards::ListTargets(State, Content, Unit, *Card, Options);
		double BestValue = AIMinCardValue;
		bool bFound = false;
		for (const FSimCardTargetOption& Option : Options)
		{
			const double Value = SimCards::EstimateValue(State, Content, Unit, *Card, Option);
			if (Value > BestValue)
			{
				BestValue = Value;
				OutCommand = FSimCommand::MakePlayCard(Unit.Id, Card->Id, Option.TargetId, Option.Tile);
				bFound = true;
			}
		}
		return bFound;
	}
}

FSimCommand FSimBasicAI::ChooseCommand(const FSimState& State, const FSimContent& Content, int32 UnitId)
{
	const FSimUnit* Unit = State.FindUnit(UnitId);
	if (!Unit || !Unit->IsAlive())
	{
		return FSimCommand::MakeEndTurn(UnitId);
	}

	// 0. Enemies: the intent committed at the start of the round comes first.
	if (bFollowIntents && !Unit->Budget.bPrimaryUsed)
	{
		const FSimIntent* Intent = State.FindIntent(UnitId);
		FSimCommand IntentCommand;
		if (Intent && Intent->IsPending() && AIFollowIntent(State, Content, *Unit, *Intent, IntentCommand))
		{
			return IntentCommand;
		}
	}

	const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, *Unit);
	const bool bCanStillAttack = !Unit->Budget.bPrimaryUsed && Profile.IsValid();

	// 1. The best thing to do from here: the basic attack or a card (movement cards aside).
	double BestValue = AIMinCardValue;
	FSimCommand Best = FSimCommand::MakeEndTurn(UnitId);
	bool bHaveAction = false;

	if (bCanStillAttack)
	{
		if (const FSimUnit* Target = PickWeakestTarget(State, Profile, *Unit, Unit->Position))
		{
			BestValue = FMath::Max(BestValue, SimCards::EstimateBasicAttack(State, Content, *Unit, *Target));
			Best = FSimCommand::MakeAttack(UnitId, Target->Id);
			bHaveAction = true;
		}
	}
	bHaveAction |= PickBestCard(State, Content, *Unit, false, BestValue, Best);
	if (bHaveAction)
	{
		return Best;
	}

	// 2. Walk to a tile we can attack from, if one is in reach this turn.
	TArray<FIntPoint> Path;
	const bool bHavePath = bCanStillAttack && Unit->Budget.MoveLeft > 0 && FindApproachPath(State, Profile, *Unit, Path);
	if (bHavePath && PickWeakestTarget(State, Profile, *Unit, Path.Last()))
	{
		return FSimCommand::MakeMove(UnitId, Path);
	}

	// 3. A movement card that gets us into position (Leap, Shadowstep).
	double BestMoveValue = AIMinCardValue;
	FSimCommand MoveCard;
	if (bCanStillAttack && PickBestCard(State, Content, *Unit, true, BestMoveValue, MoveCard))
	{
		return MoveCard;
	}

	// 4. Otherwise close the distance.
	if (bHavePath)
	{
		return FSimCommand::MakeMove(UnitId, Path);
	}

	if (!Unit->Budget.bQuickUsed && !Profile.bRanged && SimCombatMath::IsEngaged(State, *Unit))
	{
		return FSimCommand::MakeBrace(UnitId);
	}

	return FSimCommand::MakeEndTurn(UnitId);
}

int32 FSimBasicAI::ChooseReaction(const FSimState& State, const FSimContent& Content, const FSimDecision& Decision)
{
	const FSimUnit* Reactor = State.FindUnit(Decision.ReactorId);
	const FSimUnit* Target = State.FindUnit(Decision.TargetId);

	auto Priority = [&](const FSimReactionOption& Option) -> int32
	{
		switch (Option.Reaction)
		{
		case ESimReaction::ProtectiveInstinct: return 6;
		case ESimReaction::Intercept:
		{
			// Only step in for someone who needs it more than we do.
			const bool bWorthIt = Reactor && Target
				&& (Target->IsBloodied() || Target->Stats.Armor < Reactor->Stats.Armor)
				&& !Reactor->IsBloodied();
			return bWorthIt ? 5 : -1;
		}
		case ESimReaction::Parry:             return 4;
		case ESimReaction::Dodge:             return 3;
		case ESimReaction::Overwatch:         return 2;
		case ESimReaction::OpportunityAttack: return 1;
		default:                              return -1;
		}
	};

	int32 Best = INDEX_NONE;
	int32 BestPriority = 0;
	for (int32 Index = 0; Index < Decision.Options.Num(); ++Index)
	{
		const int32 OptionPriority = Priority(Decision.Options[Index]);
		if (OptionPriority > BestPriority)
		{
			BestPriority = OptionPriority;
			Best = Index;
		}
	}
	return Best;
}
