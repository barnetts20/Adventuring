// Adventuring - headless rules core.

#include "SimDebugText.h"

#include "SimCombatTypes.h"
#include "SimContent.h"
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
	FString DrawGrid(const FSimState& State)
	{
		const TMap<int32, TCHAR> Glyphs = AssignGlyphs(State);
		const FSimGrid& Grid = State.Grid;

		FString Out;
		for (int32 Y = 0; Y < Grid.Height; ++Y)
		{
			for (int32 X = 0; X < Grid.Width; ++X)
			{
				const FIntPoint Point(X, Y);
				const FSimUnit* Unit = State.FindUnitAt(Point);
				Out.AppendChar(Unit ? Glyphs.FindRef(Unit->Id) : FSimGrid::TileGlyph(Grid.GetTile(Point)));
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
			Out += FString::Printf(TEXT("%c  %-20s %-6s %2d %3d/%-3d %2d  %2d  %+2d  %+2d  %2d  %+2d  %d+   %s\n"),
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
				S.CritRangeMin,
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
			return FString::Printf(TEXT("Initiative %s: %d (d20 %d)"), *Source, Event.Value, Event.Roll);
		case ESimEventType::RoundStarted:
			return FString::Printf(TEXT("--- Round %d ---"), Event.Round);
		case ESimEventType::TurnStarted:
			return Prefix + FString::Printf(TEXT("%s's turn"), *Source);
		case ESimEventType::Moved:
			return Prefix + FString::Printf(TEXT("%s moves (%d,%d) -> (%d,%d), %d tiles"),
				*Source, Event.From.X, Event.From.Y, Event.To.X, Event.To.Y, Event.Value);
		case ESimEventType::OpportunityAttack:
			return Prefix + FString::Printf(TEXT("%s takes an opportunity attack at %s"), *Source, *Target);
		case ESimEventType::AttackRolled:
			return Prefix + FString::Printf(TEXT("%s %s %s (d20 %d, %d vs %d%s)"),
				*Source,
				Event.bCrit ? TEXT("CRITS") : (Event.bHit ? TEXT("hits") : TEXT("misses")),
				*Target, Event.Roll, Event.Total, Event.Against,
				Event.bCover ? TEXT(", cover") : TEXT(""));
		case ESimEventType::Damaged:
			return Prefix + FString::Printf(TEXT("  %s takes %d (rolled %d, armor %d, guard %d)"),
				*Target, Event.Value, Event.Total, Event.Against, Event.Absorbed);
		case ESimEventType::GuardGained:
			return Prefix + FString::Printf(TEXT("%s braces (+%d Guard)"), *Source, Event.Value);
		case ESimEventType::UnitDowned:
			return Prefix + FString::Printf(TEXT("  %s is DOWN"), *Target);
		case ESimEventType::TurnEnded:
			return FString();
		case ESimEventType::CardDrawn:
			return Event.Round > 0 ? Prefix + FString::Printf(TEXT("%s draws %s"), *Source, *Event.Name.ToString()) : FString();
		case ESimEventType::CardBurned:
			return Prefix + FString::Printf(TEXT("%s's hand is full: %s is discarded"), *Source, *Event.Name.ToString());
		case ESimEventType::CardPlayed:
			return Event.TargetId != INDEX_NONE && Event.TargetId != Event.SourceId
				? Prefix + FString::Printf(TEXT("%s plays %s on %s"), *Source, *Event.Name.ToString(), *Target)
				: Prefix + FString::Printf(TEXT("%s plays %s at (%d,%d)"), *Source, *Event.Name.ToString(), Event.To.X, Event.To.Y);
		case ESimEventType::StatusApplied:
			return Prefix + FString::Printf(TEXT("  %s is %s (%d)"), *Target, SimEnums::ToString(Event.Status), Event.Value);
		case ESimEventType::StatusExpired:
			return Prefix + FString::Printf(TEXT("  %s is no longer %s"), *Target, SimEnums::ToString(Event.Status));
		case ESimEventType::Healed:
			return Prefix + FString::Printf(TEXT("  %s heals %d"), *Target, Event.Value);
		case ESimEventType::ResourceChanged:
			return Prefix + FString::Printf(TEXT("  %s %s %+d (now %d)"), *Source, *Event.Name.ToString(), Event.Value, Event.Total);
		case ESimEventType::ForcedMove:
			return Prefix + FString::Printf(TEXT("  %s moves (%d,%d) -> (%d,%d)"), *Target, Event.From.X, Event.From.Y, Event.To.X, Event.To.Y);
		case ESimEventType::TerrainChanged:
			return Event.Value >= 0
				? Prefix + FString::Printf(TEXT("  %d tiles around (%d,%d) change"), Event.Value, Event.To.X, Event.To.Y)
				: Prefix + FString::Printf(TEXT("  %d changed tiles return to normal"), -Event.Value);
		case ESimEventType::ReactionUsed:
			if (Event.Name == FName(TEXT("ProtectiveInstinct")))
			{
				return Prefix + FString::Printf(TEXT("%s reacts: Protective Instinct (d20 %d, %d vs %d): %s"),
					*Source, Event.Roll, Event.Total, Event.Against, Event.bHit ? TEXT("takes the blow") : TEXT("too slow"));
			}
			if (Event.Value != 0)
			{
				return Prefix + FString::Printf(TEXT("%s reacts: %s (%d) against %s"), *Source, *Event.Name.ToString(), Event.Value, *Target);
			}
			return Prefix + FString::Printf(TEXT("%s reacts: %s against %s"), *Source, *Event.Name.ToString(), *Target);
		case ESimEventType::PathTriggered:
			return Prefix + FString::Printf(TEXT("  %s: %s, +%d[W]"), *Source, *Event.Name.ToString(), Event.Value);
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
