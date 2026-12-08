// Adventuring - headless rules core.

#include "SimDebugText.h"

#include "SimCombatTypes.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimIntents.h"
#include "SimState.h"

namespace
{
	/** Glyph per unit index: party 1-9, enemies A-Z, others '?'. */
	TMap<int32, TCHAR> AssignGlyphs(const FSimState& State)
	{
		TMap<int32, TCHAR> Glyphs;
		int32 PartyIndex = 0;
		int32 EnemyIndex = 0;
		for (const FSimUnit& Unit : State.Units)
		{
			TCHAR Glyph = TEXT('?');
			if (Unit.Team == ESimTeam::Party && PartyIndex < 9)
			{
				Glyph = static_cast<TCHAR>(TEXT('1') + PartyIndex++);
			}
			else if (Unit.Team == ESimTeam::Enemy && EnemyIndex < 26)
			{
				Glyph = static_cast<TCHAR>(TEXT('A') + EnemyIndex++);
			}
			Glyphs.Add(Unit.Id, Glyph);
		}
		return Glyphs;
	}

	FString WeaponLabel(const FSimContent& Content, FName WeaponId)
	{
		if (WeaponId.IsNone())
		{
			return FString();
		}
		const FSimWeaponDef* Weapon = Content.FindWeapon(WeaponId);
		return Weapon
			? FString::Printf(TEXT("%s %s"), *Weapon->Name, *Weapon->Damage.ToString())
			: WeaponId.ToString();
	}

	FString DebugUnitLabel(const FSimState& State, const TMap<int32, TCHAR>& Glyphs, int32 UnitId)
	{
		const FSimUnit* Unit = State.FindUnit(UnitId);
		if (!Unit)
		{
			return FString::Printf(TEXT("#%d"), UnitId);
		}
		return FString::Printf(TEXT("[%c] %s"), Glyphs.FindRef(UnitId), *Unit->Name);
	}
}

namespace SimDebugText
{
	TCHAR GroundGlyph(const FSimGrid& Grid, const FSimPos& Point)
	{
		const int32 Block = Grid.BlockAt(Point, 0.2);
		if (Block == 2)
		{
			return TEXT('#');
		}
		if (Block == 1)
		{
			return TEXT('c');
		}
		if (Grid.MoveMultiplierAt(Point) > 1.0)
		{
			return TEXT('~');
		}
		return Grid.HeightAt(Point) >= SimGeo::HighGroundRise ? TEXT('^') : TEXT('.');
	}

	FString DrawTerrain(const FSimGrid& Grid)
	{
		FString Out;
		const int32 Columns = FMath::CeilToInt(Grid.WidthMetres() / SimGeo::NavStep - SimGeo::Epsilon);
		const int32 Rows = FMath::CeilToInt(Grid.HeightMetres() / SimGeo::NavStep - SimGeo::Epsilon);
		for (int32 Y = 0; Y < Rows; ++Y)
		{
			for (int32 X = 0; X < Columns; ++X)
			{
				const FSimPos Point((X + 0.5) * SimGeo::NavStep, (Y + 0.5) * SimGeo::NavStep);
				TCHAR Glyph = GroundGlyph(Grid, Point);
				if (Glyph == TEXT('.') || Glyph == TEXT('^'))
				{
					if (!Grid.Ground.IsEmpty())
					{
						Glyph = TCHAR(TEXT('0') + FMath::Clamp(FMath::FloorToInt(Grid.HeightAt(Point)), 0, 9));
					}
				}
				Out.AppendChar(Glyph);
			}
			Out.AppendChar(TEXT('\n'));
		}
		return Out;
	}

