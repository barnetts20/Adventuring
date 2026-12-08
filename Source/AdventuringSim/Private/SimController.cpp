// Adventuring - headless rules core.

#include "SimController.h"

#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombat.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimDelivery.h"
#include "SimFormulas.h"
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
	/** Taunting Throw below the Fury cap: worth it only when it pulls an enemy off a softer ally (about one hit's worth). */
	constexpr double AIThrowPullValue = 4.0;
	/** Press the Attack below the Fury cap: worth it only for an ally with a good round ahead. */
	constexpr double AIPressValue = 2.5;
	/** Augury: Faith the Oracle keeps for its cards. */
	constexpr int32 AIAuguryFaithReserve = 2;
	/** Mind Spike: a card in hand worth less than this where it is now goes into the cantrip. */
	constexpr double AISpikeDiscardBelow = 2.5;

	/**
	 * Exploit Opening heroes want targets with an opening (an ally of theirs next to it, it hasn't acted
	 * yet, it's Rooted or Stunned, or they'd strike from behind it from From), so they flank instead of diving alone (tuning pass 2:
	 * the Assassin died in 69% of level 1 ambushes).
	 */
	bool AIWantsOpening(const FSimState& State, const FSimUnit& Unit, const FSimUnit& Target, const FSimPos& From)
	{
		if (Unit.Path != ESimPath::ExploitOpening)
		{
			return false;
		}
		if (Unit.HasStatus(ESimStatus::Hidden) || Target.TurnsTaken == 0 || SimCombatMath::IsBehind(Target, From)
			|| Target.HasStatus(ESimStatus::Rooted) || Target.LosesTurns())
		{
			return true;
		}
		for (const FSimUnit& Ally : State.Units)
		{
			if (Ally.Id != Unit.Id && Ally.Team == Unit.Team && Ally.IsAlive() && SimGeo::Adjacent(Ally, Target))
			{
				return true;
			}
		}
		return false;
	}

	/**
	 * A Hidden enemy is only noticed by a unit already standing next to it (tuning pass 12: enemies planned
	 * on and walked straight at the Hidden Assassin, which made stealth worthless).
	 */
	bool AINotices(const FSimUnit& Unit, const FSimUnit& Other)
	{
		return !Other.HasStatus(ESimStatus::Hidden) || SimGeo::Adjacent(Unit, Other);
	}

	/**
	 * Lowest HP first, then lowest id: a deterministic "finish them" preference. Taunted units take their
	 * taunter if they can. Exploit Opening units take a target with an opening over a weaker one without,
	 * and then one an ally set up for them (SimCombatMath::IsSetUpFor) over one nobody did.
	 */
	const FSimUnit* PickWeakestTarget(const FSimState& State, const FSimAttackProfile& Profile, const FSimUnit& Unit, const FSimPos& From)
	{
		// Charmed or Confused: the forced target or nobody.
		if (Unit.Budget.bForcedTurn)
		{
			const FSimUnit* Forced = State.FindUnit(Unit.Budget.ForcedTargetId);
			return Forced && SimCombatMath::CanAttackFrom(State, Profile, Unit, From, *Forced) ? Forced : nullptr;
		}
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
			if (!SimCombatMath::CanAttackFrom(State, Profile, Unit, From, Other) || !AINotices(Unit, Other))
			{
				continue;
			}
			if (!Best)
			{
				Best = &Other;
				continue;
			}
			const bool bOtherOpen = AIWantsOpening(State, Unit, Other, From);
			const bool bBestOpen = AIWantsOpening(State, Unit, *Best, From);
			const bool bOtherSetUp = SimCombatMath::IsSetUpFor(Unit, Other) || SimCombatMath::IsComboTargetFor(State, Unit, Other, true);
			const bool bBestSetUp = SimCombatMath::IsSetUpFor(Unit, *Best) || SimCombatMath::IsComboTargetFor(State, Unit, *Best, true);
			if (bOtherOpen != bBestOpen)
			{
				Best = bOtherOpen ? &Other : Best;
			}
			else if (bOtherSetUp != bBestSetUp)
			{
				Best = bOtherSetUp ? &Other : Best;
			}
			else if (Other.HP < Best->HP || (Other.HP == Best->HP && Other.Id < Best->Id))
			{
				Best = &Other;
			}
		}
		return Best;
	}

	/**
	 * A hero shooting (a ranged loadout): the target its shot is worth most against from From (the expected harm, so aim
	 * error, cover, jink, a friend on the line and a likely kill all count), the weakest on a tie (AI pass, Marksman:
	 * "lowest HP" picked a far or screened target over a clear one, and the shot went into an ally's back). Forced
	 * turns, taunts and everyone not shooting: PickWeakestTarget.
	 */
	const FSimUnit* AIPickAttackTarget(const FSimState& State, const FSimContent& Content, const FSimAttackProfile& Profile, const FSimUnit& Unit,
		const FSimPos& From)
	{
		const FSimUnit* Weakest = PickWeakestTarget(State, Profile, Unit, From);
		if (!Weakest || !Unit.bHero || !Profile.bRanged || Unit.Budget.bForcedTurn
			|| State.FindUnit(SimCombatMath::GetTauntSourceId(State, Unit)) == Weakest)
		{
			return Weakest;
		}
		FSimUnit There = Unit;
		There.Position = From;
		const FSimUnit* Best = Weakest;
		double BestValue = SimCards::EstimateBasicAttack(State, Content, There, *Weakest);
		for (const FSimUnit& Other : State.Units)
		{
			if (&Other == Weakest || !SimCombatMath::CanAttackFrom(State, Profile, Unit, From, Other) || !AINotices(Unit, Other))
			{
				continue;
			}
			const double Value = SimCards::EstimateBasicAttack(State, Content, There, Other);
			if (Value > BestValue + 1.e-6)
			{
				Best = &Other;
				BestValue = Value;
			}
		}
		return Best;
	}

	/**
	 * Enemies that could swing at Unit standing at Tile without a step (within melee reach, able to act): the risk of
	 * ending a move there.
	 */
	int32 AIThreatsAt(const FSimState& State, const FSimUnit& Unit, const FSimPos& Tile)
	{
		int32 Threats = 0;
		for (const FSimUnit& Other : State.Units)
		{
			if (Other.IsAlive() && Other.Team != Unit.Team && Other.Team != ESimTeam::Neutral && !Other.bIllusion && !Other.LosesTurns()
				&& SimGeo::Within(SimGeo::GapFrom(Unit, Tile, Other), SimGeo::MeleeReach))
			{
				++Threats;
			}
		}
		return Threats;
	}

	/**
	 * Exploit Opening, bounded (AI pass, Assassin: a bigger Backstab had it walking round the fight for a flank and
	 * losing fights): a spot with an opening is worth going out of the way for only when this turn's movement gets
	 * there and no more enemies can swing at it there than at the plain spot (at least the target itself).
	 */
	bool AIFlankRiskOk(const FSimState& State, const FSimUnit& Unit, const FSimPos& Tile, int32 PlainThreats)
	{
		return AIThreatsAt(State, Unit, Tile) <= FMath::Max(1, PlainThreats);
	}

	/** "None in sight" for the distance helpers. */
	constexpr double AIFar = 1.0e9;

	/** Gap in metres from Unit, standing at From, to the nearest living enemy (or its forced target); AIFar with none. */
	double DistanceToNearestEnemy(const FSimState& State, const FSimUnit& Unit, const FSimPos& From)
	{
		if (Unit.Budget.bForcedTurn)
		{
			const FSimUnit* Forced = State.FindUnit(Unit.Budget.ForcedTargetId);
			return Forced && Forced->IsAlive() ? SimGeo::GapFrom(Unit, From, *Forced) : AIFar;
		}
		double Best = AIFar;
		for (const FSimUnit& Other : State.Units)
		{
			if (Other.IsAlive() && Other.Team != Unit.Team && Other.Team != ESimTeam::Neutral)
			{
				Best = FMath::Min(Best, SimGeo::GapFrom(Unit, From, Other));
			}
		}
		return Best;
	}

	/**
	 * Exploit Opening heroes don't lead the charge (tuning pass 3: the Assassin still died in 70% of level 1
	 * ambushes, mostly after running or Shadowstepping in ahead of everyone). Until one of their allies is next
	 * to an enemy, they won't end a move closer to the enemy than their nearest ally is. Off once they're alone.
	 */
	bool AIOpenerMayStandOn(const FSimState& State, const FSimUnit& Unit, const FSimPos& Tile)
	{
		// The Trickster too (batch 5): it is the same fragile melee rogue, and without this it ran 5 to 7 tiles ahead of the
		// front line on round 1 to Filch, and bosses dropped it before anyone else was in reach.
		if (Unit.Path != ESimPath::ExploitOpening && !(SimFormulas::bTricksterKeepsBack && Unit.Path == ESimPath::Sleight))
		{
			return true;
		}
		double FrontDistance = AIFar;
		for (const FSimUnit& Ally : State.Units)
		{
			if (Ally.Id != Unit.Id && Ally.Team == Unit.Team && Ally.IsAlive())
			{
				FrontDistance = FMath::Min(FrontDistance, DistanceToNearestEnemy(State, Ally, Ally.Position));
			}
		}
		return FrontDistance >= AIFar || SimGeo::Within(FrontDistance, SimGeo::MeleeReach)
			|| DistanceToNearestEnemy(State, Unit, Tile) >= FrontDistance - SimGeo::Epsilon;
	}

	/**
	 * Warriors spend Fury on their path action (Fury Strike, Taunting Throw) when they're near the cap or hold
	 * no Fury card to save it for (tuning pass 7: Fury sat unspent at 9 to 11 by round 6).
	 */
	bool AIWantsFuryAction(const FSimContent& Content, const FSimUnit& Unit)
	{
		FString Ignored;
		if (!SimCombat::CanUseFuryAction(Unit, Ignored))
		{
			return false;
		}
		if (Unit.ResourceCurrent >= Unit.ResourceMax - 2)
		{
			return true;
		}
		for (const FName CardId : Unit.Hand)
		{
			const FSimCardDef* Card = Content.FindCard(CardId);
			if (Card && Card->Cost > 0 && Card->Resource == Unit.Resource)
			{
				return false;
			}
		}
		return true;
	}

	/** Cuts a full path down to what this turn's movement allows, ending somewhere free. */
	void TrimPathToBudget(const FSimState& State, const FSimUnit& Unit, const TArray<FSimPos>& FullPath, TArray<FSimPos>& OutPath)
	{
		SimPathfinding::TrimToBudget(State, Unit, FullPath, Unit.Budget.MoveLeft, OutPath);
	}

	/** Tie-break for candidate stand spots (path map nodes): top row first, then left. */
	bool AISpotBefore(const FIntPoint& A, const FIntPoint& B)
	{
		return A.Y < B.Y || (A.Y == B.Y && A.X < B.X);
	}

	/** Path toward the cheapest tile from which Unit could attack someone, or toward the nearest enemy. */
	bool FindApproachPath(const FSimState& State, const FSimAttackProfile& Profile, const FSimUnit& Unit, TArray<FSimPos>& OutPath)
	{
		FSimPathMap Map;
		SimPathfinding::BuildPathMap(State, Unit, -1, Map);

		// Candidate stand spots: every reachable path map node, half a metre apart (anywhere, not tile centres).
		// Deterministic: ties go to cost, then the top-left spot.
		TArray<FIntPoint> Nodes;
		Map.Spots.GenerateKeyArray(Nodes);

		FIntPoint BestAttackNode(-1, -1);
		double BestAttackCost = AIFar;
		// Exploit Opening: spots with an opening that this turn's movement reaches, weighed after the loop.
		TArray<TPair<FIntPoint, double>> OpenSpots;
		FIntPoint BestApproachNode(-1, -1);
		double BestApproachDistance = AIFar;
		double BestApproachCost = AIFar;
		constexpr double Tie = SimGeo::Epsilon;

		for (const FIntPoint& Node : Nodes)
		{
			const FSimPos Spot = FSimPathMap::SpotAt(Node);
			if (Spot == Unit.Position || !SimPathfinding::CanEndOn(State, Unit, Spot) || !AIOpenerMayStandOn(State, Unit, Spot))
			{
				continue;
			}
			const double Cost = Map.Spots.FindRef(Node);

			if (const FSimUnit* SpotTarget = PickWeakestTarget(State, Profile, Unit, Spot))
			{
				if (Cost < BestAttackCost - Tie || (FMath::Abs(Cost - BestAttackCost) <= Tie && AISpotBefore(Node, BestAttackNode)))
				{
					BestAttackCost = Cost;
					BestAttackNode = Node;
				}
				if (Cost <= Unit.Budget.MoveLeft + Tie && AIWantsOpening(State, Unit, *SpotTarget, Spot))
				{
					OpenSpots.Emplace(Node, Cost);
				}
			}

			const double Distance = DistanceToNearestEnemy(State, Unit, Spot);
			if (Distance < BestApproachDistance - Tie
				|| (FMath::Abs(Distance - BestApproachDistance) <= Tie && Cost < BestApproachCost - Tie)
				|| (FMath::Abs(Distance - BestApproachDistance) <= Tie && FMath::Abs(Cost - BestApproachCost) <= Tie && AISpotBefore(Node, BestApproachNode)))
			{
				BestApproachDistance = Distance;
				BestApproachCost = Cost;
				BestApproachNode = Node;
			}
		}

		// Exploit Opening: a spot with an opening (behind the target, say) beats the cheapest attack spot, but only one this
		// turn's movement reaches and that is no riskier (AIFlankRiskOk); otherwise take the opening that is there.
		if (BestAttackCost < AIFar && OpenSpots.Num() > 0)
		{
			const int32 PlainThreats = AIThreatsAt(State, Unit, FSimPathMap::SpotAt(BestAttackNode));
			FIntPoint BestOpen(-1, -1);
			double BestOpenCost = AIFar;
			for (const TPair<FIntPoint, double>& Open : OpenSpots)
			{
				if ((Open.Value < BestOpenCost - Tie || (FMath::Abs(Open.Value - BestOpenCost) <= Tie && AISpotBefore(Open.Key, BestOpen)))
					&& AIFlankRiskOk(State, Unit, FSimPathMap::SpotAt(Open.Key), PlainThreats))
				{
					BestOpen = Open.Key;
					BestOpenCost = Open.Value;
				}
			}
			if (BestOpen.X >= 0)
			{
				BestAttackNode = BestOpen;
				BestAttackCost = BestOpenCost;
			}
		}

		const FIntPoint Goal = BestAttackCost < AIFar ? BestAttackNode : BestApproachNode;
		if (Goal.X < 0)
		{
			return false;
		}

		// Don't wander if the fallback wouldn't get us any closer.
		if (BestAttackCost >= AIFar && BestApproachDistance >= DistanceToNearestEnemy(State, Unit, Unit.Position) - Tie)
		{
			return false;
		}

		TArray<FSimPos> FullPath;
		if (!Map.GetPath(FSimPathMap::SpotAt(Goal), FullPath))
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
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Unit);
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
				// Movement cards to a tile: only to get into reach of someone (tuning pass 3: Shadowstep's Hidden
				// made any tile look worth it, so the Assassin teleported to the first tile listed), and never
				// ahead of the front line for Exploit Opening heroes.
				if (bMovementCards && Option.Tile.IsSet()
					&& (!Profile.IsValid() || !PickWeakestTarget(State, Profile, Unit, Option.Tile) || !AIOpenerMayStandOn(State, Unit, Option.Tile)))
				{
					continue;
				}
				const double Value = SimCards::EstimateValue(State, Content, Unit, *Card, Option);
				if (SimCards::ValueBeats(Value, InOutBestValue))
				{
					InOutBestValue = Value;
					OutCommand = FSimCommand::MakePlayCard(Unit.Id, CardId, Option.TargetId, Option.Tile, Option.Picks);
					bFound = true;
				}
			}
		}
		return bFound;
	}
}

