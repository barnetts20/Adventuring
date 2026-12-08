// Adventuring - headless rules core.

#include "SimArea.h"

#include "Dom/JsonObject.h"
#include "SimFormulas.h"
#include "Dom/JsonValue.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SimContent.h"
#include "SimSite.h"
#include "SimWorld.h"

namespace
{
	using FAreaJsonArray = TArray<TSharedPtr<FJsonValue>>;

	constexpr uint64 AreaLayoutStream = 401;

	const TCHAR* const AreaRoleNames[] = { TEXT("exit"), TEXT("social"), TEXT("rest"), TEXT("shop"), TEXT("temple"), TEXT("landmark"), TEXT("wild"), TEXT("site") };
	static_assert(UE_ARRAY_COUNT(AreaRoleNames) == static_cast<int32>(ESimLocationRole::Count), "a name per location role");
	const TCHAR* const AreaOutcomeNames[] = { TEXT("none"), TEXT("loot"), TEXT("rumor"), TEXT("blessing"), TEXT("fight"), TEXT("harm") };
	static_assert(UE_ARRAY_COUNT(AreaOutcomeNames) == static_cast<int32>(ESimAreaOutcome::Count), "a name per area outcome");

	FString AreaJsonString(const FJsonObject& Obj, const TCHAR* Field)
	{
		FString Out;
		Obj.TryGetStringField(Field, Out);
		return Out;
	}

	TArray<FString> AreaJsonStrings(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FString> Out;
		const FAreaJsonArray* Values = nullptr;
		if (Obj.TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				if (Value.IsValid())
				{
					Out.Add(Value->AsString());
				}
			}
		}
		return Out;
	}

	TArray<FName> AreaJsonNames(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FName> Out;
		for (const FString& Text : AreaJsonStrings(Obj, Field))
		{
			Out.Add(FName(*Text));
		}
		return Out;
	}

	/** [min, max] pair field. */
	void AreaJsonRange(const FJsonObject& Obj, const TCHAR* Field, int32& OutMin, int32& OutMax)
	{
		const FAreaJsonArray* Values = nullptr;
		if (Obj.TryGetArrayField(Field, Values) && Values->Num() == 2 && (*Values)[0].IsValid() && (*Values)[1].IsValid())
		{
			OutMin = FMath::RoundToInt((*Values)[0]->AsNumber());
			OutMax = FMath::Max(OutMin, FMath::RoundToInt((*Values)[1]->AsNumber()));
		}
	}

	int32 AreaDC(const FSimAreaRules& Rules, int32 Difficulty, int32 Level)
	{
		const int32 Base = Difficulty <= 0 ? Rules.DCEasy : (Difficulty == 1 ? Rules.DCMedium : Rules.DCHard);
		return Base + FMath::Max(0, Level - 1) / 2;
	}

	FName AreaFamilyScenario(FName Family, int32 Level)
	{
		return FName(*FString::Printf(TEXT("%s_l%d"), *Family.ToString(), Level));
	}

	FString AreaStepName(ESimAreaStepKind Kind)
	{
		switch (Kind)
		{
		case ESimAreaStepKind::Enter: return TEXT("enter");
		case ESimAreaStepKind::Meet: return TEXT("meet");
		case ESimAreaStepKind::EventPassed: return TEXT("event passed");
		case ESimAreaStepKind::EventFailed: return TEXT("event failed");
		case ESimAreaStepKind::Wander: return TEXT("wandering fight");
		case ESimAreaStepKind::SecretSpotted: return TEXT("perception: spotted");
		case ESimAreaStepKind::SecretMissed: return TEXT("perception: missed");
		case ESimAreaStepKind::Site: return TEXT("dungeon");
		case ESimAreaStepKind::Leave: return TEXT("leave");
		default: return TEXT("?");
		}
	}
}

namespace SimAreaEnums
{
	const TCHAR* ToString(ESimLocationRole Role)
	{
		const int32 Index = static_cast<int32>(Role);
		return Index < static_cast<int32>(ESimLocationRole::Count) ? AreaRoleNames[Index] : TEXT("?");
	}

	const TCHAR* ToString(ESimAreaOutcome Outcome)
	{
		const int32 Index = static_cast<int32>(Outcome);
		return Index < static_cast<int32>(ESimAreaOutcome::Count) ? AreaOutcomeNames[Index] : TEXT("?");
	}

	bool Parse(const FString& Text, ESimLocationRole& Out)
	{
		for (int32 Index = 0; Index < static_cast<int32>(ESimLocationRole::Count); ++Index)
		{
			if (Text.Equals(AreaRoleNames[Index], ESearchCase::IgnoreCase))
			{
				Out = static_cast<ESimLocationRole>(Index);
				return true;
			}
		}
		return false;
	}

	bool Parse(const FString& Text, ESimAreaOutcome& Out)
	{
		for (int32 Index = 0; Index < static_cast<int32>(ESimAreaOutcome::Count); ++Index)
		{
			if (Text.Equals(AreaOutcomeNames[Index], ESearchCase::IgnoreCase))
			{
				Out = static_cast<ESimAreaOutcome>(Index);
				return true;
			}
		}
		return false;
	}
}

// ---------------------------------------------------------------------------------------------
// Rules

const FSimLocationDef* FSimAreaRules::FindLocation(FName Id) const
{
	return Locations.FindByPredicate([Id](const FSimLocationDef& Def) { return Def.Id == Id; });
}

const FSimAreaDef* FSimAreaRules::FindArea(FName Kind) const
{
	return Areas.FindByPredicate([Kind](const FSimAreaDef& Def) { return Def.Kind == Kind; });
}

