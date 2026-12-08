// Adventuring - headless rules core.

#include "SimCombat.h"

#include "Misc/ScopeExit.h"
#include "SimCardDefs.h"
#include "SimCards.h"
#include "SimCombatMath.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimGrid.h"
#include "SimIntents.h"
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
	bool BeginUnitTurn(FSimState& State, const FSimContent& Content, int32 UnitId, TArray<FSimEvent>& OutEvents)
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
			Unit->Budget.MoveLeft = Unit->Stats.Speed / 2.0;
		}
		if (Unit->HasStatus(ESimStatus::Hasted))
		{
			Unit->Budget.MoveLeft += SimFormulas::HasteMoveBonus;
			Unit->Budget.ExtraPrimaries = 1;
		}
		if (const FSimStatusInstance* Spur = Unit->FindStatus(ESimStatus::Spurred))
		{
			Unit->Budget.MoveLeft += FMath::Max(0, Spur->Magnitude);
		}
		if (Unit->HasStatus(ESimStatus::Rooted))
		{
			Unit->Budget.MoveLeft = 0.0;
		}
		// Charm: the nearest of its own allies (lowest id on ties). Confusion: anyone within its move and reach, at random.
		if (Unit->HasStatus(ESimStatus::Charmed) || Unit->HasStatus(ESimStatus::Confused))
		{
			const bool bCharmed = Unit->HasStatus(ESimStatus::Charmed);
			Unit->Budget.bForcedTurn = true;
			Unit->Budget.ForcedTargetId = INDEX_NONE;
			TArray<int32> Candidates;
			double Nearest = TNumericLimits<double>::Max();
			for (const FSimUnit& Other : State.Units)
			{
				if (!Other.IsAlive() || Other.Id == Unit->Id || Other.Team == ESimTeam::Neutral)
				{
					continue;
				}
				const double Gap = SimGeo::Gap(*Unit, Other);
				if (bCharmed && Other.Team == Unit->Team && Gap < Nearest - SimGeo::Epsilon)
				{
					Nearest = Gap;
					Unit->Budget.ForcedTargetId = Other.Id;
				}
				else if (!bCharmed && SimGeo::Within(Gap, Unit->Budget.MoveLeft + SimGeo::Tiles(2)))
				{
					Candidates.Add(Other.Id);
				}
			}
			if (!bCharmed && Candidates.Num() > 0)
			{
				Unit->Budget.ForcedTargetId = Candidates[State.CombatRng.RangeInclusive(0, Candidates.Num() - 1)];
			}
		}
		Unit->Guard = 0; // Brace and similar Guard last until the start of your next turn
		Unit->GuardCap = 0;
		// Stand Fast (Warlord): the cover it gave lasts until the start of its next turn.
		for (FSimUnit& Other : State.Units)
		{
			Other.Statuses.RemoveAll([UnitId](const FSimStatusInstance& Status) { return Status.Status == ESimStatus::Covered && Status.SourceId == UnitId; });
		}
		Unit = State.FindUnit(UnitId);
		Unit->BonusArmor = 0; // so does any bonus Armor
		Unit->ShieldWard = 0; // and Shield's ward

		++Unit->TurnsTaken;
		OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::TurnStarted, UnitId));

		if (Unit->ResourcePerTurn > 0)
		{
			SimRules::ChangeResource(State, UnitId, Unit->ResourcePerTurn, OutEvents);
		}
		if (Unit->Path == ESimPath::WildMagic)
		{
			SimRules::DrawCards(State, UnitId, SimFormulas::WildMagicManifestPerTurn, OutEvents);
			Unit = State.FindUnit(UnitId);
		}

		// Control that holds into a turn: one TurnUnderControl event per status (metrics), and Binding Weave
		// draws the Enchanter who applied it a card (once per turn start, a few times a round).
		Unit = State.FindUnit(UnitId);
		bool bWeavePaid = false;
		const TArray<FSimStatusInstance> HeldStatuses = Unit->Statuses;
		for (const FSimStatusInstance& Held : HeldStatuses)
		{
			const bool bControl = Held.Status == ESimStatus::Slowed || Held.Status == ESimStatus::Rooted || Held.Status == ESimStatus::Stunned
				|| Held.Status == ESimStatus::Silenced || Held.Status == ESimStatus::Marked || Held.Status == ESimStatus::Asleep
				|| Held.Status == ESimStatus::Polymorphed || Held.Status == ESimStatus::Dazzled || Held.Status == ESimStatus::Sapped
				|| Held.Status == ESimStatus::Charmed || Held.Status == ESimStatus::Confused;
			if (!bControl)
			{
				continue;
			}
			FSimEvent Control = SimRules::MakeEvent(State, ESimEventType::TurnUnderControl, Held.SourceId, UnitId);
			Control.Status = Held.Status;
			OutEvents.Add(Control);

			FSimUnit* Weaver = State.FindUnit(Held.SourceId);
			const FSimUnit* Bound = State.FindUnit(UnitId);
			if (!bWeavePaid && Weaver && Bound && Weaver->IsAlive() && Weaver->Path == ESimPath::BindingWeave
				&& Weaver->Team != Bound->Team && Weaver->WeaveGainsThisRound < SimFormulas::BindingWeavePerRound)
			{
				bWeavePaid = true;
				++Weaver->WeaveGainsThisRound;
				FSimEvent PathEvent = SimRules::MakeEvent(State, ESimEventType::PathTriggered, Weaver->Id, UnitId);
				PathEvent.Name = FName(SimEnums::ToString(ESimPath::BindingWeave));
				PathEvent.Value = 1;
				PathEvent.Status = Held.Status;
				OutEvents.Add(PathEvent);
				SimRules::DrawCards(State, Weaver->Id, 1, OutEvents);
			}
		}

		Unit = State.FindUnit(UnitId);
		if (const FSimStatusInstance* Frost = Unit->FindStatus(ESimStatus::Frostbitten))
		{
			const int32 Damage = SimCombatMath::TypedDamage(*Unit, ESimDamageKind::Frost, FMath::Max(1, Frost->Magnitude));
			SimRules::DealDamage(State, Frost->SourceId, UnitId, Damage, 0, true, false, OutEvents);
			Unit = State.FindUnit(UnitId);
			if (!Unit || !Unit->IsAlive())
			{
				return false;
			}
		}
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
		// Deck rework DoTs: Burning (Fire) and Atrophy (Psychic), like Frostbitten.
		static const TPair<ESimStatus, ESimDamageKind> DamageOverTime[] = {
			{ ESimStatus::Burning, ESimDamageKind::Fire }, { ESimStatus::Atrophy, ESimDamageKind::Psychic }, { ESimStatus::Seared, ESimDamageKind::Holy },
			{ ESimStatus::Bleeding, ESimDamageKind::Weapon } };
		for (const TPair<ESimStatus, ESimDamageKind>& Dot : DamageOverTime)
		{
			if (const FSimStatusInstance* Ticking = Unit->FindStatus(Dot.Key))
			{
				const int32 Damage = SimCombatMath::TypedDamage(*Unit, Dot.Value, FMath::Max(1, Ticking->Magnitude));
				SimRules::DealDamage(State, Ticking->SourceId, UnitId, Damage, 0, true, false, OutEvents);
				Unit = State.FindUnit(UnitId);
				if (!Unit || !Unit->IsAlive())
				{
					return false;
				}
			}
		}

		// Cleric support over time: Mending heals, Sheltered raises Guard (after the turn's Guard reset above).
		if (const FSimStatusInstance* Mend = Unit->FindStatus(ESimStatus::Mending))
		{
			SimRules::Heal(State, Mend->SourceId, UnitId, FMath::Max(1, Mend->Magnitude), OutEvents);
			Unit = State.FindUnit(UnitId);
		}
		if (const FSimStatusInstance* Shelter = Unit->FindStatus(ESimStatus::Sheltered))
		{
			SimRules::GainGuard(State, UnitId, FMath::Max(1, Shelter->Magnitude), OutEvents, Shelter->SourceId);
			Unit = State.FindUnit(UnitId);
		}

		// Phase A: lingering zones it starts its turn in.
		if (!SimRules::TickZonesOn(State, UnitId, OutEvents))
		{
			return false;
		}
		Unit = State.FindUnit(UnitId);
		// Echo (Phase A): last turn's echoing cards play again, weaker.
		if (Unit->Echoes.Num() > 0)
		{
			const TArray<FSimPendingEcho> Echoes = MoveTemp(Unit->Echoes);
			Unit->Echoes.Reset();
			for (const FSimPendingEcho& Echo : Echoes)
			{
				SimCards::ResolveEcho(State, Content, UnitId, Echo, OutEvents);
				Unit = State.FindUnit(UnitId);
				if (!Unit || !Unit->IsAlive() || State.bCombatOver || State.bAwaitingDecision)
				{
					return false;
				}
			}
		}

		if (Unit->LosesTurns())
		{
			Unit->Budget.bTurnEnded = true;
			Unit->FreshDraws.Reset();
			OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::TurnSkipped, UnitId));
			SimIntents::NoteTurnEnded(State, UnitId, OutEvents);
			SimRules::TickStatuses(State, UnitId, OutEvents);
			OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::TurnEnded, UnitId));
			return false;
		}

		// A boss's second turn plans again once its first intent of the round is spent.
		SimIntents::OnTurnStarted(State, Content, UnitId, OutEvents);
		return true;
	}

	void BeginRound(FSimState& State, const FSimContent& Content, TArray<FSimEvent>& OutEvents)
	{
		++State.Round;
		for (FSimUnit& Unit : State.Units)
		{
			Unit.Budget.bReactionUsed = false;
			Unit.AllyDamageGainsThisRound = 0;
			Unit.WeaveGainsThisRound = 0;
			Unit.Omens.Reset(); // Forewarn: unused omens fade with the round
			Unit.LockedCardId = NAME_None; // Sleight: a thrown-off plan lasts the round
		}
		OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::RoundStarted));

		// Forewarn: each Oracle reads this round's omens.
		for (int32 Index = 0; Index < State.Units.Num(); ++Index)
		{
			if (State.Units[Index].IsAlive() && State.Units[Index].Path == ESimPath::Forewarn)
			{
				SimRules::GainOmens(State, State.Units[Index].Id, SimFormulas::ForewarnOmens, OutEvents);
			}
		}

		// Decoy Double: illusions fade when their rounds run out, or when their caster has fallen.
		TArray<int32> Fading;
		for (FSimUnit& Unit : State.Units)
		{
			if (Unit.bIllusion && Unit.IsAlive())
			{
				const FSimUnit* Owner = State.FindUnit(Unit.IllusionOwnerId);
				if (--Unit.IllusionRoundsLeft <= 0 || !Owner || !Owner->IsAlive())
				{
					Fading.Add(Unit.Id);
				}
			}
		}
		for (const int32 IllusionId : Fading)
		{
			SimRules::FadeIllusion(State, IllusionId, OutEvents);
		}

		SimRules::ExpireTerrain(State, OutEvents);
		// Phase A: zones run out; summons' zones strike (a turret, a spectral ally).
		SimRules::ExpireZones(State, OutEvents);
		SimRules::PulseZones(State, Content, OutEvents);

		// Draw rhythm: 1 card every DrawInterval rounds (rounds 3, 5, 7 ... by default; tuning pass 1, was every 3).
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

		// Enemies commit their plans for the round, with this round's hands.
		SimIntents::CommitIntents(State, Content, OutEvents);
	}

	/**
	 * Starts the turn group at or after Start, wrapping into a new round when the
	 * order runs out. Skips groups where nobody can act (all down or stunned).
	 */
	void BeginGroupAt(FSimState& State, const FSimContent& Content, int32 Start, TArray<FSimEvent>& OutEvents)
	{
		// Bounded: a few passes over the order is enough even if everyone is stunned for a round.
		const int32 MaxAttempts = 4 * State.InitiativeOrder.Num() + 4;
		for (int32 Attempt = 0; Attempt < MaxAttempts && !State.bCombatOver; ++Attempt)
		{
			if (Start >= State.InitiativeOrder.Num())
			{
				BeginRound(State, Content, OutEvents);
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
				bAnyoneActs |= BeginUnitTurn(State, Content, State.InitiativeOrder[Index], OutEvents);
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
	void AdvanceIfGroupDone(FSimState& State, const FSimContent& Content, TArray<FSimEvent>& OutEvents)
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
		BeginGroupAt(State, Content, State.GroupEnd, OutEvents);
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

		// A unit can appear in the order more than once (bosses act twice a round): look in the current group only.
		bool bInGroup = false;
		for (int32 Index = State.GroupStart; Index < State.GroupEnd && Index < State.InitiativeOrder.Num(); ++Index)
		{
			bInGroup |= State.InitiativeOrder[Index] == ActorId;
		}
		if (!bInGroup)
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
		const double Cost = SimPathfinding::ValidatePath(State, Actor, Command.Path, Actor.Budget.MoveLeft, OutError);
		if (Cost < 0.0)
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
		// Two loadouts (Sam 2026-12-02): the one asked for, or the usual one if it reaches, else the other (a
		// Guardian's javelin at someone out of sword reach, a Marksman's bow).
		ESimLoadout Loadout = ESimLoadout::Primary;
		if (!Target || !SimCombatMath::BasicAttackLoadout(State, Content, Actor, *Target, Command.Loadout, Loadout))
		{
			OutError = FString::Printf(TEXT("%s can't attack unit #%d from here"), *Actor.Name, Command.TargetId);
			return false;
		}

		const FSimUnit* TauntSource = State.FindUnit(SimCombatMath::GetTauntSourceId(State, Actor));
		// Taunted: the weapon this attack uses must go at the taunter when it can reach it.
		if (TauntSource && !Actor.Budget.bForcedTurn && TauntSource->Id != Target->Id
			&& SimCombatMath::CanAttackFrom(State, SimCombatMath::GetAttackProfile(Content, Actor, Loadout), Actor, Actor.Position, *TauntSource))
		{
			OutError = FString::Printf(TEXT("%s is Taunted and must attack %s"), *Actor.Name, *TauntSource->Name);
			return false;
		}

		Actor.Budget.SpendPrimary();

		// Extra attacks (heroes at levels 5, 11, 17), then the off-hand swing (two Light weapons, anyone):
		// every swing after the first goes at the same target, or at the weakest enemy still in reach once
		// it drops (the taunter first, if Taunted).
		const int32 ActorId = Actor.Id;
		const int32 MainSwings = Actor.bHero ? SimFormulas::AttacksPerAction(Actor.Level) : 1;
		const bool bFuryStrike = Actor.Budget.bFuryStrikeReady;
		Actor.Budget.bFuryStrikeReady = false;
		FSimRange OffHandDamage;
		const bool bOffHand = Loadout == ESimLoadout::Melee && SimCombatMath::GetOffHandDamage(Content, Actor, OffHandDamage);
		const int32 Swings = MainSwings + (bOffHand ? 1 : 0);
		int32 SwingTargetId = Command.TargetId;
		for (int32 Swing = 0; Swing < Swings; ++Swing)
		{
			if (Swing > 0)
			{
				const FSimUnit* Swinger = State.FindUnit(ActorId);
				if (State.bCombatOver || State.bAwaitingDecision || !Swinger || !Swinger->IsAlive())
				{
					break;
				}
				const FSimAttackProfile SwingProfile = SimCombatMath::GetAttackProfile(Content, *Swinger, Loadout);
				const FSimUnit* Current = State.FindUnit(SwingTargetId);
				if (!Current || !Current->IsAlive() || !SimCombatMath::CanAttackFrom(State, SwingProfile, *Swinger, Swinger->Position, *Current))
				{
					SwingTargetId = INDEX_NONE;
					const FSimUnit* Taunter = State.FindUnit(SimCombatMath::GetTauntSourceId(State, *Swinger));
					if (Taunter && SimCombatMath::CanAttackFrom(State, SwingProfile, *Swinger, Swinger->Position, *Taunter))
					{
						SwingTargetId = Taunter->Id;
					}
					else
					{
						const FSimUnit* Best = nullptr;
						for (const FSimUnit& Other : State.Units)
						{
							if (SimCombatMath::CanAttackFrom(State, SwingProfile, *Swinger, Swinger->Position, Other)
								&& (!Best || Other.HP < Best->HP || (Other.HP == Best->HP && Other.Id < Best->Id)))
							{
								Best = &Other;
							}
						}
						SwingTargetId = Best ? Best->Id : INDEX_NONE;
					}
					if (SwingTargetId == INDEX_NONE)
					{
						break;
					}
				}
			}
			FSimAttackMods SwingMods;
			SwingMods.Loadout = Loadout;
			if (Swing == 0 && bFuryStrike)
			{
				SwingMods.Weapon += 1.0;
			}
			if (Swing >= MainSwings)
			{
				SwingMods.Weapon = 0.0; // off hand: its own damage plus the damage modifier (tuning pass 7), no path bonus
				SwingMods.Extra = OffHandDamage;
			}
			SimRules::ResolveAttack(State, Content, ActorId, SwingTargetId, SwingMods, OutEvents);
		}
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
			|| !SimCards::ValidateTarget(State, Content, Actor, *Card, Command.TargetId, Command.TargetPos, OutError)
			|| !SimCards::ValidatePicks(State, Content, Actor, *Card, Command.TargetId, Command.TargetIds, OutError))
		{
			return false;
		}
		// The card's picks (per-missile targets, Trick Shot's ally) ride along while it resolves.
		State.PendingPicks = Command.TargetIds;
		ON_SCOPE_EXIT { State.PendingPicks.Reset(); };
		SimCards::Resolve(State, Content, Actor.Id, *Card, Command.TargetId, Command.TargetPos, OutEvents);
		return true;
	}
}