namespace
{
	/** Gap from Unit, standing at Tile, to the nearest living enemy of Unit (AIFar with none left). */
	double AINearestEnemyDistance(const FSimState& State, const FSimUnit& Unit, const FSimPos& Tile)
	{
		double Best = AIFar;
		for (const FSimUnit& Other : State.Units)
		{
			if (Other.IsAlive() && Other.Team != Unit.Team && Other.Team != ESimTeam::Neutral)
			{
				Best = FMath::Min(Best, SimGeo::GapFrom(Unit, Tile, Other));
			}
		}
		return Best;
	}

	/**
	 * A quick or bonus movement card played for what it carries (Misty Step's images, Arcane Stride's draw, Swift
	 * Mercy's heal), to a tile that still has someone to attack. Shooters and casters only take tiles that aren't next
	 * to an enemy and aren't closer to one; everyone else the shortest step that keeps a target.
	 */
	bool PickRiderMoveCard(const FSimState& State, const FSimContent& Content, const FSimUnit& Unit, FSimCommand& OutCommand)
	{
		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Unit);
		const double NearestNow = AINearestEnemyDistance(State, Unit, Unit.Position);
		double BestValue = AIMinCardValue;
		double BestStep = AIFar;
		bool bFound = false;
		FString Ignored;
		for (const FName CardId : Unit.Hand)
		{
			const FSimCardDef* Card = Content.FindCard(CardId);
			if (!Card || !Card->HasEffect(ESimEffectType::Move) || Card->Slot == ESimCardSlot::Primary
				|| !SimCards::CanPlayNow(State, Content, Unit, *Card, Ignored))
			{
				continue;
			}
			TArray<FSimCardTargetOption> Options;
			SimCards::ListTargets(State, Content, Unit, *Card, Options);
			for (const FSimCardTargetOption& Option : Options)
			{
				if (!Option.Tile.IsSet() || !PickWeakestTarget(State, Profile, Unit, Option.Tile) || !AIOpenerMayStandOn(State, Unit, Option.Tile))
				{
					continue;
				}
				if (Profile.bRanged)
				{
					FSimUnit There = Unit;
					There.Position = Option.Tile;
					if (SimCombatMath::IsEngaged(State, There) || AINearestEnemyDistance(State, Unit, Option.Tile) < FMath::Min(NearestNow, SimGeo::Tiles(4)) - SimGeo::Epsilon)
					{
						continue;
					}
				}
				const double Value = SimCards::EstimateValue(State, Content, Unit, *Card, Option);
				const double Step = SimGeo::Distance(Unit.Position, Option.Tile);
				if (SimCards::ValueBeats(Value, BestValue) || (bFound && FMath::Abs(Value - BestValue) < 1.e-6 && Step < BestStep - SimGeo::Epsilon))
				{
					BestValue = FMath::Max(Value, BestValue);
					BestStep = Step;
					OutCommand = FSimCommand::MakePlayCard(Unit.Id, CardId, Option.TargetId, Option.Tile, Option.Picks);
					bFound = true;
				}
			}
		}
		return bFound;
	}

	/** Cheapest path (within this turn's movement) to a tile where CanActFrom holds. */
	bool AIIntentPathTo(const FSimState& State, const FSimUnit& Unit, TFunctionRef<bool(const FSimPos&)> CanActFrom, TArray<FSimPos>& OutPath)
	{
		OutPath.Reset();
		if (Unit.Budget.MoveLeft <= SimGeo::Epsilon)
		{
			return false;
		}
		FSimPathMap Map;
		SimPathfinding::BuildPathMap(State, Unit, Unit.Budget.MoveLeft, Map);
		TArray<FIntPoint> Nodes;
		Map.Spots.GenerateKeyArray(Nodes);

		FIntPoint Best(-1, -1);
		double BestCost = AIFar;
		for (const FIntPoint& Node : Nodes)
		{
			const FSimPos Spot = FSimPathMap::SpotAt(Node);
			if (Spot == Unit.Position || !SimPathfinding::CanEndOn(State, Unit, Spot))
			{
				continue;
			}
			const double Cost = Map.Spots.FindRef(Node);
			const bool bBetter = Cost < BestCost - SimGeo::Epsilon || (FMath::Abs(Cost - BestCost) <= SimGeo::Epsilon && AISpotBefore(Node, Best));
			if (bBetter && Cost <= Unit.Budget.MoveLeft + SimGeo::Epsilon && CanActFrom(Spot))
			{
				Best = Node;
				BestCost = Cost;
			}
		}
		if (Best.X < 0)
		{
			return false;
		}
		TArray<FSimPos> FullPath;
		if (!Map.GetPath(FSimPathMap::SpotAt(Best), FullPath))
		{
			return false;
		}
		TrimPathToBudget(State, Unit, FullPath, OutPath);
		return OutPath.Num() > 0 && OutPath.Last() == FSimPathMap::SpotAt(Best);
	}

	/**
	 * Collision combat: a shooter's basic attack from Tile (its pick of target there and the expected harm, aim error,
	 * cover, jink and bodies on the line counted). bSteadied: as if it had Steadied. 0 with nobody to shoot.
	 */
	double AIShotValueFrom(const FSimState& State, const FSimContent& Content, const FSimAttackProfile& Profile, const FSimUnit& Unit,
		const FSimPos& Tile, bool bSteadied)
	{
		FSimUnit There = Unit;
		There.Position = Tile;
		// Walking there spends the move (no Steady Aim bonus, no Steadying after).
		There.Budget.bMovedThisTurn = Unit.Budget.bMovedThisTurn || !(Tile == Unit.Position);
		There.Budget.bSteadied = bSteadied && !There.Budget.bMovedThisTurn;
		const FSimUnit* Target = AIPickAttackTarget(State, Content, Profile, There, Tile);
		return Target ? SimCards::EstimateBasicAttack(State, Content, There, *Target) : 0.0;
	}

	/**
	 * Collision combat: a shooter that hasn't moved yet looks over the tiles this turn's movement reaches for a clearly
	 * better shot (closer, out of cover's shadow, a clear line past bodies). It never steps next to an enemy, nor nearer
	 * the nearest one than AIShooterKeepAway unless it already stands nearer. bCanSteady: it could Steady here instead
	 * (worth comparing, since Steadying gives up the move). True with the path to take.
	 */
	bool AIShooterReposition(const FSimState& State, const FSimContent& Content, const FSimAttackProfile& Profile, const FSimUnit& Unit,
		bool bCanSteady, TArray<FSimPos>& OutPath)
	{
		OutPath.Reset();
		if (Unit.Budget.MoveLeft <= SimGeo::Epsilon || Unit.Budget.bMovedThisTurn)
		{
			return false;
		}
		const double Here = FMath::Max(AIShotValueFrom(State, Content, Profile, Unit, Unit.Position, false),
			bCanSteady ? AIShotValueFrom(State, Content, Profile, Unit, Unit.Position, true) : 0.0);
		const double KeepAway = FMath::Min(AINearestEnemyDistance(State, Unit, Unit.Position), SimFormulas::AIShooterKeepAway);

		FSimPathMap Map;
		SimPathfinding::BuildPathMap(State, Unit, Unit.Budget.MoveLeft, Map);
		TArray<FIntPoint> Nodes;
		Map.Spots.GenerateKeyArray(Nodes);
		FIntPoint Best(-1, -1);
		// Someone who could Steady here gives up a surer shot and Steady Aim's bonus by walking: it wants more. A shot that
		// would go into a friend's back counts as none (its value is negative, and scaling that would lower the bar).
		double BestValue = FMath::Max(0.0, Here) * (bCanSteady ? SimFormulas::AIShooterSteadyMoveGain : SimFormulas::AIShooterMoveGain)
			+ SimFormulas::AIShooterMoveMargin;
		double BestCost = AIFar;
		for (const FIntPoint& Node : Nodes)
		{
			const FSimPos Pos = FSimPathMap::SpotAt(Node);
			const double Cost = Map.Spots.FindRef(Node);
			if (Pos == Unit.Position || Cost > Unit.Budget.MoveLeft + SimGeo::Epsilon || !SimPathfinding::CanEndOn(State, Unit, Pos)
				|| AINearestEnemyDistance(State, Unit, Pos) < KeepAway - SimGeo::Epsilon)
			{
				continue;
			}
			FSimUnit There = Unit;
			There.Position = Pos;
			if (SimCombatMath::IsEngaged(State, There))
			{
				continue;
			}
			const double Value = AIShotValueFrom(State, Content, Profile, Unit, Pos, false);
			if (Value > BestValue + 1.e-6 || (Best.X >= 0 && FMath::Abs(Value - BestValue) <= 1.e-6
				&& (Cost < BestCost - SimGeo::Epsilon || (FMath::Abs(Cost - BestCost) <= SimGeo::Epsilon && AISpotBefore(Node, Best)))))
			{
				Best = Node;
				BestValue = Value;
				BestCost = Cost;
			}
		}
		if (Best.X < 0)
		{
			return false;
		}
		// Path map nodes are half-metre stand spots (SpotAt), not tiles: FSimPos(Node) read the node as a tile, so the goal
		// was a different point and this never moved anyone (AI pass, Marksman).
		const FSimPos Goal = FSimPathMap::SpotAt(Best);
		TArray<FSimPos> FullPath;
		if (!Map.GetPath(Goal, FullPath))
		{
			return false;
		}
		TrimPathToBudget(State, Unit, FullPath, OutPath);
		return OutPath.Num() > 0 && OutPath.Last() == Goal;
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

		// Taunted by someone other than the planned target: walk into reach of the taunter if this turn's
		// movement gets there, and once in reach leave it to the usual logic, which attacks the taunter.
		if (const FSimUnit* Taunter = State.FindUnit(SimCombatMath::GetTauntSourceId(State, Unit)))
		{
			const FSimAttackProfile TauntProfile = SimCombatMath::GetAttackProfile(Content, Unit);
			if (TauntProfile.IsValid() && (!bTargetAlive || Taunter->Id != Target->Id))
			{
				if (SimCombatMath::CanAttackFrom(State, TauntProfile, Unit, Unit.Position, *Taunter))
				{
					return false;
				}
				TArray<FSimPos> TauntPath;
				if (Unit.Budget.MoveLeft > SimGeo::Epsilon && AIIntentPathTo(State, Unit,
					[&](const FSimPos& Tile) { return SimCombatMath::CanAttackFrom(State, TauntProfile, Unit, Tile, *Taunter); }, TauntPath))
				{
					OutCommand = FSimCommand::MakeMove(Unit.Id, TauntPath);
					return true;
				}
			}
		}

		if (Intent.IsBasicAttack())
		{
			const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Unit);
			if (!Profile.IsValid() || !bTargetAlive || !AINotices(Unit, *Target))
			{
				return false; // gone, or Hidden since the plan was made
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
			TArray<FSimPos> Path;
			if (AIIntentPathTo(State, Unit, [&](const FSimPos& Tile) { return SimCombatMath::CanAttackFrom(State, Profile, Unit, Tile, *Target); }, Path))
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
				double BestDistance = AIFar;
				TArray<FIntPoint> Nodes;
				Map.Spots.GenerateKeyArray(Nodes);
				for (const FIntPoint& Node : Nodes)
				{
					const FSimPos Spot = FSimPathMap::SpotAt(Node);
					const double Distance = SimGeo::GapFrom(Unit, Spot, *Target);
					if (SimPathfinding::CanEndOn(State, Unit, Spot)
						&& (Distance < BestDistance - SimGeo::Epsilon || (FMath::Abs(Distance - BestDistance) <= SimGeo::Epsilon && AISpotBefore(Node, Goal))))
					{
						BestDistance = Distance;
						Goal = Node;
					}
				}
				TArray<FSimPos> FullPath;
				if (Goal.X >= 0 && BestDistance < SimGeo::Gap(Unit, *Target) - SimGeo::Epsilon && Map.GetPath(FSimPathMap::SpotAt(Goal), FullPath))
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
			if (!SimCards::ValueBeats(SimCards::EstimateValue(State, Content, Unit, *Card, Option), AIMinCardValue - 2.e-6))
			{
				return false; // e.g. Whirlwind with nobody left next to us
			}
			OutCommand = FSimCommand::MakePlayCard(Unit.Id, Card->Id, Unit.Id);
			return true;
		}

		// As planned, from here.
		if (bTargetAlive && SimCards::ValidateTarget(State, Content, Unit, *Card, Target->Id, FSimPos::Unset(), Ignored))
		{
			OutCommand = FSimCommand::MakePlayCard(Unit.Id, Card->Id, Target->Id);
			return true;
		}

		// As planned, after walking into range.
		TArray<FSimPos> Path;
		if (bTargetAlive && AIIntentPathTo(State, Unit, [&](const FSimPos& Tile)
			{
				FSimUnit Probe = Unit;
				Probe.Position = Tile;
				FString ProbeError;
				return SimCards::ValidateTarget(State, Content, Probe, *Card, Target->Id, FSimPos::Unset(), ProbeError);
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
			if (SimCards::ValueBeats(Value, BestValue))
			{
				BestValue = Value;
				OutCommand = FSimCommand::MakePlayCard(Unit.Id, Card->Id, Option.TargetId, Option.Tile, Option.Picks);
				bFound = true;
			}
		}
		return bFound;
	}
}

namespace
{
	/** How far away (metres, edge to edge) an enemy still counts as a threat for Arcane Ward: a move and a 9 m shot, roughly. */
	constexpr double AIWardThreatRange = 12.0;

	/** The unit's first usable basic action with an effect of this type, or null. */
	const FSimCardDef* AIFindBasicAction(const FSimState& State, const FSimContent& Content, const FSimUnit& Unit, ESimEffectType Type)
	{
		for (const FName ActionId : Unit.BasicActions)
		{
			// Foretell needs a heal card picked for it (its own step, 0c'''a); it's never a generic pick.
			if (ActionId == FName(SimFormulas::ForetellCardId))
			{
				continue;
			}
			const FSimCardDef* Action = Content.FindCard(ActionId);
			FString Error;
			if (Action && Action->Effects.ContainsByPredicate([Type](const FSimCardEffect& Effect) { return Effect.Type == Type; })
				&& SimCards::CanUseBasicAction(State, Content, Unit, *Action, Error))
			{
				return Action;
			}
		}
		return nullptr;
	}

	bool AIEnemyWithin(const FSimState& State, const FSimUnit& Unit, double Range)
	{
		return State.Units.ContainsByPredicate([&Unit, Range](const FSimUnit& Other)
		{
			return Other.IsAlive() && Other.Team != Unit.Team && Other.Team != ESimTeam::Neutral
				&& SimGeo::Within(SimGeo::Gap(Other, Unit), Range);
		});
	}

	/** Mana the Magus keeps back for Shield on the enemy turns (0 for anyone without the reaction). */
	int32 AIShieldReserve(const FSimUnit& Unit)
	{
		return Unit.HasReaction(ESimReaction::Shield) && Unit.Path != ESimPath::WildMagic ? SimFormulas::ShieldManaCost : 0;
	}

	/** Overchannel and Righteous Smite: how much to empower the chosen command with. */
	void AIApplyEmpower(const FSimState& State, const FSimContent& Content, const FSimUnit& Unit, FSimCommand& Command)
	{
		if (Unit.Budget.bPathBonusUsed)
		{
			return;
		}
		const FSimCardDef* Card = Command.Type == ESimCommandType::PlayCard ? Content.FindCard(Command.CardId) : nullptr;

		if (Unit.Path == ESimPath::Overchannel && Card)
		{
			// Everything it can spare, keeping enough Mana to Shield on the enemy turns.
			const int32 Dice = SimCards::OverchannelDice(State, Unit, *Card, SimFormulas::OverchannelCap(Unit.Level), false);
			const int32 Spare = Unit.ResourceCurrent - FMath::Max(0, Card->Cost) - AIShieldReserve(Unit);
			Command.Empower = FMath::Clamp(Spare, 0, Dice);
			return;
		}

		if (Unit.Path == ESimPath::RighteousSmite)
		{
			const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, Unit);
			const bool bMeleeAttack = Profile.IsValid() && !Profile.bRanged
				&& (Command.Type == ESimCommandType::Attack
					|| (Card && Card->IsAttack() && !Card->Tags.Contains(FName(TEXT("Spell")))));
			if (!bMeleeAttack)
			{
				return;
			}
			// Keep enough Faith for the cheapest other Faith card still in hand.
			int32 Reserve = 0;
			for (const FName CardId : Unit.Hand)
			{
				const FSimCardDef* Other = Content.FindCard(CardId);
				if (Other && Other != Card && Other->Cost > 0 && Other->Resource == Unit.Resource)
				{
					Reserve = Reserve == 0 ? Other->Cost : FMath::Min(Reserve, Other->Cost);
				}
			}
			const int32 Spare = Unit.ResourceCurrent - (Card ? FMath::Max(0, Card->Cost) : 0) - Reserve;
			Command.Empower = FMath::Clamp(Spare, 0, SimFormulas::PathEmpowerCap(Unit.Level));
		}
	}
}