bool FSimAreaRules::LoadFromString(const FString& JsonText, FSimAreaRules& Out, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	Out = FSimAreaRules();
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		OutErrors.Add(TEXT("areas.json: not valid JSON"));
		return false;
	}

	const FAreaJsonArray* Locations = nullptr;
	if (Root->TryGetArrayField(TEXT("locations"), Locations))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Locations)
		{
			const TSharedPtr<FJsonObject> Obj = Value.IsValid() ? Value->AsObject() : nullptr;
			if (!Obj.IsValid())
			{
				continue;
			}
			FSimLocationDef Def;
			const FString Id = AreaJsonString(*Obj, TEXT("id"));
			Def.Id = FName(*Id);
			Def.Name = AreaJsonString(*Obj, TEXT("name"));
			if (Id.IsEmpty() || Def.Name.IsEmpty())
			{
				OutErrors.Add(TEXT("areas.json: a location needs an 'id' and a 'name'"));
				continue;
			}
			if (Out.FindLocation(Def.Id))
			{
				OutErrors.Add(FString::Printf(TEXT("areas.json: location '%s' is listed twice"), *Id));
				continue;
			}
			if (!SimAreaEnums::Parse(AreaJsonString(*Obj, TEXT("role")), Def.Role))
			{
				OutErrors.Add(FString::Printf(TEXT("areas.json: location '%s' has an unknown role"), *Id));
			}
			Def.Names = AreaJsonStrings(*Obj, TEXT("names"));
			Def.NpcRoles = AreaJsonStrings(*Obj, TEXT("npcs"));
			Out.Locations.Add(Def);
		}
	}

	const FAreaJsonArray* Areas = nullptr;
	if (Root->TryGetArrayField(TEXT("areas"), Areas))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Areas)
		{
			const TSharedPtr<FJsonObject> Obj = Value.IsValid() ? Value->AsObject() : nullptr;
			if (!Obj.IsValid())
			{
				continue;
			}
			FSimAreaDef Def;
			const FString Kind = AreaJsonString(*Obj, TEXT("kind"));
			Def.Kind = FName(*Kind);
			Def.Exit = FName(*AreaJsonString(*Obj, TEXT("exit")));
			Def.Required = AreaJsonNames(*Obj, TEXT("required"));
			Def.Optional = AreaJsonNames(*Obj, TEXT("optional"));
			AreaJsonRange(*Obj, TEXT("optionalCount"), Def.OptionalMin, Def.OptionalMax);
			Obj->TryGetNumberField(TEXT("eventPercent"), Def.EventPercent);
			Obj->TryGetNumberField(TEXT("wanderPercent"), Def.WanderPercent);
			const FSimLocationDef* Exit = Out.FindLocation(Def.Exit);
			if (Kind.IsEmpty() || !Exit || Exit->Role != ESimLocationRole::Exit)
			{
				OutErrors.Add(FString::Printf(TEXT("areas.json: area '%s' needs a 'kind' and an exit location with role 'exit'"), *Kind));
				continue;
			}
			for (const FName Id : Def.Required)
			{
				if (!Out.FindLocation(Id) || Out.FindLocation(Id)->Role == ESimLocationRole::Exit)
				{
					OutErrors.Add(FString::Printf(TEXT("areas.json: area '%s' requires unknown or exit location '%s'"), *Kind, *Id.ToString()));
				}
			}
			for (const FName Id : Def.Optional)
			{
				if (!Out.FindLocation(Id) || Out.FindLocation(Id)->Role == ESimLocationRole::Exit)
				{
					OutErrors.Add(FString::Printf(TEXT("areas.json: area '%s' offers unknown or exit location '%s'"), *Kind, *Id.ToString()));
				}
			}
			if (Def.OptionalMax > Def.Optional.Num())
			{
				OutErrors.Add(FString::Printf(TEXT("areas.json: area '%s' wants up to %d optional locations of %d"), *Kind, Def.OptionalMax, Def.Optional.Num()));
			}
			const TSharedPtr<FJsonObject>* BySize = nullptr;
			if (Obj->TryGetObjectField(TEXT("bySize"), BySize) && BySize && BySize->IsValid())
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*BySize)->Values)
				{
					ESimZoneSize Size = ESimZoneSize::Medium;
					const TSharedPtr<FJsonObject> SizeObj = Pair.Value.IsValid() ? Pair.Value->AsObject() : nullptr;
					if (!SimWorldEnums::ParseSize(Pair.Key, Size) || !SizeObj.IsValid())
					{
						OutErrors.Add(FString::Printf(TEXT("areas.json: area '%s' bySize keys are small, medium, large, huge or vast, each {optionalCount, extra}"), *Kind));
						continue;
					}
					const int32 Slot = static_cast<int32>(Size);
					int32 Min = Def.OptionalMin;
					int32 Max = Def.OptionalMax;
					if (SizeObj->HasField(TEXT("optionalCount")))
					{
						AreaJsonRange(*SizeObj, TEXT("optionalCount"), Min, Max);
						Def.bOptionalFor[Slot] = true;
						Def.OptionalFor[Slot] = FIntPoint(Min, Max);
						if (Max > Def.Optional.Num())
						{
							OutErrors.Add(FString::Printf(TEXT("areas.json: area '%s' (%s) wants up to %d optional locations of %d"), *Kind, *Pair.Key, Max, Def.Optional.Num()));
						}
					}
					Def.ExtraFor[Slot] = AreaJsonNames(*SizeObj, TEXT("extra"));
					for (const FName Id : Def.ExtraFor[Slot])
					{
						const FSimLocationDef* Extra = Out.FindLocation(Id);
						if (!Extra || Extra->Role == ESimLocationRole::Exit || Extra->Role == ESimLocationRole::Site)
						{
							OutErrors.Add(FString::Printf(TEXT("areas.json: area '%s' (%s) adds unknown, exit or site location '%s'"), *Kind, *Pair.Key, *Id.ToString()));
						}
					}
				}
			}
			Out.Areas.Add(Def);
		}
	}

	const FAreaJsonArray* Events = nullptr;
	if (Root->TryGetArrayField(TEXT("events"), Events))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Events)
		{
			const TSharedPtr<FJsonObject> Obj = Value.IsValid() ? Value->AsObject() : nullptr;
			if (!Obj.IsValid())
			{
				continue;
			}
			FSimAreaEventDef Def;
			const FString Id = AreaJsonString(*Obj, TEXT("id"));
			Def.Id = FName(*Id);
			Def.Text = AreaJsonString(*Obj, TEXT("text"));
			Def.Where = AreaJsonNames(*Obj, TEXT("where"));
			Def.Skills = AreaJsonNames(*Obj, TEXT("skills"));
			const FString Dc = AreaJsonString(*Obj, TEXT("dc"));
			Def.Difficulty = Dc.Equals(TEXT("easy"), ESearchCase::IgnoreCase) ? 0 : (Dc.Equals(TEXT("hard"), ESearchCase::IgnoreCase) ? 2 : 1);
			const FString Fight = AreaJsonString(*Obj, TEXT("fight"));
			Def.FightFamily = Fight.IsEmpty() ? NAME_None : FName(*Fight);
			bool bOk = !Id.IsEmpty() && !Def.Text.IsEmpty() && Def.Where.Num() > 0 && Def.Skills.Num() > 0;
			bOk = SimChecks::Parse(AreaJsonString(*Obj, TEXT("kind")), Def.Kind) && bOk;
			bOk = SimAreaEnums::Parse(AreaJsonString(*Obj, TEXT("pass")), Def.Pass) && bOk;
			bOk = SimAreaEnums::Parse(AreaJsonString(*Obj, TEXT("fail")), Def.Fail) && bOk;
			if (!bOk)
			{
				OutErrors.Add(FString::Printf(TEXT("areas.json: event '%s' needs id, text, where, a check kind, skills, and pass/fail outcomes"), *Id));
				continue;
			}
			for (const FName Where : Def.Where)
			{
				if (!Out.FindLocation(Where))
				{
					OutErrors.Add(FString::Printf(TEXT("areas.json: event '%s' happens at unknown location '%s'"), *Id, *Where.ToString()));
				}
			}
			Out.Events.Add(Def);
		}
	}

	Out.NpcNames = AreaJsonStrings(*Root, TEXT("npcNames"));
	AreaJsonRange(*Root, TEXT("npcsPerLocation"), Out.NpcsMin, Out.NpcsMax);
	const FAreaJsonArray* Dispositions = nullptr;
	if (Root->TryGetArrayField(TEXT("dispositions"), Dispositions))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Dispositions)
		{
			const TSharedPtr<FJsonObject> Obj = Value.IsValid() ? Value->AsObject() : nullptr;
			if (Obj.IsValid())
			{
				int32 Weight = 1;
				Obj->TryGetNumberField(TEXT("weight"), Weight);
				Out.Dispositions.Add(TPair<FName, int32>(FName(*AreaJsonString(*Obj, TEXT("id"))), FMath::Max(0, Weight)));
			}
		}
	}
	if (Out.Locations.Num() == 0 || Out.Areas.Num() == 0)
	{
		OutErrors.Add(TEXT("areas.json: needs 'locations' and 'areas'"));
	}
	return OutErrors.Num() == StartErrors;
}

