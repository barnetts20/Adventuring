// Adventuring - headless rules core.

#include "SimRules.h"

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
			if (!Other.IsAlive() || Other.Team == Mover.Team || Other.Team == ESimTeam::Neutral
				|| Other.Budget.bReactionUsed || Other.HasStatus(ESimStatus::Stunned))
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
		FSimUnit* Attacker = State.FindUnit(AttackerId);
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Attacker || !Target || !Attacker->IsAlive() || !Target->IsAlive())
		{
			return Outcome;
		}

		const FSimAttackProfile Profile = SimCombatMath::GetAttackProfile(Content, *Attacker);
		const int32 Accuracy = AttackAccuracy(State, Content, *Attacker, *Target, Mods);
		const bool bCover = Profile.bRanged && SimCombatMath::HasCover(State.Grid, Attacker->Position, Target->Position);
		const int32 Evasion = Target->Stats.Evasion + (bCover ? SimFormulas::HalfCoverEvasionBonus : 0);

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

		const int32 Raw = RollAttackDamage(Profile, Mods, Roll.bCrit, State.CombatRng);
		const int32 HPBefore = Target->HP;
		DealDamage(State, AttackerId, TargetId, Raw, Profile.Piercing + Mods.Piercing, false, Roll.bCrit, OutEvents);

		Target = State.FindUnit(TargetId);
		Outcome.HPLost = Target ? HPBefore - Target->HP : 0;
		Outcome.bDowned = Target && !Target->IsAlive();
		return Outcome;
	}

	void DealDamage(FSimState& State, int32 SourceId, int32 TargetId, int32 Raw, int32 Piercing, bool bDirect, bool bCrit, TArray<FSimEvent>& OutEvents)
	{
		FSimUnit* Target = State.FindUnit(TargetId);
		if (!Target || !Target->IsAlive())
		{
			return;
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

		if (Damage.bDowned)
		{
			Target->Statuses.Reset();
			Target->Guard = 0;
			OutEvents.Add(MakeEvent(State, ESimEventType::UnitDowned, SourceId, TargetId));
		}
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
			if (!Mover || !Mover->IsAlive())
			{
				break;
			}

			if (bProvoke)
			{
				TArray<int32> Attackers;
				CollectOpportunityAttackers(State, Content, *Mover, Mover->Position, Next, Attackers);
				for (const int32 AttackerId : Attackers)
				{
					FSimUnit* Attacker = State.FindUnit(AttackerId);
					Mover = State.FindUnit(MoverId);
					if (!Attacker || !Mover || !Mover->IsAlive())
					{
						break;
					}
					Attacker->Budget.bReactionUsed = true;
					OutEvents.Add(MakeEvent(State, ESimEventType::OpportunityAttack, AttackerId, MoverId));
					ResolveAttack(State, Content, AttackerId, MoverId, FSimAttackMods(), OutEvents);
				}
			}

			Mover = State.FindUnit(MoverId);
			if (!Mover || !Mover->IsAlive())
			{
				break;
			}

			if (bSpendMovement)
			{
				Mover->Budget.MoveLeft -= State.Grid.GetTile(Next).MoveCost();
			}
			Mover->Budget.bMovedThisTurn = true;
			Mover->Position = Next;
			++Steps;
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