	FString DrawGrid(const FSimState& State)
	{
		const TMap<int32, TCHAR> Glyphs = AssignGlyphs(State);
		const FSimGrid& Grid = State.Grid;

		// One character for every 1.5 m square, read at its middle: the same characters a map is written in.
		FString Out;
		const int32 Columns = FMath::CeilToInt(Grid.WidthMetres() / SimGeo::TileSize - SimGeo::Epsilon);
		const int32 Rows = FMath::CeilToInt(Grid.HeightMetres() / SimGeo::TileSize - SimGeo::Epsilon);
		for (int32 Y = 0; Y < Rows; ++Y)
		{
			for (int32 X = 0; X < Columns; ++X)
			{
				// The view drops each unit into the square under its centre.
				const FSimPos Middle = FSimGrid::MapPoint(X, Y);
				const FSimUnit* Unit = State.Units.FindByPredicate([&Middle](const FSimUnit& Candidate)
				{
					return Candidate.IsAlive() && FMath::Abs(Candidate.Position.X - Middle.X) <= SimGeo::TileSize * 0.5
						&& FMath::Abs(Candidate.Position.Y - Middle.Y) <= SimGeo::TileSize * 0.5;
				});
				Out.AppendChar(Unit ? Glyphs.FindRef(Unit->Id) : GroundGlyph(Grid, Middle));
			}
			Out.AppendChar(TEXT('\n'));
		}
		return Out;
	}

	FString DescribeUnits(const FSimState& State, const FSimContent& Content)
	{
		const TMap<int32, TCHAR> Glyphs = AssignGlyphs(State);

		FString Out = TEXT("   Name                 Team   Lv  HP   Arm Eva Acc Dmg Spd Ini Crit  Gear\n");
		for (const FSimUnit& Unit : State.Units)
		{
			FString Gear = WeaponLabel(Content, Unit.MainHand);
			const FString OffHand = WeaponLabel(Content, Unit.OffHand);
			if (!OffHand.IsEmpty())
			{
				Gear += TEXT(" + ") + OffHand;
			}
			const FString RangedLabel = WeaponLabel(Content, Unit.Ranged);
			if (!RangedLabel.IsEmpty())
			{
				Gear += TEXT(" / ") + RangedLabel;
			}
			if (const FSimArmorDef* Armor = Content.FindArmor(Unit.Armor))
			{
				Gear += TEXT(", ") + Armor->Name;
			}
			if (!Unit.Resource.IsNone())
			{
				Gear += FString::Printf(TEXT(" | %s %d/%d"), *Unit.Resource.ToString(), Unit.ResourceCurrent, Unit.ResourceMax);
			}
			if (Unit.Deck.Num() > 0)
			{
				Gear += FString::Printf(TEXT(" | deck %d"), Unit.Deck.Num());
			}

			const FSimDerivedStats& S = Unit.Stats;
			Out += FString::Printf(TEXT("%c  %-20s %-6s %2d %3d/%-3d %2d  %2d  %+2d  %+2d  %4.1f  %+2d  %d%%   %s\n"),
				Glyphs.FindRef(Unit.Id),
				*Unit.Name.Left(20),
				SimEnums::ToString(Unit.Team),
				Unit.Level,
				Unit.HP, S.MaxHP,
				S.Armor,
				S.Evasion,
				S.Accuracy,
				S.DamageBonus,
				S.Speed,
				S.InitiativeBonus,
				S.CritChance,
				*Gear);
		}
		return Out;
	}