bool FSimAreaRules::LoadFromDirectory(const FString& Directory, FSimAreaRules& Out, TArray<FString>& OutErrors)
{
	FString Text;
	const FString Path = FPaths::Combine(Directory, TEXT("areas.json"));
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		OutErrors.Add(FString::Printf(TEXT("areas.json: could not read %s"), *Path));
		return false;
	}
	return LoadFromString(Text, Out, OutErrors);
}

bool FSimAreaRules::Validate(const FSimWorldRules& World, const FSimContent& Content, const FSimUtilityContent& Utility, const FSimSiteTemplates& Sites,
	TArray<FString>& OutErrors) const
{
	const int32 StartErrors = OutErrors.Num();
	TArray<int32> Levels;
	for (const int32 Level : World.LevelByDanger)
	{
		Levels.AddUnique(Level);
	}
	for (const FSimZoneKindDef& Kind : World.Kinds)
	{
		const FSimAreaDef* Area = FindArea(Kind.Id);
		if (!Area)
		{
			OutErrors.Add(FString::Printf(TEXT("areas.json: no area for zone kind '%s'"), *Kind.Id.ToString()));
			continue;
		}
		const bool bHasSite = Area->Required.ContainsByPredicate([this](FName Id) { return FindLocation(Id)->Role == ESimLocationRole::Site; });
		const bool bOptionalSite = Area->Optional.ContainsByPredicate([this](FName Id) { return FindLocation(Id)->Role == ESimLocationRole::Site; });
		if (bHasSite != !Kind.AreaTemplate.IsNone() || bOptionalSite)
		{
			OutErrors.Add(FString::Printf(TEXT("areas.json: area '%s' needs a required site location exactly when world.json gives the kind a dungeon"),
				*Kind.Id.ToString()));
		}
		if (!Kind.AreaTemplate.IsNone())
		{
			const FSimSiteTemplate* Template = Sites.Find(Kind.AreaTemplate);
			if (!Template)
			{
				OutErrors.Add(FString::Printf(TEXT("world.json: kind '%s' uses unknown site template '%s'"), *Kind.Id.ToString(), *Kind.AreaTemplate.ToString()));
			}
			else
			{
				for (const int32 Level : Levels)
				{
					bool bPool = false;
					for (const TPair<int32, FSimSiteLevelPool>& Pool : Template->Pools)
					{
						bPool = bPool || Pool.Key <= Level;
					}
					if (!bPool)
					{
						OutErrors.Add(FString::Printf(TEXT("sites.json: '%s' has no encounter pool for level %d"), *Kind.AreaTemplate.ToString(), Level));
					}
				}
			}
		}
		for (const FSimSecretFeature& Feature : Kind.Features)
		{
			if (!Feature.Location.IsNone() && !Area->Required.Contains(Feature.Location) && !Area->Optional.Contains(Feature.Location))
			{
				OutErrors.Add(FString::Printf(TEXT("world.json: kind '%s' hides an entrance at '%s', which its area can't hold"), *Kind.Id.ToString(),
					*Feature.Location.ToString()));
			}
			for (const FName Skill : Feature.Skills)
			{
				if (!Utility.FindSkill(Skill))
				{
					OutErrors.Add(FString::Printf(TEXT("world.json: kind '%s' entrance uses unknown skill '%s'"), *Kind.Id.ToString(), *Skill.ToString()));
				}
			}
		}
	}
	for (const FSimAreaEventDef& Event : Events)
	{
		for (const FName Skill : Event.Skills)
		{
			if (!Utility.FindSkill(Skill))
			{
				OutErrors.Add(FString::Printf(TEXT("areas.json: event '%s' uses unknown skill '%s'"), *Event.Id.ToString(), *Skill.ToString()));
			}
		}
		if (!Event.FightFamily.IsNone())
		{
			for (const int32 Level : Levels)
			{
				const FName Scenario = AreaFamilyScenario(Event.FightFamily, Level);
				if (!Content.FindScenario(Scenario))
				{
					OutErrors.Add(FString::Printf(TEXT("areas.json: event '%s' fights '%s' at level %d, which isn't a scenario"), *Event.Id.ToString(),
						*Scenario.ToString(), Level));
				}
			}
		}
	}
	// Hostile pools: a tier's fights are at that tier's level, and each family has every level (areas are rescaled as danger moves).
	for (const TPair<int32, TArray<FName>>& Pool : World.Hostile)
	{
		const int32 TierLevel = World.LevelFor(Pool.Key);
		for (const FName Scenario : Pool.Value)
		{
			if (SimArea::ScenarioAtLevel(Scenario, TierLevel) != Scenario)
			{
				OutErrors.Add(FString::Printf(TEXT("world.json: hostile tier %d is level %d, but '%s' is another level"), Pool.Key, TierLevel, *Scenario.ToString()));
			}
			for (const int32 Level : Levels)
			{
				const FName AtLevel = SimArea::ScenarioAtLevel(Scenario, Level);
				if (!Content.FindScenario(AtLevel))
				{
					OutErrors.Add(FString::Printf(TEXT("world.json: hostile '%s' has no level %d scenario ('%s')"), *Scenario.ToString(), Level, *AtLevel.ToString()));
				}
			}
		}
	}
	return OutErrors.Num() == StartErrors;
}