namespace SimCombat
{
	bool IsForetellHeal(const FSimCardDef& Card)
	{
		if (Card.HasEffect(ESimEffectType::Attack) || Card.HasEffect(ESimEffectType::Damage) || Card.Slot == ESimCardSlot::Reaction)
		{
			return false;
		}
		return Card.Effects.ContainsByPredicate([&Card](const FSimCardEffect& Effect)
		{
			return Effect.Type == ESimEffectType::Heal && Effect.Value.IsRolled()
				&& ((Effect.Who == ESimEffectWho::Target && (Card.Target == ESimCardTarget::Ally || Card.Target == ESimCardTarget::AllyOrSelf))
					|| Effect.Who == ESimEffectWho::AlliesNearSelf);
		});
	}

	bool CanForetell(const FSimUnit& Unit, const FSimCardDef& Card, FString& OutError)
	{
		if (!Unit.BasicActions.Contains(FName(SimFormulas::ForetellCardId)))
		{
			OutError = TEXT("only the Oracle foretells");
			return false;
		}
		if (Unit.Foretold.Num() >= SimFormulas::ForetellMax(Unit.Level))
		{
			OutError = FString::Printf(TEXT("%d heals already foretold"), Unit.Foretold.Num());
			return false;
		}
		if (!IsForetellHeal(Card))
		{
			OutError = FString::Printf(TEXT("'%s' isn't a heal for an ally"), *Card.Id.ToString());
			return false;
		}
		if (Card.Cost > 0 && (Card.Resource != Unit.Resource || Unit.ResourceCurrent < Card.Cost))
		{
			OutError = FString::Printf(TEXT("'%s' costs %d %s"), *Card.Id.ToString(), Card.Cost, *Card.Resource.ToString());
			return false;
		}
		return true;
	}