	FString DescribeEvent(const FSimState& State, const FSimEvent& Event)
	{
		const TMap<int32, TCHAR> Glyphs = AssignGlyphs(State);
		const FString Source = DebugUnitLabel(State, Glyphs, Event.SourceId);
		const FString Target = DebugUnitLabel(State, Glyphs, Event.TargetId);
		const FString Prefix = FString::Printf(TEXT("R%-2d "), Event.Round);

		switch (Event.Type)
		{
		case ESimEventType::CombatStarted:
			return TEXT("Combat starts");
		case ESimEventType::InitiativeRolled:
			return FString::Printf(TEXT("Initiative %s: %d (roll %d)"), *Source, Event.Value, Event.Roll);
		case ESimEventType::RoundStarted:
			return FString::Printf(TEXT("--- Round %d ---"), Event.Round);
		case ESimEventType::TurnStarted:
			return Prefix + FString::Printf(TEXT("%s's turn"), *Source);
		case ESimEventType::Moved:
			return Prefix + FString::Printf(TEXT("%s moves %s -> %s, %s"),
				*Source, *Event.From.ToString(), *Event.To.ToString(), *SimGeo::Metres(Event.Metres));
		case ESimEventType::OpportunityAttack:
			return Prefix + FString::Printf(TEXT("%s takes an opportunity attack at %s"), *Source, *Target);
		case ESimEventType::UnitSummoned:
			return Event.Value != 0
				? Prefix + FString::Printf(TEXT("%s conjures %s at %s"), *Source, *Target, *Event.To.ToString())
				: Prefix + FString::Printf(TEXT("  %s fades"), *Target);
		case ESimEventType::FacingChanged:
			return Prefix + FString::Printf(TEXT("%s turns to face %.0f degrees, %s of movement"), *Source, SimGeo::AngleOf(Event.To), *SimGeo::Metres(Event.Metres));
		case ESimEventType::AttackRolled:
			// Collision combat: the blow connected (crit roll shown) or went wide of its target.
			return Event.bHit || Event.Roll > 0
				? Prefix + FString::Printf(TEXT("%s %s %s (crit roll %d)"), *Source, Event.bCrit ? TEXT("CRITS") : (Event.bHit ? TEXT("hits") : TEXT("is turned aside by")), *Target, Event.Roll)
				: Prefix + FString::Printf(TEXT("%s misses %s%s"), *Source, *Target, Event.bCover ? TEXT(" (blocked)") : TEXT(""));
		case ESimEventType::Traced:
		{
			const FString Struck = Event.TargetId != INDEX_NONE ? FString::Printf(TEXT(" -> strikes %s"), *Target)
				: (Event.bCover ? FString(TEXT(" -> blocked")) : FString(TEXT(" -> nothing")));
			switch (Event.Trace)
			{
			case ESimTraceKind::Swing:
				return Prefix + FString::Printf(TEXT("  ~ %s swings %s, %.0f to %.0f degrees, reach %s%s"), *Source, *Event.Name.ToString(),
					Event.ArcFrom, Event.ArcTo, *SimGeo::Metres(Event.Metres), *Struck);
			case ESimTraceKind::Jink:
				return Prefix + FString::Printf(TEXT("  ~ %s slips %s"), *Source, *SimGeo::Metres(Event.Metres));
			case ESimTraceKind::Burst:
				return Prefix + FString::Printf(TEXT("  ~ %s: burst at %s, radius %s"), *Event.Name.ToString(), *Event.To.ToString(), *SimGeo::Metres(Event.Metres));
			default:
				return Prefix + FString::Printf(TEXT("  ~ %s %s %s %s -> %s, %s%s"), *Source, SimEnums::ToString(Event.Trace), *Event.Name.ToString(),
					*Event.From.ToString(), *Event.To.ToString(), *SimGeo::Metres(SimGeo::Distance(Event.From, Event.To)), *Struck);
			}
		}
		case ESimEventType::Damaged:
			return Prefix + FString::Printf(TEXT("  %s takes %d (rolled %d, armor %d, guard %d)"),
				*Target, Event.Value, Event.Total, Event.Against, Event.Absorbed);
		case ESimEventType::GuardGained:
			return Prefix + FString::Printf(TEXT("%s gains %d Guard"), *Source, Event.Value);
		case ESimEventType::BasicActionUsed:
			return Prefix + FString::Printf(TEXT("%s uses %s"), *Source, *Event.Name.ToString());
		case ESimEventType::UnitDowned:
			return Prefix + FString::Printf(TEXT("  %s is DOWN"), *Target);
		case ESimEventType::TurnEnded:
			return FString();
		case ESimEventType::CardDrawn:
			return Event.Round > 0 ? Prefix + FString::Printf(TEXT("%s draws %s"), *Source, *Event.Name.ToString()) : FString();
		case ESimEventType::CardBurned:
			return Prefix + FString::Printf(TEXT("%s's hand is full: %s is discarded"), *Source, *Event.Name.ToString());
		case ESimEventType::CardDiscarded:
			return Event.Value > 0
				? Prefix + FString::Printf(TEXT("%s discards %s into Mind Spike (+%d-%d)"), *Source, *Event.Name.ToString(), Event.Value, 4 * Event.Value)
				: Prefix + FString::Printf(TEXT("%s discards %s to Tempt Fate"), *Source, *Event.Name.ToString());
		case ESimEventType::CardPlayed:
			return Event.TargetId != INDEX_NONE && Event.TargetId != Event.SourceId
				? Prefix + FString::Printf(TEXT("%s plays %s on %s"), *Source, *Event.Name.ToString(), *Target)
				: Prefix + FString::Printf(TEXT("%s plays %s at %s"), *Source, *Event.Name.ToString(), *Event.To.ToString());
		case ESimEventType::StatusApplied:
			return Prefix + FString::Printf(TEXT("  %s is %s (%d)"), *Target, SimEnums::ToString(Event.Status), Event.Value);
		case ESimEventType::StatusExpired:
			return Prefix + FString::Printf(TEXT("  %s is no longer %s"), *Target, SimEnums::ToString(Event.Status));
		case ESimEventType::Healed:
			return Prefix + FString::Printf(TEXT("  %s heals %d"), *Target, Event.Value);
		case ESimEventType::ResourceChanged:
			return Prefix + FString::Printf(TEXT("  %s %s %+d (now %d)"), *Source, *Event.Name.ToString(), Event.Value, Event.Total);
		case ESimEventType::ForcedMove:
			return Prefix + FString::Printf(TEXT("  %s moves %s -> %s (%s)"), *Target, *Event.From.ToString(), *Event.To.ToString(), *SimGeo::Metres(Event.Metres));
		case ESimEventType::TerrainChanged:
			if (Event.Value > 0)
			{
				return Prefix + FString::Printf(TEXT("  the ground within %s of %s changes"), *SimGeo::Metres(Event.Metres), *Event.To.ToString());
			}
			return Event.Value == 0
				? Prefix + FString::Printf(TEXT("  no room to change the ground at %s"), *Event.To.ToString())
				: Prefix + FString::Printf(TEXT("  %d changed patches of ground return to normal"), -Event.Value);
		case ESimEventType::ReactionUsed:
			if (Event.Name == FName(TEXT("ProtectiveInstinct")))
			{
				return Prefix + FString::Printf(TEXT("%s reacts: Protective Instinct (rolled %d, needed over %d, attack rolled %d): %s"),
					*Source, Event.Roll, Event.Total, Event.Against, Event.bHit ? TEXT("takes the blow") : TEXT("too slow"));
			}
			if (Event.Name == FName(TEXT("Forewarn")))
			{
				return Prefix + FString::Printf(TEXT("%s reacts: Forewarn, omen %d, %s's blow is made %d more time%s"), *Source, Event.Value,
					*Target, Event.Total, Event.Total == 1 ? TEXT("") : TEXT("s"));
			}
			if (Event.Value != 0)
			{
				return Prefix + FString::Printf(TEXT("%s reacts: %s (%d) against %s"), *Source, *Event.Name.ToString(), Event.Value, *Target);
			}
			if (Event.Name == FName(TEXT("WardingPrayer")))
			{
				return Prefix + FString::Printf(TEXT("%s reacts: Answered Prayer for %s"), *Source, *Target);
			}
			return Prefix + FString::Printf(TEXT("%s reacts: %s against %s"), *Source, *Event.Name.ToString(), *Target);
		case ESimEventType::FuryAction:
			return Prefix + (Event.Name == FName(TEXT("FuryStrike"))
				? FString::Printf(TEXT("%s spends %d Fury: Fury Strike (+1[W] on the next attack)"), *Source, Event.Value)
				: FString::Printf(TEXT("%s spends %d Fury: Taunting Throw at %s"), *Source, Event.Value, *Target));
		case ESimEventType::PathTriggered:
			if (Event.Name == FName(TEXT("ExploitOpening")))
			{
				return Prefix + FString::Printf(TEXT("  %s: %s, +%d-%d sneak"), *Source, *Event.Name.ToString(), Event.Value, 6 * Event.Value);
			}
			if (Event.Name == FName(TEXT("Overchannel")))
			{
				return Prefix + FString::Printf(TEXT("  %s: Overchannel, %d more Mana for +%d steps"), *Source, Event.Value, Event.Value);
			}
			if (Event.Name == FName(TEXT("RighteousSmite")))
			{
				return Prefix + FString::Printf(TEXT("  %s: Righteous Smite, %d Faith for +%d-%d Holy"), *Source, Event.Value, Event.Value, 8 * Event.Value);
			}
			if (Event.Name == FName(TEXT("BindingWeave")))
			{
				return Prefix + FString::Printf(TEXT("  %s: Binding Weave, draws %d from %s's %s"), *Source, Event.Value, *Target, SimEnums::ToString(Event.Status));
			}
			if (Event.Name == FName(TEXT("Omen")))
			{
				return Prefix + FString::Printf(TEXT("  %s: reads an omen, %d"), *Source, Event.Value);
			}
			if (Event.Name == FName(TEXT("Forewarn")))
			{
				return Prefix + FString::Printf(TEXT("  %s: Twist of Fate, omen %d replaces roll %d"), *Source, Event.Value, Event.Roll);
			}
			if (Event.Name == FName(TEXT("Sleight")))
			{
				return Prefix + FString::Printf(TEXT("  %s: Sleight, +%d-%d on %s"), *Source, Event.Value, 6 * Event.Value, *Target);
			}
			if (Event.Name == FName(TEXT("DecoyHolds")))
			{
				return Prefix + FString::Printf(TEXT("  %s shrugs off the killing blow (1 HP)"), *Source);
			}
			if (Event.Name == FName(TEXT("BattleCommand")))
			{
				return Prefix + FString::Printf(TEXT("  %s: Battle Command, %s attacks"), *Source, *Target);
			}
			if (Event.Name == FName(TEXT("WildMagic")))
			{
				return Prefix + FString::Printf(TEXT("  %s: Wild Surge, +%d steps"), *Source, Event.Value);
			}
			return Prefix + FString::Printf(TEXT("  %s: %s, +%d[W]"), *Source, *Event.Name.ToString(), Event.Value);
		case ESimEventType::TurnUnderControl:
			return Prefix + FString::Printf(TEXT("  %s starts its turn %s (from %s)"), *Target, SimEnums::ToString(Event.Status), *Source);
		case ESimEventType::IntentCommitted:
		{
			const FString What = Event.Name.IsNone() ? FString(TEXT("attack")) : Event.Name.ToString();
			return Event.TargetId == INDEX_NONE
				? Prefix + FString::Printf(TEXT("  %s plans %s"), *Source, *What)
				: Prefix + FString::Printf(TEXT("  %s plans %s on %s"), *Source, *What, *Target);
		}
		case ESimEventType::IntentResolved:
			return Prefix + FString::Printf(TEXT("  %s's plan: %s"), *Source,
				SimIntents::ToString(static_cast<ESimIntentOutcome>(Event.Value)));
		case ESimEventType::TurnSkipped:
			return Prefix + FString::Printf(TEXT("%s is Stunned and loses the turn"), *Source);
		case ESimEventType::CombatEnded:
			return FString::Printf(TEXT("Combat over after %d rounds: %s"), Event.Round,
				Event.Team == ESimTeam::Neutral ? TEXT("draw") : SimEnums::ToString(Event.Team));
		default:
			return FString();
		}
	}
}