// ---------------------------------------------------------------------------------------------
// Areas

int32 FSimArea::Find(FName LocationId) const
{
	for (const FSimAreaLocation& Location : Locations)
	{
		if (Location.Id == LocationId)
		{
			return Location.Index;
		}
	}
	return INDEX_NONE;
}

int32 FSimArea::SiteLocation() const
{
	for (const FSimAreaLocation& Location : Locations)
	{
		if (Location.Role == ESimLocationRole::Site)
		{
			return Location.Index;
		}
	}
	return INDEX_NONE;
}

FSimSense FSimPartySenses::BestFor(const TArray<FName>& CheckSkills, FName& OutSkill) const
{
	FSimSense Best;
	OutSkill = NAME_None;
	for (const FName Skill : CheckSkills)
	{
		const FSimSense* Sense = Skills.Find(Skill);
		if (Sense && (Best.Hero == INDEX_NONE || Sense->Modifier > Best.Modifier))
		{
			Best = *Sense;
			OutSkill = Skill;
		}
	}
	return Best;
}

namespace SimArea
{
	FName ScenarioAtLevel(FName Scenario, int32 Level)
	{
		const FString Id = Scenario.ToString();
		int32 Cut = Id.Len();
		while (Cut > 0 && FChar::IsDigit(Id[Cut - 1]))
		{
			--Cut;
		}
		if (Scenario.IsNone() || Cut == Id.Len() || Cut < 3 || Id.Mid(Cut - 2, 2) != TEXT("_l"))
		{
			return Scenario;
		}
		return FName(*FString::Printf(TEXT("%s%d"), *Id.Left(Cut), Level));
	}

	bool Rescale(const FSimAreaRules& Rules, FSimArea& Area, int32 Level)
	{
		Level = FMath::Max(1, Level);
		if (Area.Level == Level)
		{
			return false;
		}
		const int32 DCShift = (Level - 1) / 2 - (Area.Level - 1) / 2;
		for (FSimAreaLocation& Location : Area.Locations)
		{
			Location.WanderScenario = ScenarioAtLevel(Location.WanderScenario, Level);
			Location.FailScenario = ScenarioAtLevel(Location.FailScenario, Level);
			if (!Location.Event.IsNone())
			{
				Location.EventCheck.DC += DCShift;
			}
		}
		Area.Level = Level;
		return true;
	}