namespace
{
	/** Backline healers (the Oracle, the Godtouched): they keep out of melee and within heal reach of the front line. */
	bool AIIsBacklineHealer(const FSimUnit& Unit)
	{
		return Unit.Path == ESimPath::Forewarn || Unit.bHolySurge;
	}

	/**
	 * Backline position: a reachable tile (or the current one) no enemy stands next to, within AIBacklineReach of
	 * the party's front-liner (its most armored ally, nearest on a tie), and as far from enemies as that allows.
	 * False when the current tile is already the best.
	 */
	bool AIBacklineMove(const FSimState& State, const FSimUnit& Unit, FSimCommand& OutCommand)
	{
		/** Metres from the front-liner the healer is happy to stand. */
		constexpr double AIBacklineReach = 4.5;
		const FSimUnit* Anchor = nullptr;
		for (const FSimUnit& Ally : State.Units)
		{
			if (Ally.Id == Unit.Id || Ally.Team != Unit.Team || !Ally.IsAlive() || Ally.bIllusion)
			{
				continue;
			}
			if (!Anchor || Ally.GetArmor() > Anchor->GetArmor()
				|| (Ally.GetArmor() == Anchor->GetArmor() && SimGeo::Gap(Ally, Unit) < SimGeo::Gap(*Anchor, Unit) - SimGeo::Epsilon))
			{
				Anchor = &Ally;
			}
		}
		// Scored in old tiles (metres / 1.5) so the weights read as before.
		auto Score = [&](const FSimPos& Tile, double Cost)
		{
			double NearestEnemy = 99.0;
			for (const FSimUnit& Enemy : State.Units)
			{
				if (Enemy.IsAlive() && Enemy.Team != Unit.Team && Enemy.Team != ESimTeam::Neutral && !Enemy.bIllusion)
				{
					NearestEnemy = FMath::Min(NearestEnemy, SimGeo::GapFrom(Unit, Tile, Enemy));
				}
			}
			double Value = SimGeo::Within(NearestEnemy, SimGeo::MeleeReach) ? -1000.0 : 2.0 * FMath::Min(NearestEnemy / SimGeo::TileSize, 5.0);
			if (Anchor)
			{
				Value -= 10.0 * FMath::Max(0.0, SimGeo::GapFrom(Unit, Tile, *Anchor) - AIBacklineReach) / SimGeo::TileSize;
			}
			return Value - 0.1 * Cost / SimGeo::TileSize;
		};
		FSimPathMap Map;
		SimPathfinding::BuildPathMap(State, Unit, Unit.Budget.MoveLeft, Map);
		double Best = Score(Unit.Position, 0.0);
		bool bMove = false;
		FIntPoint BestNode(-1, -1);
		TArray<FIntPoint> Nodes;
		Map.Spots.GenerateKeyArray(Nodes);
		Nodes.Sort([](const FIntPoint& A, const FIntPoint& B) { return AISpotBefore(A, B); });
		for (const FIntPoint& Node : Nodes)
		{
			const FSimPos Spot = FSimPathMap::SpotAt(Node);
			if (Spot == Unit.Position || !SimPathfinding::CanEndOn(State, Unit, Spot))
			{
				continue;
			}
			const double Value = Score(Spot, Map.Spots.FindRef(Node));
			// Ties keep the earlier spot; compare like ValueBeats so every compiler picks the same one.
			if (SimCards::ValueBeats(Value, Best))
			{
				Best = Value;
				BestNode = Node;
				bMove = true;
			}
		}
		TArray<FSimPos> Path;
		if (!bMove || !Map.GetPath(FSimPathMap::SpotAt(BestNode), Path) || Path.Num() == 0)
		{
			return false;
		}
		OutCommand = FSimCommand::MakeMove(Unit.Id, Path);
		return true;
	}
}