	FSimForetoldHeal MakeForetoldHeal(const FSimCardDef& Card)
	{
		FSimForetoldHeal Heal;
		Heal.CardId = Card.Id;
		Heal.Range = Card.RangeKind == ESimCardRange::Fixed ? Card.Range : SimGeo::MeleeReach;
		for (const FSimCardEffect& Effect : Card.Effects)
		{
			if (Effect.Type == ESimEffectType::Heal)
			{
				Heal.Value = Effect.Value;
				Heal.bAddModifier = Effect.bAddModifier;
				if (Effect.Who == ESimEffectWho::AlliesNearSelf)
				{
					Heal.Range = Effect.Radius;
				}
				break;
			}
		}
		return Heal;
	}

	bool CanUseFuryAction(const FSimUnit& Unit, FString& OutError)
	{
		if (Unit.Path != ESimPath::RecklessImpulse && Unit.Path != ESimPath::ProtectiveInstinct && Unit.Path != ESimPath::BattleCommand)
		{
			OutError = TEXT("only Warriors on a Fury path have a Fury action");
			return false;
		}
		if (Unit.Budget.bFuryActionUsed)
		{
			OutError = TEXT("Fury action already used this turn");
			return false;
		}
		if (Unit.ResourceCurrent < SimFormulas::FuryActionCostFor(Unit.Path))
		{
			OutError = FString::Printf(TEXT("needs %d Fury"), SimFormulas::FuryActionCostFor(Unit.Path));
			return false;
		}
		if (Unit.Path == ESimPath::RecklessImpulse && Unit.Budget.bPrimaryUsed)
		{
			OutError = TEXT("Fury Strike needs an attack still to make");
			return false;
		}
		return true;
	}

