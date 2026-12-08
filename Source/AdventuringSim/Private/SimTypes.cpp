// Adventuring - headless rules core.

#include "SimTypes.h"

namespace
{
	template <typename EnumType, int32 N>
	bool ParseFromTable(const FString& Text, const TCHAR* const (&Names)[N], EnumType& OutValue)
	{
		const FString Trimmed = Text.TrimStartAndEnd();
		for (int32 Index = 0; Index < N; ++Index)
		{
			if (Trimmed.Equals(Names[Index], ESearchCase::IgnoreCase))
			{
				OutValue = static_cast<EnumType>(Index);
				return true;
			}
		}
		return false;
	}

	const TCHAR* const AttributeNames[] = { TEXT("Might"), TEXT("Agility"), TEXT("Wits"), TEXT("Spirit"), TEXT("Presence"), TEXT("Luck") };
	const TCHAR* const TeamNames[] = { TEXT("Party"), TEXT("Enemy"), TEXT("Neutral") };
	const TCHAR* const TierNames[] = { TEXT("Minion"), TEXT("Standard"), TEXT("Elite"), TEXT("Boss") };
	const TCHAR* const SizeNames[] = { TEXT("Small"), TEXT("Medium"), TEXT("Large") };
	const TCHAR* const ArmorCategoryNames[] = { TEXT("None"), TEXT("Light"), TEXT("Medium"), TEXT("Heavy") };
	const TCHAR* const TerrainNames[] = { TEXT("Open"), TEXT("Wall"), TEXT("LowWall"), TEXT("Difficult") };
	const TCHAR* const CardSlotNames[] = { TEXT("Quick"), TEXT("Primary"), TEXT("Bonus"), TEXT("Reaction") };
	const TCHAR* const StatusNames[] = { TEXT("Taunted"), TEXT("Marked"), TEXT("Hidden"), TEXT("Poisoned"), TEXT("Slowed"), TEXT("Rooted"), TEXT("Stunned"), TEXT("Silenced"), TEXT("Exposed"), TEXT("Asleep"), TEXT("Polymorphed"),
		TEXT("Dazzled"), TEXT("Sapped"), TEXT("Images"), TEXT("Hasted"), TEXT("Charmed"), TEXT("Frostbitten"), TEXT("Confused"), TEXT("Emboldened"), TEXT("Pressed"), TEXT("SixthSense"), TEXT("Covered"), TEXT("Braced"),
		TEXT("Burning"), TEXT("Atrophy"), TEXT("Sundered"), TEXT("Blinded"), TEXT("Volatile"), TEXT("Reflecting"), TEXT("Warded"),
		TEXT("Mending"), TEXT("Sheltered"), TEXT("Seared"), TEXT("Aegis"), TEXT("Destined"), TEXT("Doomed"), TEXT("Deflecting"), TEXT("Holding"), TEXT("Spurred"),
		TEXT("Bleeding"), TEXT("Primed"), TEXT("Momentum"), TEXT("Riposting"), TEXT("Counterspelling"), TEXT("Watchful") };
	const TCHAR* const CardTargetNames[] = { TEXT("Self"), TEXT("Enemy"), TEXT("Ally"), TEXT("AllyOrSelf"), TEXT("Tile"), TEXT("Any") };
	const TCHAR* const CardPickNames[] = { TEXT("None"), TEXT("Enemies"), TEXT("Ally"), TEXT("Point") };
	const TCHAR* const CardRangeNames[] = { TEXT("Weapon"), TEXT("Melee"), TEXT("Fixed") };
	const TCHAR* const EffectTypeNames[] = { TEXT("Attack"), TEXT("Damage"), TEXT("Heal"), TEXT("Guard"), TEXT("ApplyStatus"), TEXT("RemoveStatus"),
		TEXT("Move"), TEXT("Push"), TEXT("Pull"), TEXT("Draw"), TEXT("GainResource"), TEXT("CreateTerrain"), TEXT("Chain"), TEXT("Missiles"), TEXT("AllyStrike"), TEXT("StealCard"), TEXT("BreakIntent"), TEXT("GainOmen"), TEXT("SummonIllusion"), TEXT("StripGuard"), TEXT("GainMovement"), TEXT("Swap"),
		TEXT("CreateZone"), TEXT("Summon"), TEXT("CreateWall"), TEXT("Purge") };
	const TCHAR* const DeliveryKindNames[] = { TEXT("None"), TEXT("Bolt"), TEXT("Lob"), TEXT("Spray"), TEXT("Drop"),
		TEXT("Swing"), TEXT("Shot"), TEXT("Throw"), TEXT("Seek"), TEXT("Nova"), TEXT("Sweep") };
	const TCHAR* const TraceKindNames[] = { TEXT("Shot"), TEXT("Pellet"), TEXT("Lob"), TEXT("Shrapnel"), TEXT("Swing"), TEXT("Thrust"), TEXT("Arc"), TEXT("Burst"), TEXT("Jink"), TEXT("Throw"), TEXT("Drop") };
	const TCHAR* const EffectWhoNames[] = { TEXT("Target"), TEXT("Self"), TEXT("EnemiesNearTarget"), TEXT("EnemiesNearSelf"), TEXT("AlliesNearSelf"), TEXT("Arc"), TEXT("Pick") };
	const TCHAR* const ConditionTypeNames[] = { TEXT("Always"), TEXT("OnHit"), TEXT("OnMiss"), TEXT("OnCrit"), TEXT("RollAtLeast"),
		TEXT("TargetHasStatus"), TEXT("TargetLacksStatus"), TEXT("TargetBloodied"), TEXT("TargetWithin") };
	const TCHAR* const ReactionNames[] = { TEXT("None"), TEXT("OpportunityAttack"), TEXT("Parry"), TEXT("Dodge"), TEXT("ProtectiveInstinct"),
		TEXT("Intercept"), TEXT("Overwatch"), TEXT("Shield"), TEXT("ShieldOfFaith"), TEXT("WardingPrayer"), TEXT("Forewarn"), TEXT("BodyBlock") };
	const TCHAR* const PathNames[] = { TEXT("None"), TEXT("RecklessImpulse"), TEXT("ProtectiveInstinct"), TEXT("ExploitOpening"), TEXT("SteadyAim"),
		TEXT("Overchannel"), TEXT("BindingWeave"), TEXT("Redemption"), TEXT("RighteousSmite"), TEXT("WildMagic"), TEXT("BattleCommand"), TEXT("Sleight"), TEXT("Forewarn"), TEXT("KineticMomentum") };
	const TCHAR* const ReactionWindowNames[] = { TEXT("AttackDeclared"), TEXT("AttackHit"), TEXT("LeavingReach"), TEXT("EnteredRange"), TEXT("AllyWounded"), TEXT("AttackRolled") };

