// Adventuring - headless rules core.

#include "SimController.h"

#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimGrid.h"
#include "SimPathfinding.h"
#include "SimState.h"
#include "SimUnit.h"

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

FSimCommand FSimBasicAI::ChooseCommand(const FSimState& State, const FSimContent& Content, int32 UnitId)
{
	const FSimUnit* Unit = State.FindUnit(UnitId);
	if (!Unit || !Unit->IsAlive())
	{
		return FSimCommand::MakeEndTurn(UnitId);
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