	void SortInitiativeOrder(FSimState& State)
	{
		// One entry per turn: bosses get a second, later turn each round.
		struct FOrderEntry
		{
			int32 UnitId = INDEX_NONE;
			int32 Initiative = 0;
			int32 Agility = 0;
		};
		TArray<FOrderEntry> Entries;
		for (const FSimUnit& Unit : State.Units)
		{
			const int32 Agility = Unit.Attributes.Get(ESimAttribute::Agility);
			Entries.Add({ Unit.Id, Unit.Initiative, Agility });
			if (Unit.Tier == ESimTier::Boss)
			{
				Entries.Add({ Unit.Id, Unit.Initiative - SimFormulas::BossSecondTurnInitiativeOffset, Agility });
			}
		}

		Entries.Sort([](const FOrderEntry& A, const FOrderEntry& B)
		{
			if (A.Initiative != B.Initiative)
			{
				return A.Initiative > B.Initiative;
			}
			if (A.Agility != B.Agility)
			{
				return A.Agility > B.Agility;
			}
			return A.UnitId < B.UnitId;
		});

		State.InitiativeOrder.Reset();
		for (const FOrderEntry& Entry : Entries)
		{
			State.InitiativeOrder.Add(Entry.UnitId);
		}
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

	void StartCombat(FSimState& State, const FSimContent& Content, TArray<FSimEvent>& OutEvents)
	{
		State.bCombatStarted = true;
		State.bCombatOver = false;
		State.Winner = ESimTeam::Neutral;
		State.Round = 0;
		State.Intents.Reset();

		OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::CombatStarted));