	bool Generate(const FSimAreaRules& Rules, const FSimWorldRules& WorldRules, const FSimWorld& World, int32 ZoneIndex,
		FSimArea& OutArea, TArray<FString>& OutErrors, int32 DangerBonus)
	{
		OutArea = FSimArea();
		if (!World.Zones.IsValidIndex(ZoneIndex))
		{
			OutErrors.Add(TEXT("Area: no such zone"));
			return false;
		}
		const FSimWorldZone& Zone = World.Zones[ZoneIndex];
		const FSimAreaDef* Def = Rules.FindArea(Zone.Kind);
		if (!Def)
		{
			OutErrors.Add(FString::Printf(TEXT("Area: no area for zone kind '%s'"), *Zone.Kind.ToString()));
			return false;
		}
		FSimRng Rng(Zone.Seed, AreaLayoutStream);
		OutArea.Zone = ZoneIndex;
		OutArea.Kind = Zone.Kind;
		OutArea.Name = Zone.Name;
		const int32 Danger = FMath::Clamp(Zone.Danger + DangerBonus, 1, FMath::Max(1, WorldRules.MaxDanger));
		OutArea.Level = WorldRules.LevelFor(Danger);
		OutArea.Seed = Zone.Seed;

		// Which locations: the exit, the required ones, some optional ones, and any a hidden entrance needs.
		TArray<FName> Ids = { Def->Exit };
		Ids.Append(Def->Required);
		TArray<FName> Optional = Def->Optional;
		for (int32 Index = Optional.Num() - 1; Index > 0; --Index)
		{
			Optional.Swap(Index, Rng.RangeInclusive(0, Index));
		}
		const int32 Slot = static_cast<int32>(Zone.Size);
		const FIntPoint OptionalRange = Def->bOptionalFor[Slot] ? Def->OptionalFor[Slot] : FIntPoint(Def->OptionalMin, Def->OptionalMax);
		const int32 OptionalCount = FMath::Min(Optional.Num(), Rng.RangeInclusive(OptionalRange.X, OptionalRange.Y));
		for (int32 Index = 0; Index < OptionalCount; ++Index)
		{
			Ids.AddUnique(Optional[Index]);
		}
		// A bigger zone's extra places, which may repeat (a second inn).
		Ids.Append(Def->ExtraFor[Slot]);
		const TArray<int32> Secrets = World.SecretsIn(ZoneIndex);
		for (const int32 Secret : Secrets)
		{
			const FName Where = World.Zones[Secret].Entrance.Location;
			if (!Where.IsNone() && Rules.FindLocation(Where))
			{
				Ids.AddUnique(Where);
			}
		}
		// The dungeon is the far end of the area: keep the site last.
		Ids.StableSort([&Rules](const FName& A, const FName& B)
		{
			const bool bSiteA = Rules.FindLocation(A) && Rules.FindLocation(A)->Role == ESimLocationRole::Site;
			const bool bSiteB = Rules.FindLocation(B) && Rules.FindLocation(B)->Role == ESimLocationRole::Site;
			return !bSiteA && bSiteB;
		});

		TArray<FString> NamesLeft = Rules.NpcNames;
		int32 DispositionTotal = 0;
		for (const TPair<FName, int32>& Pair : Rules.Dispositions)
		{
			DispositionTotal += Pair.Value;
		}
		for (const FName Id : Ids)
		{
			const FSimLocationDef* LocationDef = Rules.FindLocation(Id);
			if (!LocationDef)
			{
				OutErrors.Add(FString::Printf(TEXT("Area: unknown location '%s'"), *Id.ToString()));
				return false;
			}
			FSimAreaLocation& Location = OutArea.Locations.AddDefaulted_GetRef();
			Location.Index = OutArea.Locations.Num() - 1;
			Location.Id = Id;
			Location.Role = LocationDef->Role;
			Location.Name = LocationDef->Names.Num() > 0 ? LocationDef->Names[Rng.RangeInclusive(0, LocationDef->Names.Num() - 1)] : LocationDef->Name;
			// A second of the same place gets its own name, or is told apart by its quarter.
			const auto Taken = [&OutArea, &Location](const FString& Name)
			{
				return OutArea.Locations.ContainsByPredicate([&](const FSimAreaLocation& Other) { return &Other != &Location && Other.Name == Name; });
			};
			for (int32 Try = 0; Try < 6 && LocationDef->Names.Num() > 1 && Taken(Location.Name); ++Try)
			{
				Location.Name = LocationDef->Names[Rng.RangeInclusive(0, LocationDef->Names.Num() - 1)];
			}
			static const TCHAR* const Quarters[] = { TEXT("north"), TEXT("south"), TEXT("east"), TEXT("west"), TEXT("old"), TEXT("new"), TEXT("upper"), TEXT("lower") };
			const FString Plain = Location.Name;
			for (int32 Quarter = 0; Quarter < 8 && Taken(Location.Name); ++Quarter)
			{
				Location.Name = FString::Printf(TEXT("%s in the %s quarter"), *Plain, Quarters[Quarter]);
			}

			if (LocationDef->NpcRoles.Num() > 0)
			{
				const int32 Count = Rng.RangeInclusive(Rules.NpcsMin, Rules.NpcsMax);
				for (int32 Npc = 0; Npc < Count; ++Npc)
				{
					FSimAreaNpc& Person = Location.Npcs.AddDefaulted_GetRef();
					Person.Role = LocationDef->NpcRoles[Rng.RangeInclusive(0, LocationDef->NpcRoles.Num() - 1)];
					if (NamesLeft.Num() > 0)
					{
						const int32 Pick = Rng.RangeInclusive(0, NamesLeft.Num() - 1);
						Person.Name = NamesLeft[Pick];
						NamesLeft.RemoveAt(Pick);
					}
					else
					{
						Person.Name = FString::Printf(TEXT("the %s"), *Person.Role);
					}
					if (DispositionTotal > 0)
					{
						int32 Roll = Rng.RangeInclusive(1, DispositionTotal);
						for (const TPair<FName, int32>& Pair : Rules.Dispositions)
						{
							Roll -= Pair.Value;
							if (Roll <= 0)
							{
								Person.Disposition = Pair.Key;
								break;
							}
						}
					}
				}
			}

			if (Location.Role == ESimLocationRole::Site)
			{
				Location.SiteTemplate = Zone.AreaTemplate;
				Location.SiteSeed = Zone.Seed * 31 + 7;
				if (Zone.AreaTemplate.IsNone())
				{
					OutErrors.Add(FString::Printf(TEXT("Area: %s has a site location but its kind has no dungeon"), *Zone.Name));
				}
				continue;
			}
			if (Location.Role == ESimLocationRole::Exit)
			{
				continue;
			}
			if (Location.Role == ESimLocationRole::Wild && Rng.RangeInclusive(1, 100) <= Def->WanderPercent)
			{
				Location.WanderScenario = SimWorld::PickHostile(WorldRules, Danger, Rng);
			}
			if (Rng.RangeInclusive(1, 100) <= Def->EventPercent)
			{
				TArray<const FSimAreaEventDef*> Fits;
				for (const FSimAreaEventDef& Event : Rules.Events)
				{
					if (Event.Where.Contains(Id))
					{
						Fits.Add(&Event);
					}
				}
				if (Fits.Num() > 0)
				{
					const FSimAreaEventDef& Event = *Fits[Rng.RangeInclusive(0, Fits.Num() - 1)];
					Location.Event = Event.Id;
					Location.EventText = Event.Text;
					Location.EventCheck.Kind = Event.Kind;
					Location.EventCheck.Skills = Event.Skills;
					Location.EventCheck.DC = AreaDC(Rules, Event.Difficulty, OutArea.Level);
					Location.EventCheck.Stakes = Event.Fail == ESimAreaOutcome::Fight || Event.Fail == ESimAreaOutcome::Harm ? 2 : 1;
					Location.Pass = Event.Pass;
					Location.Fail = Event.Fail;
					if (Event.Fail == ESimAreaOutcome::Fight)
					{
						Location.FailScenario = Event.FightFamily.IsNone() ? SimWorld::PickHostile(WorldRules, Danger, Rng)
							: AreaFamilyScenario(Event.FightFamily, OutArea.Level);
					}
				}
			}
		}

		// Hidden entrances: where the feature says, else a random place that isn't the exit or the dungeon.
		for (const int32 Secret : Secrets)
		{
			const FSimWorldZone& Hidden = World.Zones[Secret];
			int32 Where = OutArea.Find(Hidden.Entrance.Location);
			if (Where == INDEX_NONE)
			{
				TArray<int32> Spots;
				for (const FSimAreaLocation& Location : OutArea.Locations)
				{
					if (Location.Role != ESimLocationRole::Exit && Location.Role != ESimLocationRole::Site)
					{
						Spots.Add(Location.Index);
					}
				}
				Where = Spots.Num() > 0 ? Spots[Rng.RangeInclusive(0, Spots.Num() - 1)] : 0;
			}
			FSimAreaSecret& Entrance = OutArea.Locations[Where].Secrets.AddDefaulted_GetRef();
			Entrance.Zone = Secret;
			Entrance.Text = Hidden.Entrance.Text;
			Entrance.Check.Kind = ESimCheckKind::Search;
			Entrance.Check.Skills = Hidden.Entrance.Skills;
			Entrance.Check.DC = Hidden.EntranceDC;
			Entrance.Check.Stakes = 2;
		}
		return true;
	}