	struct FWeaponTagName
	{
		ESimWeaponTags Tag;
		const TCHAR* Name;
	};

	const FWeaponTagName WeaponTagNames[] =
	{
		{ ESimWeaponTags::Light,     TEXT("Light") },
		{ ESimWeaponTags::Finesse,   TEXT("Finesse") },
		{ ESimWeaponTags::Heavy,     TEXT("Heavy") },
		{ ESimWeaponTags::TwoHanded, TEXT("TwoHanded") },
		{ ESimWeaponTags::Versatile, TEXT("Versatile") },
		{ ESimWeaponTags::Reach,     TEXT("Reach") },
		{ ESimWeaponTags::Thrown,    TEXT("Thrown") },
		{ ESimWeaponTags::Ranged,    TEXT("Ranged") },
		{ ESimWeaponTags::Shield,    TEXT("Shield") },
		{ ESimWeaponTags::Loading,   TEXT("Loading") },
	};

	template <int32 N>
	const TCHAR* NameAt(const TCHAR* const (&Names)[N], int32 Index)
	{
		return (Index >= 0 && Index < N) ? Names[Index] : TEXT("Invalid");
	}
}

namespace SimEnums
{
	const TCHAR* ToString(ESimAttribute Value) { return NameAt(AttributeNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimTeam Value) { return NameAt(TeamNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimTier Value) { return NameAt(TierNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimSize Value) { return NameAt(SizeNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimArmorCategory Value) { return NameAt(ArmorCategoryNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimTerrain Value) { return NameAt(TerrainNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimCardSlot Value) { return NameAt(CardSlotNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimStatus Value) { return NameAt(StatusNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimCardTarget Value) { return NameAt(CardTargetNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimCardPick Value) { return NameAt(CardPickNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimCardRange Value) { return NameAt(CardRangeNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimEffectType Value) { return NameAt(EffectTypeNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimEffectWho Value) { return NameAt(EffectWhoNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimConditionType Value) { return NameAt(ConditionTypeNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimReaction Value) { return NameAt(ReactionNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimReactionWindow Value) { return NameAt(ReactionWindowNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimPath Value) { return NameAt(PathNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimDeliveryKind Value) { return NameAt(DeliveryKindNames, static_cast<int32>(Value)); }
	const TCHAR* ToString(ESimTraceKind Value) { return NameAt(TraceKindNames, static_cast<int32>(Value)); }

	FString ToString(ESimWeaponTags Value)
	{
		FString Result;
		for (const FWeaponTagName& Entry : WeaponTagNames)
		{
			if (EnumHasAnyFlags(Value, Entry.Tag))
			{
				if (!Result.IsEmpty())
				{
					Result += TEXT(", ");
				}
				Result += Entry.Name;
			}
		}
		return Result;
	}

	bool Parse(const FString& Text, ESimAttribute& OutValue) { return ParseFromTable(Text, AttributeNames, OutValue); }
	bool Parse(const FString& Text, ESimTeam& OutValue) { return ParseFromTable(Text, TeamNames, OutValue); }
	bool Parse(const FString& Text, ESimTier& OutValue) { return ParseFromTable(Text, TierNames, OutValue); }
	bool Parse(const FString& Text, ESimSize& OutValue) { return ParseFromTable(Text, SizeNames, OutValue); }
	bool Parse(const FString& Text, ESimArmorCategory& OutValue) { return ParseFromTable(Text, ArmorCategoryNames, OutValue); }
	bool Parse(const FString& Text, ESimTerrain& OutValue) { return ParseFromTable(Text, TerrainNames, OutValue); }
	bool Parse(const FString& Text, ESimCardSlot& OutValue) { return ParseFromTable(Text, CardSlotNames, OutValue); }
	bool Parse(const FString& Text, ESimStatus& OutValue) { return ParseFromTable(Text, StatusNames, OutValue); }
	bool Parse(const FString& Text, ESimCardTarget& OutValue) { return ParseFromTable(Text, CardTargetNames, OutValue); }
	bool Parse(const FString& Text, ESimCardPick& OutValue) { return ParseFromTable(Text, CardPickNames, OutValue); }
	bool Parse(const FString& Text, ESimCardRange& OutValue) { return ParseFromTable(Text, CardRangeNames, OutValue); }
	bool Parse(const FString& Text, ESimEffectType& OutValue) { return ParseFromTable(Text, EffectTypeNames, OutValue); }
	bool Parse(const FString& Text, ESimEffectWho& OutValue) { return ParseFromTable(Text, EffectWhoNames, OutValue); }
	bool Parse(const FString& Text, ESimConditionType& OutValue) { return ParseFromTable(Text, ConditionTypeNames, OutValue); }
	bool Parse(const FString& Text, ESimReaction& OutValue) { return ParseFromTable(Text, ReactionNames, OutValue); }
	bool Parse(const FString& Text, ESimPath& OutValue) { return ParseFromTable(Text, PathNames, OutValue); }
	bool Parse(const FString& Text, ESimDeliveryKind& OutValue) { return ParseFromTable(Text, DeliveryKindNames, OutValue); }

	bool ParseWeaponTag(const FString& Text, ESimWeaponTags& OutValue)
	{
		const FString Trimmed = Text.TrimStartAndEnd();
		for (const FWeaponTagName& Entry : WeaponTagNames)
		{
			if (Trimmed.Equals(Entry.Name, ESearchCase::IgnoreCase))
			{
				OutValue = Entry.Tag;
				return true;
			}
		}
		return false;
	}
}