		for (FSimUnit& Unit : State.Units)
		{
			// Initiative: a percentile roll plus the initiative rating at PercentPerPoint a point.
			const int32 InitiativeRoll = State.CombatRng.RollPercent();
			Unit.Initiative = InitiativeRoll + SimFormulas::PercentPerPoint * Unit.Stats.InitiativeBonus;
			Unit.Budget = FSimTurnBudget();
			Unit.Statuses.Reset();
			Unit.TurnsTaken = 0;
			Unit.FreshDraws.Reset();
			Unit.bTemptFateUsed = false;
			Unit.Omens.Reset();
			Unit.StolenCards.Reset();
			Unit.StealsThisFight = 0;
			Unit.LockedCardId = NAME_None;
			Unit.ResourceCurrent = Unit.ResourceStart < 0 ? Unit.ResourceMax : FMath::Clamp(Unit.ResourceStart, 0, Unit.ResourceMax);

			// Face the nearest enemy (lowest id on ties).
			Unit.Facing = FSimPos();
			double NearestDistance = TNumericLimits<double>::Max();
			for (const FSimUnit& Other : State.Units)
			{
				if (Other.Team != Unit.Team && Other.Team != ESimTeam::Neutral && Unit.Team != ESimTeam::Neutral && Other.IsAlive())
				{
					const double Distance = SimGeo::Distance(Unit.Position, Other.Position);
					if (Distance < NearestDistance - SimGeo::Epsilon)
					{
						NearestDistance = Distance;
						Unit.Facing = SimCombatMath::StepToward(Unit.Position, Other.Position);
					}
				}
			}

			FSimEvent Event = SimRules::MakeEvent(State, ESimEventType::InitiativeRolled, Unit.Id);
			Event.Roll = InitiativeRoll;
			Event.Value = Unit.Initiative;
			OutEvents.Add(Event);
		}

		// Exploit Opening: the Assassin starts every fight Hidden (tuning pass 5). So does the Trickster (batch 5,
		// SimFormulas::bTricksterStartsHidden): without it the AI walked it into the enemy line on round 1 to Filch, and
		// bosses one-shot it there.
		for (int32 Index = 0; Index < State.Units.Num(); ++Index)
		{
			const FSimUnit& Unit = State.Units[Index];
			if (Unit.IsAlive() && (Unit.Path == ESimPath::ExploitOpening || (SimFormulas::bTricksterStartsHidden && Unit.Path == ESimPath::Sleight)))
			{
				SimRules::ApplyStatus(State, Unit.Id, ESimStatus::Hidden, 1, Unit.Id, 0, OutEvents);
			}
		}