	FString Describe(const FSimArea& Area, const FSimWorld& World)
	{
		FString Text = FString::Printf(TEXT("%s (%s, level %d): %d locations\n"), *Area.Name, *Area.Kind.ToString(), Area.Level, Area.Locations.Num());
		for (const FSimAreaLocation& Location : Area.Locations)
		{
			Text += FString::Printf(TEXT("- %s [%s]"), *Location.Name, SimAreaEnums::ToString(Location.Role));
			if (Location.Npcs.Num() > 0)
			{
				FString People;
				for (const FSimAreaNpc& Npc : Location.Npcs)
				{
					People += FString::Printf(TEXT("%s%s the %s (%s)"), People.IsEmpty() ? TEXT("") : TEXT(", "), *Npc.Name, *Npc.Role, *Npc.Disposition.ToString());
				}
				Text += TEXT(": ") + People;
			}
			if (!Location.Event.IsNone())
			{
				FString Skills;
				for (const FName Skill : Location.EventCheck.Skills)
				{
					Skills += (Skills.IsEmpty() ? TEXT("") : TEXT("/")) + Skill.ToString();
				}
				Text += FString::Printf(TEXT("; event: %s (%s DC %d, pass %s, fail %s%s)"), *Location.EventText, *Skills, Location.EventCheck.DC,
					SimAreaEnums::ToString(Location.Pass), SimAreaEnums::ToString(Location.Fail),
					Location.FailScenario.IsNone() ? TEXT("") : *FString::Printf(TEXT(" %s"), *Location.FailScenario.ToString()));
			}
			if (!Location.WanderScenario.IsNone())
			{
				Text += FString::Printf(TEXT("; wandering fight: %s"), *Location.WanderScenario.ToString());
			}
			if (!Location.SiteTemplate.IsNone())
			{
				Text += FString::Printf(TEXT("; dungeon: %s"), *Location.SiteTemplate.ToString());
			}
			for (const FSimAreaSecret& Secret : Location.Secrets)
			{
				FString Skills;
				for (const FName Skill : Secret.Check.Skills)
				{
					Skills += (Skills.IsEmpty() ? TEXT("") : TEXT("/")) + Skill.ToString();
				}
				Text += FString::Printf(TEXT("; hidden way %s to %s (%s DC %d)"), *Secret.Text, *World.Zones[Secret.Zone].Name, *Skills, Secret.Check.DC);
			}
			Text += TEXT("\n");
		}
		return Text;
	}