FSimCommand FSimBasicAI::ChooseCommand(const FSimState& State, const FSimContent& Content, int32 UnitId)
{
	FSimCommand Command = ChooseBaseCommand(State, Content, UnitId);
	const FSimUnit* Unit = State.FindUnit(UnitId);
	if (Unit && (Command.Type == ESimCommandType::Attack || Command.Type == ESimCommandType::PlayCard))
	{
		AIApplyEmpower(State, Content, *Unit, Command);
	}
	return Command;
}

FSimCommand FSimBasicAI::ChooseBaseCommand(const FSimState& State, const FSimContent& Content, int32 UnitId)
{
	const FSimUnit* Unit = State.FindUnit(UnitId);
	if (!Unit || !Unit->IsAlive())
	{
		return FSimCommand::MakeEndTurn(UnitId);
	}

	// Charmed or Confused: walk to the forced target and attack it, nothing else.
	if (Unit->Budget.bForcedTurn)
	{
		const FSimAttackProfile ForcedProfile = SimCombatMath::GetAttackProfile(Content, *Unit);
		const FSimUnit* Forced = State.FindUnit(Unit->Budget.ForcedTargetId);
		if (Forced && Forced->IsAlive() && !Unit->Budget.bPrimaryUsed && ForcedProfile.IsValid())
		{
			if (SimCombatMath::CanAttackFrom(State, ForcedProfile, *Unit, Unit->Position, *Forced))
			{
				return FSimCommand::MakeAttack(UnitId, Forced->Id);
			}
			TArray<FSimPos> ForcedPath;
			if (Unit->Budget.MoveLeft > SimGeo::Epsilon && FindApproachPath(State, ForcedProfile, *Unit, ForcedPath))
			{
				return FSimCommand::MakeMove(UnitId, ForcedPath);
			}
		}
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

	// 0a''. Collision combat: a shooter with a clearly better shot a walk away (closer, past cover or bodies) takes it
	// first, unless Steadying where it stands is as good.
	const FSimCardDef* Steady = Unit->BasicActions.Contains(FName(SimFormulas::SteadyCardId)) ? Content.FindCard(FName(SimFormulas::SteadyCardId)) : nullptr;
	FString SteadyWhy;
	const bool bCanSteady = Steady && SimCards::CanUseBasicAction(State, Content, *Unit, *Steady, SteadyWhy);
	if (bCanStillAttack && Profile.bRanged && !SimCombatMath::IsEngaged(State, *Unit) && !Unit->Budget.bForcedTurn)
	{
		TArray<FSimPos> Path;
		if (AIShooterReposition(State, Content, Profile, *Unit, bCanSteady, Path))
		{
			return FSimCommand::MakeMove(UnitId, Path);
		}
	}

	// 0a'. Steady (the Marksman): with a shot to take from where it stands and nobody in its face, give up the move to
	// steady the aim before shooting.
	if (bCanStillAttack && Profile.bRanged && Steady && !SimCombatMath::IsEngaged(State, *Unit))
	{
		// Only with a shot worth taking from here: a line screened by a friend is no reason to give up the move (AI pass:
		// it steadied, then put its arrows into the Mender's back for the rest of the fight).
		if (bCanSteady && AIShotValueFrom(State, Content, Profile, *Unit, Unit->Position, true) >= AIMinCardValue)
		{
			return FSimCommand::MakeBasicAction(UnitId, Steady->Id, UnitId);
		}
	}

	// 0a. Focus (a basic action that refills the resource): as soon as there is room for it, so this
	// turn's spells can use it.
	if (Unit->ResourceCurrent < Unit->ResourceMax)
	{
		if (const FSimCardDef* Focus = AIFindBasicAction(State, Content, *Unit, ESimEffectType::GainResource))
		{
			return FSimCommand::MakeBasicAction(UnitId, Focus->Id, UnitId);
		}
	}

	// 0b'. Godtouched triage (batch 4): with an ally below AITriagePercent of its HP, the best heal it has, a hand card
	// or Sudden Grace, before anything else.
	if (Unit->bHolySurge)
	{
		constexpr int32 AITriagePercent = 70;
		bool bAllyHurt = false;
		for (const FSimUnit& Ally : State.Units)
		{
			bAllyHurt |= Ally.IsAlive() && Ally.Team == Unit->Team && !Ally.bIllusion && Ally.HP * 100 < Ally.Stats.MaxHP * AITriagePercent;
		}
		if (bAllyHurt)
		{
			double BestHeal = AIMinCardValue;
			FSimCommand Heal;
			auto IsAllyHeal = [](const FSimCardDef& Card)
			{
				return Card.Effects.ContainsByPredicate([&Card](const FSimCardEffect& Effect)
				{
					return Effect.Type == ESimEffectType::Heal && (Effect.Who == ESimEffectWho::AlliesNearSelf
						|| (Effect.Who == ESimEffectWho::Target && Card.Target != ESimCardTarget::Self && Card.Target != ESimCardTarget::Enemy));
				});
			};
			auto Consider = [&](const FSimCardDef& Card, FName PlayId, bool bBasic)
			{
				TArray<FSimCardTargetOption> Options;
				SimCards::ListTargets(State, Content, *Unit, Card, Options);
				for (const FSimCardTargetOption& Option : Options)
				{
					const FSimUnit* Aim = State.FindUnit(Option.TargetId);
					if (Card.Target == ESimCardTarget::Any && (!Aim || Aim->Team != Unit->Team))
					{
						continue; // Sudden Grace: the heal half
					}
					const double Value = SimCards::EstimateValue(State, Content, *Unit, Card, Option);
					if (SimCards::ValueBeats(Value, BestHeal))
					{
						BestHeal = Value;
						Heal = bBasic ? FSimCommand::MakeBasicAction(UnitId, PlayId, Option.TargetId, Option.Tile)
							: FSimCommand::MakePlayCard(UnitId, PlayId, Option.TargetId, Option.Tile, Option.Picks);
					}
				}
			};
			for (const FName CardId : Unit->Hand)
			{
				const FSimCardDef* Card = Content.FindCard(CardId);
				FString Why;
				if (Card && IsAllyHeal(*Card) && SimCards::CanPlayNow(State, Content, *Unit, *Card, Why))
				{
					Consider(*Card, CardId, false);
				}
			}
			const FSimCardDef* Grace = Content.FindCard(FName(SimFormulas::SuddenGraceCardId));
			FString GraceWhy;
			if (Grace && Unit->BasicActions.Contains(Grace->Id) && SimCards::CanUseBasicAction(State, Content, *Unit, *Grace, GraceWhy))
			{
				Consider(*Grace, Grace->Id, true);
			}
			if (BestHeal > AIMinCardValue)
			{
				return Heal;
			}
		}
	}

	// 0c. Mending Word (the Mender's basic heal, a quick action): on the ally in range missing the most HP, once
	// that ally is missing at least a full heal.
	if (const FSimCardDef* Mend = AIFindBasicAction(State, Content, *Unit, ESimEffectType::Heal))
	{
		const FSimCardEffect* HealEffect = Mend->Effects.FindByPredicate([](const FSimCardEffect& Effect) { return Effect.Type == ESimEffectType::Heal; });
		const int32 FullHeal = (HealEffect ? SimRange::Whole(HealEffect->Value.Max) : 0) + Unit->Attributes.Modifier(Unit->GoverningAttribute);
		// Redemption first: an ally downed this round or last round comes back (ValidateTarget allows only those).
		const FSimUnit* Best = nullptr;
		for (const FSimUnit& Ally : State.Units)
		{
			FString TargetError;
			if (Ally.Team != Unit->Team || !SimCards::ValidateTarget(State, Content, *Unit, *Mend, Ally.Id, FSimPos::Unset(), TargetError))
			{
				continue;
			}
			const int32 Missing = Ally.Stats.MaxHP - Ally.HP;
			const bool bDown = !Ally.IsAlive();
			const bool bBestDown = Best && !Best->IsAlive();
			if ((bDown || Missing >= FullHeal) && (!Best || (bDown && !bBestDown) || (bDown == bBestDown && Missing > Best->Stats.MaxHP - Best->HP)))
			{
				Best = &Ally;
			}
		}
		if (Best)
		{
			return FSimCommand::MakeBasicAction(UnitId, Mend->Id, Best->Id);
		}
	}

	// 0d. A shooter or caster stuck in melee: a movement card that gets clear first (Disengage, Blink), then shoot.
	if (bCanStillAttack && Profile.bRanged && SimCombatMath::IsEngaged(State, *Unit))
	{
		double EscapeValue = AIMinCardValue;
		FSimCommand Escape;
		if (PickBestCard(State, Content, *Unit, true, EscapeValue, Escape))
		{
			return Escape;
		}
	}

	// 0b. Exploit Opening: already in reach but without an opening? Slip round behind first if this turn's
	// movement gets there (staying adjacent doesn't provoke).
	if (bCanStillAttack && Unit->Path == ESimPath::ExploitOpening && Unit->Budget.MoveLeft > SimGeo::Epsilon)
	{
		const FSimUnit* Here = PickWeakestTarget(State, Profile, *Unit, Unit->Position);
		if (Here && !AIWantsOpening(State, *Unit, *Here, Unit->Position))
		{
			// Bounded (AI pass): only a flank no more enemies can swing at than where it stands; else strike from here.
			const int32 ThreatsHere = AIThreatsAt(State, *Unit, Unit->Position);
			TArray<FSimPos> Path;
			if (AIIntentPathTo(State, *Unit, [&](const FSimPos& Tile)
				{
					const FSimUnit* There = PickWeakestTarget(State, Profile, *Unit, Tile);
					return There && AIWantsOpening(State, *Unit, *There, Tile) && AIOpenerMayStandOn(State, *Unit, Tile)
						&& AIFlankRiskOk(State, *Unit, Tile, ThreatsHere);
				}, Path))
			{
				return FSimCommand::MakeMove(UnitId, Path);
			}
		}
	}

	// 0c. Protective Instinct: Taunting Throw (no slot) at whoever is worth pulling. Near the Fury cap or
	// with nothing else to spend it on, any decent throw; otherwise only to pull an enemy off a softer ally.
	if (Unit->Path == ESimPath::ProtectiveInstinct)
	{
		FString FuryError;
		const FSimCardDef* Throw = Content.FindCard(FName(SimFormulas::TauntingThrowCardId));
		if (Throw && SimCombat::CanUseFuryAction(*Unit, FuryError))
		{
			const double Needed = AIWantsFuryAction(Content, *Unit) ? AIMinCardValue : AIThrowPullValue;
			TArray<FSimCardTargetOption> Options;
			SimCards::ListTargets(State, Content, *Unit, *Throw, Options);
			double BestThrow = Needed;
			int32 ThrowTarget = INDEX_NONE;
			for (const FSimCardTargetOption& Option : Options)
			{
				FString TargetError;
				const double Value = SimCards::EstimateValue(State, Content, *Unit, *Throw, Option);
				if (SimCards::ValueBeats(Value, BestThrow) && SimCards::ValidateTarget(State, Content, *Unit, *Throw, Option.TargetId, FSimPos::Unset(), TargetError))
				{
					BestThrow = Value;
					ThrowTarget = Option.TargetId;
				}
			}
			if (ThrowTarget != INDEX_NONE)
			{
				return FSimCommand::MakeFuryAction(UnitId, ThrowTarget);
			}
		}
	}

	// 0c'. Battle Command: Stand Fast (no slot) over the ally most likely to be hit: enemies whose plans aim at it or
	// that stand next to it. Worth more the softer the ally and the more enemies the taunt rider pulls. A bloodied
	// Warlord only covers a bloodied ally.
	if (Unit->Path == ESimPath::BattleCommand)
	{
		FString FuryError;
		const FSimCardDef* Press = Content.FindCard(FName(SimFormulas::StandFastCardId));
		if (Press && SimCombat::CanUseFuryAction(*Unit, FuryError))
		{
			const double Needed = AIWantsFuryAction(Content, *Unit) ? AIMinCardValue : AIPressValue;
			TArray<FSimCardTargetOption> Options;
			SimCards::ListTargets(State, Content, *Unit, *Press, Options);
			double BestPress = Needed;
			int32 PressTarget = INDEX_NONE;
			for (const FSimCardTargetOption& Option : Options)
			{
				const FSimUnit* Ally = State.FindUnit(Option.TargetId);
				FString TargetError;
				if (!Ally || Ally->HasStatus(ESimStatus::Covered) || (Unit->IsBloodied() && !Ally->IsBloodied()))
				{
					continue;
				}
				int32 Threats = 0;
				int32 Adjacent = 0;
				for (const FSimUnit& Enemy : State.Units)
				{
					if (!Enemy.IsAlive() || Enemy.Team == Unit->Team || Enemy.Team == ESimTeam::Neutral)
					{
						continue;
					}
					const FSimIntent* Plan = State.FindIntent(Enemy.Id);
					const bool bNext = SimGeo::Adjacent(Enemy, *Ally);
					Adjacent += bNext ? 1 : 0;
					Threats += (bNext || (Plan && Plan->IsPending() && Plan->TargetId == Ally->Id)) ? 1 : 0;
				}
				if (Threats == 0)
				{
					continue;
				}
				const bool bTaunts = SimGeo::Within(SimGeo::Gap(*Unit, *Ally), SimFormulas::StandFastTauntRange);
				const double Value = SimCards::EstimateValue(State, Content, *Unit, *Press, Option) * FMath::Min(Threats, 2)
					+ (bTaunts ? 1.5 * Adjacent : 0.0);
				if (SimCards::ValueBeats(Value, BestPress) && SimCards::ValidateTarget(State, Content, *Unit, *Press, Option.TargetId, FSimPos::Unset(), TargetError))
				{
					BestPress = Value;
					PressTarget = Option.TargetId;
				}
			}
			if (PressTarget != INDEX_NONE)
			{
				return FSimCommand::MakeFuryAction(UnitId, PressTarget);
			}
		}
	}

	// 0c''. Sleight: Filch (a quick action) from the adjacent enemy whose hand is worth most to empty, its planned
	// card first.
	if (const FSimCardDef* Filch = AIFindBasicAction(State, Content, *Unit, ESimEffectType::StealCard))
	{
		TArray<FSimCardTargetOption> Options;
		SimCards::ListTargets(State, Content, *Unit, *Filch, Options);
		double BestFilch = AIMinCardValue;
		int32 FilchTarget = INDEX_NONE;
		for (const FSimCardTargetOption& Option : Options)
		{
			FString TargetError;
			const double Value = SimCards::EstimateValue(State, Content, *Unit, *Filch, Option);
			if (SimCards::ValueBeats(Value, BestFilch) && SimCards::ValidateTarget(State, Content, *Unit, *Filch, Option.TargetId, FSimPos::Unset(), TargetError))
			{
				BestFilch = Value;
				FilchTarget = Option.TargetId;
			}
		}
		if (FilchTarget != INDEX_NONE)
		{
			return FSimCommand::MakeBasicAction(UnitId, Filch->Id, FilchTarget);
		}
	}

	// 0c'''a. Foretell (Oracle, a primary): while nobody is hurt, bank the best heal card in hand for the blow that would drop an ally.
	if (Unit->BasicActions.Contains(FName(SimFormulas::ForetellCardId)) && !Unit->Budget.bPrimaryUsed)
	{
		bool bAllyHurt = false;
		for (const FSimUnit& Ally : State.Units)
		{
			bAllyHurt |= Ally.IsAlive() && Ally.Team == Unit->Team && !Ally.bIllusion
				&& Ally.HP * 100 < Ally.Stats.MaxHP * SimFormulas::ForetellAIHealthyPercent;
		}
		const FSimCardDef* Foretell = Content.FindCard(FName(SimFormulas::ForetellCardId));
		FString Ignored;
		if (!bAllyHurt && Foretell && SimCards::CanUseBasicAction(State, Content, *Unit, *Foretell, Ignored))
		{
			const FSimCardDef* BestHeal = nullptr;
			FName BestHandId;
			double BestAverage = 0.0;
			for (const FName CardId : Unit->Hand)
			{
				const FSimCardDef* Card = Content.FindCard(CardId);
				FString Why;
				if (!Card || !SimCombat::CanForetell(*Unit, *Card, Why))
				{
					continue;
				}
				const FSimForetoldHeal Heal = SimCombat::MakeForetoldHeal(*Card);
				if (Heal.Value.Average() > BestAverage)
				{
					BestAverage = Heal.Value.Average();
					BestHeal = Card;
					BestHandId = CardId;
				}
			}
			if (BestHeal)
			{
				FSimCommand Bank = FSimCommand::MakeBasicAction(UnitId, Foretell->Id, UnitId);
				Bank.Discards.Add(BestHandId);
				return Bank;
			}
		}
	}

	// 0c'''. Forewarn: Augury (a quick action) for another omen while there is room for one, keeping Faith for a card.
	if (const FSimCardDef* Augury = AIFindBasicAction(State, Content, *Unit, ESimEffectType::GainOmen))
	{
		if (Unit->Omens.Num() < SimFormulas::OmenMax && Unit->ResourceCurrent >= Augury->Cost + AIAuguryFaithReserve)
		{
			return FSimCommand::MakeBasicAction(UnitId, Augury->Id, UnitId);
		}
	}

	// 0d. Haste (the Enchanter's basic support spell, a bonus action): on the ally an extra action helps most,
	// keeping Mana for Shield.
	if (const FSimCardDef* Haste = AIFindBasicAction(State, Content, *Unit, ESimEffectType::ApplyStatus))
	{
		if (Unit->ResourceCurrent >= Haste->Cost + AIShieldReserve(*Unit))
		{
			TArray<FSimCardTargetOption> Options;
			SimCards::ListTargets(State, Content, *Unit, *Haste, Options);
			double BestHaste = AIMinCardValue;
			int32 HasteTarget = INDEX_NONE;
			for (const FSimCardTargetOption& Option : Options)
			{
				FString TargetError;
				const double Value = SimCards::EstimateValue(State, Content, *Unit, *Haste, Option);
				if (SimCards::ValueBeats(Value, BestHaste) && SimCards::ValidateTarget(State, Content, *Unit, *Haste, Option.TargetId, FSimPos::Unset(), TargetError))
				{
					BestHaste = Value;
					HasteTarget = Option.TargetId;
				}
			}
			if (HasteTarget != INDEX_NONE)
			{
				return FSimCommand::MakeBasicAction(UnitId, Haste->Id, HasteTarget);
			}
		}
	}

	// 0e. Tempt Fate (the Sorcerer's once-a-fight reroll, a quick action): throw back the cards that are worth little
	// here (Sleep against a Boss, say) once there are two of them, or the whole hand when none of it is any use.
	const FSimCardDef* Tempt = Content.FindCard(FName(SimFormulas::TemptFateCardId));
	FString TemptError;
	if (Tempt && Unit->TurnsTaken >= 2 && Unit->BasicActions.Contains(Tempt->Id) && SimCards::CanUseBasicAction(State, Content, *Unit, *Tempt, TemptError))
	{
		TArray<FName> Weak;
		for (const FName CardId : Unit->Hand)
		{
			const FSimCardDef* Card = Content.FindCard(CardId);
			if (!Card)
			{
				continue;
			}
			double CardBest = 0.0;
			TArray<FSimCardTargetOption> CardOptions;
			SimCards::ListTargets(State, Content, *Unit, *Card, CardOptions);
			for (const FSimCardTargetOption& Option : CardOptions)
			{
				CardBest = FMath::Max(CardBest, SimCards::EstimateValue(State, Content, *Unit, *Card, Option));
			}
			if (CardBest < AISpikeDiscardBelow)
			{
				Weak.Add(CardId);
			}
		}
		if (Weak.Num() >= 2 || (Weak.Num() > 0 && Weak.Num() == Unit->Hand.Num()))
		{
			FSimCommand Reroll = FSimCommand::MakeBasicAction(UnitId, Tempt->Id, UnitId);
			Reroll.Discards = Weak;
			return Reroll;
		}
	}

	// 1. The best thing to do from here: the basic attack or a card (movement cards aside).
	double BestValue = AIMinCardValue;
	FSimCommand Best = FSimCommand::MakeEndTurn(UnitId);
	bool bHaveAction = false;

	if (bCanStillAttack)
	{
		// Not a blow that would likely land on a friend instead (its value is negative; AI pass: the Marksman shot allies
		// standing between it and the boss, round after round).
		const FSimUnit* Target = AIPickAttackTarget(State, Content, Profile, *Unit, Unit->Position);
		const double AttackValue = Target ? SimCards::EstimateBasicAttack(State, Content, *Unit, *Target) : 0.0;
		if (Target && AttackValue > 0.0)
		{
			BestValue = FMath::Max(BestValue, AttackValue);
			Best = FSimCommand::MakeAttack(UnitId, Target->Id);
			bHaveAction = true;
		}
	}
	bHaveAction |= PickBestCard(State, Content, *Unit, false, BestValue, Best);

	// 1b. Mind Spike (the Enchanter's cantrip, a primary basic action): the cards in hand that are worth least here
	// (Sleep against a Boss, say) go into it as extra dice.
	const FSimCardDef* Spike = Content.FindCard(FName(SimFormulas::MindSpikeCardId));
	FString SpikeError;
	if (Spike && Unit->BasicActions.Contains(Spike->Id) && SimCards::CanUseBasicAction(State, Content, *Unit, *Spike, SpikeError))
	{
		TArray<TPair<double, FName>> Weak;
		for (const FName CardId : Unit->Hand)
		{
			const FSimCardDef* Card = Content.FindCard(CardId);
			if (!Card)
			{
				continue;
			}
			double CardBest = 0.0;
			TArray<FSimCardTargetOption> CardOptions;
			SimCards::ListTargets(State, Content, *Unit, *Card, CardOptions);
			for (const FSimCardTargetOption& Option : CardOptions)
			{
				CardBest = FMath::Max(CardBest, SimCards::EstimateValue(State, Content, *Unit, *Card, Option));
			}
			if (CardBest < AISpikeDiscardBelow)
			{
				Weak.Add(TPair<double, FName>(CardBest, CardId));
			}
		}
		Weak.Sort([](const TPair<double, FName>& A, const TPair<double, FName>& B)
			{ return A.Key < B.Key || (A.Key == B.Key && A.Value.LexicalLess(B.Value)); });
		TArray<FName> Discards;
		double DiscardCost = 0.0;
		int32 ExtraDice = SimFormulas::CantripDice(Unit->Level) - 1;
		int32 ExtraFlat = 0;
		for (int32 Index = 0; Index < Weak.Num() && Index < SimFormulas::MindSpikeMaxDiscards; ++Index)
		{
			const FSimCardDef* Card = Content.FindCard(Weak[Index].Value);
			Discards.Add(Card->Id);
			DiscardCost += Weak[Index].Key;
			ExtraDice += SimFormulas::MindSpikeCardDice(Card->Cost);
			ExtraFlat += SimFormulas::MindSpikeTierBonus(Unit->CardTier(*Card));
		}
		const double BaseAverage = FMath::Max(1.0, 2.5 + Unit->Stats.DamageBonus);
		const double Scale = (BaseAverage + 2.5 * ExtraDice + ExtraFlat) / BaseAverage;
		TArray<FSimCardTargetOption> SpikeOptions;
		SimCards::ListTargets(State, Content, *Unit, *Spike, SpikeOptions);
		for (const FSimCardTargetOption& Option : SpikeOptions)
		{
			FString TargetError;
			const double Value = SimCards::EstimateValue(State, Content, *Unit, *Spike, Option) * Scale - DiscardCost;
			if (SimCards::ValueBeats(Value, BestValue) && SimCards::ValidateTarget(State, Content, *Unit, *Spike, Option.TargetId, FSimPos::Unset(), TargetError))
			{
				BestValue = Value;
				Best = FSimCommand::MakeBasicAction(UnitId, Spike->Id, Option.TargetId);
				Best.Discards = Discards;
				bHaveAction = true;
			}
		}
	}

	// 1c. Cantrips (primary basic actions: the Sorcerer's Chaotic Bolt or Sudden Grace, the Esper's Hurl): when nothing
	// in hand beats them.
	for (const TCHAR* const CantripId : { SimFormulas::ChaoticBoltCardId, SimFormulas::SuddenGraceCardId, SimFormulas::HurlCardId })
	{
	const FSimCardDef* Bolt = Content.FindCard(FName(CantripId));
	FString BoltError;
	if (Bolt && Unit->BasicActions.Contains(Bolt->Id) && SimCards::CanUseBasicAction(State, Content, *Unit, *Bolt, BoltError))
	{
		TArray<FSimCardTargetOption> BoltOptions;
		SimCards::ListTargets(State, Content, *Unit, *Bolt, BoltOptions);
		for (const FSimCardTargetOption& Option : BoltOptions)
		{
			FString TargetError;
			const double Value = SimCards::EstimateValue(State, Content, *Unit, *Bolt, Option);
			if (SimCards::ValueBeats(Value, BestValue) && SimCards::ValidateTarget(State, Content, *Unit, *Bolt, Option.TargetId, FSimPos::Unset(), TargetError))
			{
				BestValue = Value;
				Best = FSimCommand::MakeBasicAction(UnitId, Bolt->Id, Option.TargetId);
				bHaveAction = true;
			}
		}
	}
	}

	// 1c. A quick or bonus movement card worth playing for its rider, before the main action (not for Steady Aim,
	// which wants to stand still, or a unit that is already in melee and fights at range: 0d handles that).
	if (bHaveAction && bCanStillAttack && Unit->Path != ESimPath::SteadyAim)
	{
		FSimCommand RiderMove;
		if (PickRiderMoveCard(State, Content, *Unit, RiderMove))
		{
			return RiderMove;
		}
	}

	// 1d. A melee fighter about to throw something (Hurl Axe, Throwing Knife) from out of reach: walk in and swing
	// instead when the swing from there is worth at least as much.
	if (bHaveAction && Best.Type == ESimCommandType::PlayCard && !Profile.bRanged && Unit->Budget.MoveLeft > SimGeo::Epsilon
		&& !SimCombatMath::IsEngaged(State, *Unit) && !AIIsBacklineHealer(*Unit))
	{
		const FSimCardDef* Thrown = Content.FindCard(Best.CardId);
		TArray<FSimPos> InPath;
		if (Thrown && Thrown->Slot == ESimCardSlot::Primary && Thrown->RangeKind == ESimCardRange::Fixed && Thrown->Range > SimGeo::MeleeReach + SimGeo::Epsilon
			&& FindApproachPath(State, Profile, *Unit, InPath) && InPath.Num() > 0)
		{
			FSimUnit There = *Unit;
			There.Position = InPath.Last();
			const FSimUnit* Target = PickWeakestTarget(State, Profile, There, There.Position);
			if (Target && SimCards::EstimateBasicAttack(State, Content, There, *Target) >= BestValue)
			{
				return FSimCommand::MakeMove(UnitId, InPath);
			}
		}
	}

	if (bHaveAction)
	{
		// Reckless Impulse: arm Fury Strike first; the next call makes the attack.
		if (Best.Type == ESimCommandType::Attack && Unit->Path == ESimPath::RecklessImpulse && AIWantsFuryAction(Content, *Unit))
		{
			return FSimCommand::MakeFuryAction(UnitId);
		}
		return Best;
	}

	// 1e. A backline healer (the Oracle) doesn't walk in to swing: it takes a safe tile behind the front line instead,
	// however early its initiative puts it.
	if (AIIsBacklineHealer(*Unit))
	{
		FSimCommand Hold;
		if (Unit->Budget.MoveLeft > SimGeo::Epsilon && !Unit->HasStatus(ESimStatus::Rooted) && AIBacklineMove(State, *Unit, Hold))
		{
			return Hold;
		}
	}

	// 2. Walk to a tile we can attack from, if one is in reach this turn.
	TArray<FSimPos> Path;
	const bool bHavePath = !AIIsBacklineHealer(*Unit) && bCanStillAttack && Unit->Budget.MoveLeft > SimGeo::Epsilon && FindApproachPath(State, Profile, *Unit, Path);
	if (bHavePath && PickWeakestTarget(State, Profile, *Unit, Path.Last()))
	{
		return FSimCommand::MakeMove(UnitId, Path);
	}

	// 3. A movement card that gets us into position (Leap, Shadowstep).
	double BestMoveValue = AIMinCardValue;
	FSimCommand MoveCard;
	if (bCanStillAttack && !AIIsBacklineHealer(*Unit) && PickBestCard(State, Content, *Unit, true, BestMoveValue, MoveCard))
	{
		return MoveCard;
	}

	// 4. Otherwise close the distance.
	if (bHavePath)
	{
		return FSimCommand::MakeMove(UnitId, Path);
	}

	// 4b. Two loadouts (Sam 2026-12-02): out of movement and still nobody in reach of the usual weapon, the other one
	// (a Guardian's javelin, an Assassin's shortbow). Last, after walking in, so a frontliner keeps closing and holding
	// its place rather than hanging back to throw.
	if (bCanStillAttack && !AIIsBacklineHealer(*Unit))
	{
		const ESimLoadout Usual = SimCombatMath::PrimaryLoadout(Content, *Unit);
		const ESimLoadout Other = Usual == ESimLoadout::Melee ? ESimLoadout::Ranged : ESimLoadout::Melee;
		if (SimCombatMath::HasLoadout(Content, *Unit, Other))
		{
			const FSimAttackProfile OtherProfile = SimCombatMath::GetAttackProfile(Content, *Unit, Other);
			const FSimUnit* Taunter = State.FindUnit(SimCombatMath::GetTauntSourceId(State, *Unit));
			const FSimUnit* Target = (Taunter && SimCombatMath::CanAttackFrom(State, OtherProfile, *Unit, Unit->Position, *Taunter))
				? Taunter : PickWeakestTarget(State, OtherProfile, *Unit, Unit->Position);
			if (Target)
			{
				return FSimCommand::MakeAttack(UnitId, Target->Id, Other);
			}
		}
	}

	// 5. Arcane Ward (a basic action that Guards yourself) before ending the turn, with an enemy close
	// enough to reach it before the Guard wears off, and Mana left over for Shield.
	if (const FSimCardDef* Ward = AIFindBasicAction(State, Content, *Unit, ESimEffectType::Guard))
	{
		const bool bAffordable = Ward->Cost <= 0 || Unit->ResourceCurrent >= Ward->Cost + AIShieldReserve(*Unit);
		if (Ward->Target == ESimCardTarget::Self && bAffordable && AIEnemyWithin(State, *Unit, AIWardThreatRange))
		{
			return FSimCommand::MakeBasicAction(UnitId, Ward->Id, UnitId);
		}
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

	// Forewarn: spend an omen before an enemy's blow at our side, pushing its aim off.
	if (Decision.Window == ESimReactionWindow::AttackRolled)
	{
		const FSimUnit* Attacker = State.FindUnit(Decision.TriggerId);
		if (!Reactor || !Attacker || !Target || Decision.Options.Num() == 0)
		{
			return INDEX_NONE;
		}
		if (Attacker->Team == Reactor->Team)
		{
			// With Warding Prayer still to use, the Oracle keeps its reaction for defense.
			return Reactor->WardingPrayersLeft <= 0 ? 0 : INDEX_NONE;
		}
		// A minion's blow at a healthy ally isn't worth an omen.
		return (Attacker->Tier == ESimTier::Minion && !Target->IsBloodied()) ? INDEX_NONE : 0;
	}

	auto Priority = [&](const FSimReactionOption& Option) -> int32
	{
		switch (Option.Reaction)
		{
		case ESimReaction::WardingPrayer:     return 7;
		case ESimReaction::ProtectiveInstinct: return 6;
		case ESimReaction::Intercept:
		case ESimReaction::BodyBlock:
		{
			// Only step in for someone who needs it more than we do.
			const bool bWorthIt = Reactor && Target
				&& (Target->IsBloodied() || Target->Stats.Armor < Reactor->Stats.Armor)
				&& !Reactor->IsBloodied();
			return bWorthIt ? 5 : -1;
		}
		case ESimReaction::Parry:             return 4;
		case ESimReaction::ShieldOfFaith:     return 4;
		case ESimReaction::Dodge:             return 3;
		case ESimReaction::Shield:
			return (Reactor && (Reactor->IsBloodied() || Reactor->ResourceCurrent >= 3 || Reactor->Path == ESimPath::WildMagic)) ? 3 : -1;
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