		// Opening hands: shuffle and draw in unit order, on the card stream.
		for (int32 Index = 0; Index < State.Units.Num(); ++Index)
		{
			const int32 UnitId = State.Units[Index].Id;
			SimRules::ResetDeck(State, UnitId);
			// Binding Weave and Premonition (Oracle): extra cards in the opening hand.
			const ESimPath Path = State.Units[Index].Path;
			const int32 Extra = Path == ESimPath::BindingWeave ? SimFormulas::BindingWeaveOpeningCards
				: (Path == ESimPath::Forewarn ? SimFormulas::PremonitionOpeningCards : 0);
			SimRules::DrawCards(State, UnitId, State.OpeningHandSize + Extra, OutEvents);
			// Per-fight uses (class roles rework): Divine Boost (Mender), Warding Prayer (Oracle). Nothing is banked yet.
			FSimUnit& Fresh = State.Units[Index];
			Fresh.DivineBoostsLeft = Fresh.Path == ESimPath::Redemption ? SimFormulas::DivineBoostUses(Fresh.Level) : 0;
			Fresh.WardingPrayersLeft = Fresh.HasReaction(ESimReaction::WardingPrayer) ? SimFormulas::WardingPrayerUses(Fresh.Level) : 0;
			Fresh.Foretold.Reset();
			Fresh.DownedRound = 0;
		}

		SortInitiativeOrder(State);

		if (SimRules::CheckCombatOver(State, OutEvents))
		{
			return;
		}
		BeginGroupAt(State, Content, State.InitiativeOrder.Num(), OutEvents); // starts round 1 at index 0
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

	/** The command itself, without the decision bookkeeping. Defined below. */
	bool ApplyCommandNoDecisions(FSimState& State, const FSimContent& Content, const FSimCommand& Command,
		TArray<FSimEvent>& OutEvents, FString& OutError);

	ESimApplyResult ApplyCommandEx(FSimState& State, const FSimContent& Content, const FSimCommand& Command,
		TArray<FSimEvent>& OutEvents, FString& OutError, FSimDecision& OutDecision, FSimState* OutDecisionState)
	{
		// Resolution can't pause mid-function, so it runs on the live state and rolls back if a
		// reaction window is unanswered. Deterministic RNG makes the replay identical up to that window.
		const FSimState Snapshot = State;
		const int32 EventStart = OutEvents.Num();

		State.ReactionAnswers = Command.ReactionAnswers;
		State.ReactionCursor = 0;
		State.bAwaitingDecision = false;

		const bool bApplied = ApplyCommandNoDecisions(State, Content, Command, OutEvents, OutError);

		if (State.bAwaitingDecision)
		{
			OutDecision = State.OpenDecision;
			if (OutDecisionState)
			{
				*OutDecisionState = State;
				OutDecisionState->bAwaitingDecision = false;
				OutDecisionState->ReactionAnswers.Reset();
				OutDecisionState->ReactionCursor = 0;
			}
			State = Snapshot;
			OutEvents.SetNum(EventStart);
			return ESimApplyResult::NeedsDecision;
		}

		State.ReactionAnswers.Reset();
		State.ReactionCursor = 0;
		return bApplied ? ESimApplyResult::Applied : ESimApplyResult::Rejected;
	}

	bool ApplyCommand(FSimState& State, const FSimContent& Content, const FSimCommand& Command,
		TArray<FSimEvent>& OutEvents, FString& OutError)
	{
		FSimCommand Answered = Command;
		for (int32 Guard = 0; Guard < 64; ++Guard)
		{
			FSimDecision Decision;
			const ESimApplyResult Result = ApplyCommandEx(State, Content, Answered, OutEvents, OutError, Decision);
			if (Result != ESimApplyResult::NeedsDecision)
			{
				return Result == ESimApplyResult::Applied;
			}
			Answered.ReactionAnswers.Add(0);
		}
		OutError = TEXT("too many reaction decisions in one command");
		return false;
	}