	namespace
	{
		TArray<int32> AreaLivingHeroes(const FSimPartyState& Party)
		{
			TArray<int32> Out;
			for (int32 Index = 0; Index < Party.Heroes.Num(); ++Index)
			{
				if (Party.Heroes[Index].IsAlive())
				{
					Out.Add(Index);
				}
			}
			return Out;
		}

		/** Outcomes of an event: a rumor goes on the map, a blessing heals, harm hurts (never below 1 HP: a scrape, not a death). */
		void AreaApply(FSimAreaStep& Step, ESimAreaOutcome Outcome, const FSimWorld& World, FSimWorldKnowledge& Knowledge, const FSimArea& Area,
			FSimPartyState& Party, const FSimCampaignRules& Rules, FSimRng& Rng)
		{
			Step.Outcome = Outcome;
			if (Outcome == ESimAreaOutcome::Rumor)
			{
				Step.Zone = SimWorld::RevealRumor(World, Knowledge, Rng);
			}
			else if (Outcome == ESimAreaOutcome::Blessing)
			{
				for (const int32 Index : AreaLivingHeroes(Party))
				{
					FSimHeroState& Hero = Party.Heroes[Index];
					Hero.HP = FMath::Min(Hero.MaxHP(Rules), Hero.HP + FSimRange(1.0, 6.0).RollWhole(Rng) + Area.Level);
				}
			}
			else if (Outcome == ESimAreaOutcome::Harm)
			{
				const TArray<int32> Heroes = AreaLivingHeroes(Party);
				if (Heroes.Num() > 0)
				{
					FSimHeroState& Hero = Party.Heroes[Heroes[Rng.RangeInclusive(0, Heroes.Num() - 1)]];
					Hero.HP = FMath::Max(1, Hero.HP - FSimRange::Steps(1 + Area.Level / 2, 6).RollWhole(Rng));
				}
			}
		}
	}

	bool ResolveEvent(const FSimWorld& World, FSimWorldKnowledge& Knowledge, const FSimArea& Area, int32 LocationIndex,
		const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party, const FSimAreaExploreOptions& Options,
		FSimRng& Rng, FSimAreaStep& OutStep)
	{
		if (!Area.Locations.IsValidIndex(LocationIndex) || Area.Locations[LocationIndex].Event.IsNone() || Party.IsWiped())
		{
			return false;
		}
		const FSimAreaLocation& Location = Area.Locations[LocationIndex];
		const FSimCheckResult Check = SimChecks::Resolve(Utility, Sheets, Party, Location.EventCheck, Options.Policy, Rng);
		OutStep = FSimAreaStep();
		OutStep.Kind = Check.bPassed ? ESimAreaStepKind::EventPassed : ESimAreaStepKind::EventFailed;
		OutStep.Location = LocationIndex;
		OutStep.Text = Location.EventText;
		OutStep.Margin = Check.Margin;
		AreaApply(OutStep, Check.bPassed ? Location.Pass : Location.Fail, World, Knowledge, Area, Party, Options.Rules, Rng);
		if (!Check.bPassed && Location.Fail == ESimAreaOutcome::Fight)
		{
			OutStep.Scenario = Location.FailScenario;
		}
		return true;
	}

	FSimPartySenses Senses(const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, const FSimPartyState& Party)
	{
		FSimPartySenses Out;
		for (const TPair<FName, FSimSkillDef>& Skill : Utility.Skills)
		{
			FSimSense Best;
			for (int32 Index = 0; Index < Sheets.Num() && Index < Party.Heroes.Num(); ++Index)
			{
				if (!Party.Heroes[Index].IsAlive())
				{
					continue;
				}
				const int32 Modifier = Sheets[Index].SkillModifier(Utility, Skill.Key);
				if (Best.Hero == INDEX_NONE || Modifier > Best.Modifier)
				{
					Best.Hero = Index;
					Best.Name = Party.Heroes[Index].Name;
					Best.Modifier = Modifier;
				}
			}
			if (Best.Hero != INDEX_NONE)
			{
				Out.Skills.Add(Skill.Key, Best);
			}
		}
		return Out;
	}