	bool ApplyCommandNoDecisions(FSimState& State, const FSimContent& Content, const FSimCommand& Command,
		TArray<FSimEvent>& OutEvents, FString& OutError)
	{
		FSimUnit* Actor = GetActiveActor(State, Command.ActorId, OutError);
		if (!Actor)
		{
			return false;
		}
		const bool bPrimaryUsedBefore = Actor->Budget.bPrimaryUsed;

		// Overchannel / Righteous Smite read the empower while the command resolves; it never outlives it.
		const bool bCanEmpower = Command.Type == ESimCommandType::Attack || Command.Type == ESimCommandType::PlayCard;
		State.PendingEmpower = bCanEmpower ? FMath::Max(0, Command.Empower) : 0;
		ON_SCOPE_EXIT { State.PendingEmpower = 0; };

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

		case ESimCommandType::Face:
		{
			const FSimPos Step = SimCombatMath::StepToward(Actor->Position, Command.TargetPos);
			if (!Command.TargetPos.IsSet() || Step.IsZero())
			{
				OutError = TEXT("pick a point in the direction to face");
				return false;
			}
			// Within a degree counts as the same way.
			if (!Actor->Facing.IsZero() && Step.Dot(Actor->Facing.Normal()) > 0.99985)
			{
				OutError = TEXT("already facing that way");
				return false;
			}
			if (Actor->Budget.MoveLeft < SimFormulas::FaceMoveCost - SimGeo::Epsilon)
			{
				OutError = TEXT("no movement left to turn");
				return false;
			}
			Actor->Budget.MoveLeft = FMath::Max(0.0, Actor->Budget.MoveLeft - SimFormulas::FaceMoveCost);
			Actor->Facing = Step;
			FSimEvent Turned = SimRules::MakeEvent(State, ESimEventType::FacingChanged, Actor->Id);
			Turned.To = Step;
			Turned.Metres = SimFormulas::FaceMoveCost;
			OutEvents.Add(Turned);
			break;
		}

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

		case ESimCommandType::BasicAction:
		{
			const FSimCardDef* Action = Content.FindCard(Command.CardId);
			if (!Action)
			{
				OutError = FString::Printf(TEXT("unknown basic action '%s'"), *Command.CardId.ToString());
				return false;
			}
			if (!SimCards::CanUseBasicAction(State, Content, *Actor, *Action, OutError)
				|| !SimCards::ValidateTarget(State, Content, *Actor, *Action, Command.TargetId, Command.TargetPos, OutError))
			{
				return false;
			}
			// Mind Spike: cantrip dice by level, plus whatever is discarded into it.
			int32 SpikeDice = 0;
			int32 SpikeFlat = 0;
			const bool bSpike = Action->Id == FName(SimFormulas::MindSpikeCardId);
			const bool bTemptFate = Action->Id == FName(SimFormulas::TemptFateCardId);
			const bool bForetell = Action->Id == FName(SimFormulas::ForetellCardId);
			if (bForetell)
			{
				// Foretell (Oracle): bank one heal card from hand, paid now, with no target yet.
				const FSimCardDef* Heal = Command.Discards.Num() == 1 ? Content.FindCard(Command.Discards[0]) : nullptr;
				FString Why;
				if (!Heal || !Actor->Hand.Contains(Command.Discards[0]))
				{
					OutError = TEXT("Foretell banks one heal card from hand");
					return false;
				}
				if (!SimCombat::CanForetell(*Actor, *Heal, Why))
				{
					OutError = Why;
					return false;
				}
			}
			if (Command.Discards.Num() > 0 && !bForetell)
			{
				if ((!bSpike && !bTemptFate) || (bSpike && Command.Discards.Num() > SimFormulas::MindSpikeMaxDiscards))
				{
					OutError = bSpike ? TEXT("too many discards") : TEXT("only Mind Spike, Tempt Fate and Foretell take discards");
					return false;
				}
				TArray<FName> HandLeft = Actor->Hand;
				for (const FName CardId : Command.Discards)
				{
					if (!HandLeft.RemoveSingle(CardId) || !Content.FindCard(CardId))
					{
						OutError = FString::Printf(TEXT("'%s' isn't in hand to discard"), *CardId.ToString());
						return false;
					}
				}
			}
			if (bSpike)
			{
				SpikeDice = SimFormulas::CantripDice(Actor->Level) - 1;
				for (const FName CardId : Command.Discards)
				{
					const FSimCardDef* Discarded = Content.FindCard(CardId);
					const int32 Dice = SimFormulas::MindSpikeCardDice(Discarded->Cost);
					SpikeDice += Dice;
					SpikeFlat += SimFormulas::MindSpikeTierBonus(Actor->CardTier(*Discarded));
					Actor->Hand.RemoveSingle(CardId);
					Actor->DiscardPile.Add(CardId);
					FSimEvent Discard = SimRules::MakeEvent(State, ESimEventType::CardDiscarded, Actor->Id);
					Discard.Name = CardId;
					Discard.Value = Dice;
					OutEvents.Add(Discard);
				}
			}
			if (bTemptFate)
			{
				// Discard, then manifest as many: they arrive this turn, so they surge.
				Actor->bTemptFateUsed = true;
				for (const FName CardId : Command.Discards)
				{
					Actor->Hand.RemoveSingle(CardId);
					Actor->FreshDraws.RemoveSingle(CardId);
					Actor->DiscardPile.Add(CardId);
					FSimEvent Discard = SimRules::MakeEvent(State, ESimEventType::CardDiscarded, Actor->Id);
					Discard.Name = CardId;
					OutEvents.Add(Discard);
				}
				const int32 ActorId = Actor->Id;
				SimCards::ResolveBasicAction(State, Content, ActorId, *Action, Command.TargetId, Command.TargetPos, OutEvents, 0, 0);
				SimRules::DrawCards(State, ActorId, Command.Discards.Num(), OutEvents);
				break;
			}
			// Hurl (Esper cantrip): CantripDice d8s.
			if (Action->Id == FName(SimFormulas::HurlCardId))
			{
				SpikeDice = SimFormulas::CantripDice(Actor->Level) - 1;
			}
			if (bForetell)
			{
				const FSimCardDef* Heal = Content.FindCard(Command.Discards[0]);
				const int32 ActorId = Actor->Id;
				if (Heal->Cost > 0)
				{
					SimRules::ChangeResource(State, ActorId, -Heal->Cost, OutEvents);
				}
				Actor = State.FindUnit(ActorId);
				// The hand holds the card by its deck name (a tiered copy can resolve to another definition id).
				const FName HandId = Command.Discards[0];
				Actor->Hand.RemoveSingle(HandId);
				Actor->DiscardPile.Add(HandId);
				FSimEvent Played = SimRules::MakeEvent(State, ESimEventType::CardPlayed, ActorId, ActorId);
				Played.Name = HandId;
				OutEvents.Add(Played);
				Actor->Foretold.Add(SimCombat::MakeForetoldHeal(*Heal));
			}
			SimCards::ResolveBasicAction(State, Content, Actor->Id, *Action, Command.TargetId, Command.TargetPos, OutEvents, SpikeDice, SpikeFlat);
			break;
		}

		case ESimCommandType::FuryAction:
		{
			if (!SimCombat::CanUseFuryAction(*Actor, OutError))
			{
				return false;
			}
			const bool bStrike = Actor->Path == ESimPath::RecklessImpulse;
			// Taunting Throw (Guardian) or Stand Fast (Warlord; replaced Press the Attack): a path card aimed like a card.
			const TCHAR* const ThrowId = Actor->Path == ESimPath::BattleCommand ? SimFormulas::StandFastCardId : SimFormulas::TauntingThrowCardId;
			const FSimCardDef* Throw = bStrike ? nullptr : Content.FindCard(FName(ThrowId));
			if (!bStrike)
			{
				if (!Throw)
				{
					OutError = FString::Printf(TEXT("card '%s' is missing from cards.json"), ThrowId);
					return false;
				}
				if (!SimCards::ValidateTarget(State, Content, *Actor, *Throw, Command.TargetId, FSimPos::Unset(), OutError))
				{
					return false;
				}
			}
			Actor->Budget.bFuryActionUsed = true;
			const int32 FuryCost = SimFormulas::FuryActionCostFor(Actor->Path);
			SimRules::ChangeResource(State, Actor->Id, -FuryCost, OutEvents);
			FSimEvent FuryEvent = SimRules::MakeEvent(State, ESimEventType::FuryAction, Actor->Id, bStrike ? INDEX_NONE : Command.TargetId);
			FuryEvent.Name = bStrike ? FName(TEXT("FuryStrike"))
				: FName(Actor->Path == ESimPath::BattleCommand ? TEXT("StandFast") : TEXT("TauntingThrow"));
			FuryEvent.Value = FuryCost;
			OutEvents.Add(FuryEvent);
			if (bStrike)
			{
				Actor->Budget.bFuryStrikeReady = true;
			}
			else
			{
				const int32 ActorId = Actor->Id;
				SimCards::Resolve(State, Content, ActorId, *Throw, Command.TargetId, FSimPos::Unset(), OutEvents, false);
				// Stand Fast: enemies next to the covered ally turn on the Warlord, if it stands close enough.
				const FSimUnit* Warlord = State.FindUnit(ActorId);
				const FSimUnit* Ally = State.FindUnit(Command.TargetId);
				if (Warlord && Ally && Warlord->Path == ESimPath::BattleCommand
					&& SimGeo::Within(SimGeo::Gap(*Warlord, *Ally), SimFormulas::StandFastTauntRange))
				{
					TArray<int32> Pulled;
					for (const FSimUnit& Enemy : State.Units)
					{
						if (Enemy.IsAlive() && Enemy.Team != Warlord->Team && Enemy.Team != ESimTeam::Neutral
							&& SimGeo::Adjacent(Enemy, *Ally))
						{
							Pulled.Add(Enemy.Id);
						}
					}
					for (const int32 EnemyId : Pulled)
					{
						SimRules::ApplyStatus(State, EnemyId, ESimStatus::Taunted, 1, ActorId, 0, OutEvents);
					}
				}
			}
			break;
		}

		case ESimCommandType::EndTurn:
		{
			Actor->Budget.bTurnEnded = true;
			Actor->FreshDraws.Reset();
			SimIntents::NoteTurnEnded(State, Actor->Id, OutEvents);
			SimRules::TickStatuses(State, Actor->Id, OutEvents);
			OutEvents.Add(SimRules::MakeEvent(State, ESimEventType::TurnEnded, Command.ActorId));
			break;
		}

		default:
			OutError = TEXT("unknown command type");
			return false;
		}

		if (State.bAwaitingDecision)
		{
			return true; // rolled back by ApplyCommandEx
		}
		SimIntents::NoteCommand(State, Content, Command, bPrimaryUsedBefore, OutEvents);
		if (!SimRules::CheckCombatOver(State, OutEvents))
		{
			AdvanceIfGroupDone(State, Content, OutEvents);
		}
		return true;
	}

	bool IsOver(const FSimState& State)
	{
		return State.bCombatOver;
	}
}