	TArray<FSimAreaStep> Perceive(const FSimWorld& World, FSimWorldKnowledge& Knowledge, const FSimArea& Area, int32 LocationIndex,
		const FSimPartySenses& PartySenses, bool bAdvantage, FSimRng& Rng)
	{
		TArray<FSimAreaStep> Steps;
		if (!Area.Locations.IsValidIndex(LocationIndex))
		{
			return Steps;
		}
		for (const FSimAreaSecret& Secret : Area.Locations[LocationIndex].Secrets)
		{
			if (Knowledge.IsKnown(Secret.Zone))
			{
				continue;
			}
			FName Skill;
			const FSimSense Sense = PartySenses.BestFor(Secret.Check.Skills, Skill);
			if (Sense.Hero == INDEX_NONE)
			{
				continue;
			}
			const int32 First = Rng.RollPercent();
			const int32 Roll = bAdvantage ? FMath::Max(First, Rng.RollPercent()) : First;
			const bool bSpotted = SimFormulas::CheckPasses(Roll, Sense.Modifier, Secret.Check.DC);
			FSimAreaStep& Step = Steps.AddDefaulted_GetRef();
			Step.Kind = bSpotted ? ESimAreaStepKind::SecretSpotted : ESimAreaStepKind::SecretMissed;
			Step.Location = LocationIndex;
			Step.Text = Secret.Text;
			Step.Zone = Secret.Zone;
			Step.Margin = SimFormulas::CheckMargin(Roll, Sense.Modifier, Secret.Check.DC);
			Step.Hero = Sense.Hero;
			Step.Skill = Skill;
			Step.Roll = Roll;
			Step.DC = Secret.Check.DC;
			if (bSpotted)
			{
				SimWorld::Discover(World, Knowledge, Secret.Zone);
			}
		}
		return Steps;
	}

	FSimAreaVisit Explore(const FSimAreaRules& Rules, const FSimWorld& World, FSimWorldKnowledge& Knowledge, const FSimArea& Area,
		const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party, const FSimAreaExploreOptions& Options, FSimRng& Rng)
	{
		FSimAreaVisit Visit;
		const auto AddStep = [&Visit](ESimAreaStepKind Kind, int32 Location, const FString& Text) -> FSimAreaStep&
		{
			FSimAreaStep& Step = Visit.Steps.AddDefaulted_GetRef();
			Step.Kind = Kind;
			Step.Location = Location;
			Step.Text = Text;
			return Step;
		};

		AddStep(ESimAreaStepKind::Enter, 0, Area.Locations.Num() > 0 ? Area.Locations[0].Name : Area.Name);
		const FSimPartySenses PartySenses = Senses(Utility, Sheets, Party);
		for (const FSimAreaLocation& Location : Area.Locations)
		{
			if (Options.bPerceive && !Party.IsWiped())
			{
				for (const FSimAreaStep& Step : Perceive(World, Knowledge, Area, Location.Index, PartySenses, false, Rng))
				{
					Visit.Steps.Add(Step);
					Visit.SecretsFound += Step.Kind == ESimAreaStepKind::SecretSpotted ? 1 : 0;
					Visit.SecretsMissed += Step.Kind == ESimAreaStepKind::SecretMissed ? 1 : 0;
				}
			}
			if (Location.Index == 0 || Party.IsWiped())
			{
				continue;
			}
			if (Location.Role == ESimLocationRole::Site)
			{
				AddStep(ESimAreaStepKind::Site, Location.Index, Location.SiteTemplate.ToString());
				if (Options.bSkipSite)
				{
					continue;
				}
			}
			for (const FSimAreaNpc& Npc : Location.Npcs)
			{
				AddStep(ESimAreaStepKind::Meet, Location.Index, FString::Printf(TEXT("%s the %s (%s)"), *Npc.Name, *Npc.Role, *Npc.Disposition.ToString()));
				Visit.Npcs++;
			}
			if (!Location.WanderScenario.IsNone())
			{
				AddStep(ESimAreaStepKind::Wander, Location.Index, Location.Name).Scenario = Location.WanderScenario;
				Visit.Fights++;
			}
			FSimAreaStep EventStep;
			if (ResolveEvent(World, Knowledge, Area, Location.Index, Utility, Sheets, Party, Options, Rng, EventStep))
			{
				Visit.Steps.Add(EventStep);
				Visit.EventsPassed += EventStep.Kind == ESimAreaStepKind::EventPassed ? 1 : 0;
				Visit.EventsFailed += EventStep.Kind == ESimAreaStepKind::EventFailed ? 1 : 0;
				Visit.Fights += EventStep.Scenario.IsNone() ? 0 : 1;
				Visit.Rumors += EventStep.Outcome == ESimAreaOutcome::Rumor && EventStep.Zone != INDEX_NONE ? 1 : 0;
			}
		}
		AddStep(ESimAreaStepKind::Leave, 0, Area.Locations.Num() > 0 ? Area.Locations[0].Name : Area.Name);
		return Visit;
	}

	FString DescribeVisit(const FSimArea& Area, const FSimWorld& World, const FSimAreaVisit& Visit)
	{
		FString Text;
		for (const FSimAreaStep& Step : Visit.Steps)
		{
			const FString Where = Area.Locations.IsValidIndex(Step.Location) ? Area.Locations[Step.Location].Name : FString();
			Text += FString::Printf(TEXT("- %s, %s: %s"), *Where, *AreaStepName(Step.Kind), *Step.Text);
			if (Step.Kind == ESimAreaStepKind::EventPassed || Step.Kind == ESimAreaStepKind::EventFailed || Step.Kind == ESimAreaStepKind::SecretSpotted
				|| Step.Kind == ESimAreaStepKind::SecretMissed)
			{
				Text += FString::Printf(TEXT(" (margin %+d)"), Step.Margin);
			}
			if (Step.Outcome != ESimAreaOutcome::None)
			{
				Text += FString::Printf(TEXT(" -> %s"), SimAreaEnums::ToString(Step.Outcome));
			}
			if (!Step.Scenario.IsNone())
			{
				Text += FString::Printf(TEXT(": %s"), *Step.Scenario.ToString());
			}
			if (World.Zones.IsValidIndex(Step.Zone))
			{
				Text += FString::Printf(TEXT(" (%s)"), *World.Zones[Step.Zone].Name);
			}
			Text += TEXT("\n");
		}
		return Text;
	}
}
