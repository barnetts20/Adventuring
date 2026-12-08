// Adventuring - headless rules core.

#include "SimSaga.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/Crc.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Policies/PrettyJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SimCampaign.h"
#include "SimRng.h"
#include "SimWorld.h"
#include "SimWorldCampaign.h"

namespace
{
	using FSagaJsonArray = TArray<TSharedPtr<FJsonValue>>;

	/** The generator's own random stream (the campaign's streams are elsewhere, so generating moves none of them). */
	constexpr uint64 SagaStream = 7100;

	const TCHAR* const UseNames[] = { TEXT("spine"), TEXT("front"), TEXT("situation"), TEXT("quest"), TEXT("twist"), TEXT("hook"), TEXT("texture") };
	static_assert(UE_ARRAY_COUNT(UseNames) == static_cast<int32>(ESimTropeUse::Count), "a name per trope use");
	const TCHAR* const ViaNames[] = { TEXT("fight"), TEXT("social"), TEXT("expose"), TEXT("bargain"), TEXT("sabotage"), TEXT("ignore") };
	static_assert(UE_ARRAY_COUNT(ViaNames) == static_cast<int32>(ESimResolutionVia::Count), "a name per resolution");

	template <typename EnumType, int32 Num>
	bool SagaEnumFrom(const TCHAR* const (&Names)[Num], const FString& Text, EnumType& Out)
	{
		for (int32 Index = 0; Index < Num; ++Index)
		{
			if (Text.Equals(Names[Index], ESearchCase::IgnoreCase))
			{
				Out = static_cast<EnumType>(Index);
				return true;
			}
		}
		return false;
	}

	FString SagaString(const FJsonObject& Obj, const TCHAR* Field)
	{
		FString Out;
		Obj.TryGetStringField(Field, Out);
		return Out;
	}

	FName SagaName(const FJsonObject& Obj, const TCHAR* Field)
	{
		const FString Text = SagaString(Obj, Field);
		return Text.IsEmpty() ? NAME_None : FName(*Text);
	}

	int32 SagaInt(const FJsonObject& Obj, const TCHAR* Field, int32 Default)
	{
		int32 Out = Default;
		Obj.TryGetNumberField(Field, Out);
		return Out;
	}

	TSharedPtr<FJsonObject> SagaObject(const FJsonObject& Obj, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Out = nullptr;
		return Obj.TryGetObjectField(Field, Out) && Out ? *Out : nullptr;
	}

	const FSagaJsonArray* SagaArray(const FJsonObject& Obj, const TCHAR* Field)
	{
		const FSagaJsonArray* Out = nullptr;
		return Obj.TryGetArrayField(Field, Out) ? Out : nullptr;
	}

	TArray<FString> SagaStrings(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FString> Out;
		if (const FSagaJsonArray* Values = SagaArray(Obj, Field))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				FString Text;
				if (Value.IsValid() && Value->TryGetString(Text) && !Text.IsEmpty())
				{
					Out.Add(Text);
				}
			}
		}
		return Out;
	}

	TArray<FName> SagaNames(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FName> Out;
		for (const FString& Text : SagaStrings(Obj, Field))
		{
			Out.Add(FName(*Text));
		}
		return Out;
	}

	/** [a, b] */
	FIntPoint SagaRange(const FJsonObject& Obj, const TCHAR* Field, FIntPoint Default)
	{
		const FSagaJsonArray* Values = SagaArray(Obj, Field);
		if (!Values || Values->Num() != 2 || !(*Values)[0].IsValid() || !(*Values)[1].IsValid())
		{
			return Default;
		}
		const int32 A = FMath::RoundToInt((*Values)[0]->AsNumber());
		const int32 B = FMath::RoundToInt((*Values)[1]->AsNumber());
		return FIntPoint(FMath::Min(A, B), FMath::Max(A, B));
	}

	template <typename FnType>
	void SagaEach(const FJsonObject& Obj, const TCHAR* Field, FnType Each)
	{
		if (const FSagaJsonArray* Values = SagaArray(Obj, Field))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				const TSharedPtr<FJsonObject>* Item = nullptr;
				if (Value.IsValid() && Value->TryGetObject(Item) && Item && Item->IsValid())
				{
					Each(**Item);
				}
			}
		}
	}

	FString SagaWrite(const TSharedRef<FJsonObject>& Obj)
	{
		FString Out;
		const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Out);
		FJsonSerializer::Serialize(Obj, Writer);
		return Out;
	}

	/** A copy of an object without its 'roles' (the trope lists them by id; the generator writes them). */
	FString SagaWithoutRoles(const FJsonObject& Obj, TArray<FName>& OutRoles)
	{
		OutRoles = SagaNames(Obj, TEXT("roles"));
		const TSharedRef<FJsonObject> Copy = MakeShared<FJsonObject>();
		Copy->Values = Obj.Values;
		Copy->RemoveField(TEXT("roles"));
		return SagaWrite(Copy);
	}

	FSimTropeResolution SagaResolution(const FJsonObject& Obj, const FString& Where, TArray<FString>& OutErrors)
	{
		FSimTropeResolution Out;
		Out.Outcome = SagaName(Obj, TEXT("outcome"));
		const FString Via = SagaString(Obj, TEXT("via"));
		if (!SagaEnumFrom(ViaNames, Via, Out.Via))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: resolution '%s' has unknown via '%s'"), *Where, *Out.Outcome.ToString(), *Via));
		}
		Out.Role = SagaName(Obj, TEXT("role"));
		Out.Option = SagaString(Obj, TEXT("option"));
		Out.Step = SagaName(Obj, TEXT("step"));
		Out.Clues = SagaInt(Obj, TEXT("clues"), 0);
		Out.Cost = SagaInt(Obj, TEXT("cost"), 0);
		Out.Then = SagaName(Obj, TEXT("then"));
		return Out;
	}

	FSimTropeRole SagaRole(FName Id, const FJsonObject& Obj, const FString& Where, TArray<FString>& OutErrors)
	{
		FSimTropeRole Role;
		Role.Id = Id;
		const FString Kind = SagaString(Obj, TEXT("kind"));
		if (Kind.Equals(TEXT("zone"), ESearchCase::IgnoreCase))
		{
			Role.Kind = ESimRoleKind::Zone;
		}
		else if (!Kind.Equals(TEXT("npc"), ESearchCase::IgnoreCase))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: role '%s' needs a kind (npc or zone)"), *Where, *Id.ToString()));
		}
		Role.Archetypes = SagaNames(Obj, TEXT("archetypes"));
		Role.Tags = SagaNames(Obj, TEXT("tags"));
		if (const TSharedPtr<FJsonObject> Personality = SagaObject(Obj, TEXT("personality")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Personality->Values)
			{
				Role.Personality.Add(FName(*Pair.Key), SagaRange(*Personality, *Pair.Key, FIntPoint(-3, 3)));
			}
		}
		Role.ZoneKinds = SagaNames(Obj, TEXT("zoneKinds"));
		Role.ZoneOf = SagaName(Obj, TEXT("zoneOf"));
		Role.Location = SagaName(Obj, TEXT("location"));
		Role.Titles = SagaStrings(Obj, TEXT("titles"));
		Role.GiveTags = SagaNames(Obj, TEXT("giveTags"));
		Obj.TryGetBoolField(TEXT("guardsSecret"), Role.bGuardsSecret);
		Role.ExposedFlag = SagaName(Obj, TEXT("exposedFlag"));
		Role.Fight = SagaName(Obj, TEXT("fight"));
		Role.Attitude = SagaInt(Obj, TEXT("attitude"), 0);
		Role.Greeting = SagaString(Obj, TEXT("greeting"));
		if (Role.Kind == ESimRoleKind::Zone && (Role.ZoneOf.IsNone() == (Role.ZoneKinds.Num() == 0)))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: zone role '%s' needs exactly one of zoneOf, zoneKinds"), *Where, *Id.ToString()));
		}
		if (Role.Kind == ESimRoleKind::Npc && Role.ZoneKinds.Num() == 0 && Role.ZoneOf.IsNone())
		{
			OutErrors.Add(FString::Printf(TEXT("%s: NPC role '%s' needs zoneKinds (where they live) or zoneOf"), *Where, *Id.ToString()));
		}
		return Role;
	}

	bool SagaLoadTrope(const FJsonObject& Obj, FSimTropeDef& Out, TArray<FString>& OutErrors)
	{
		Out.Id = SagaName(Obj, TEXT("id"));
		const FString Where = FString::Printf(TEXT("tropes.json: trope '%s'"), *Out.Id.ToString());
		if (Out.Id.IsNone())
		{
			OutErrors.Add(TEXT("tropes.json: a trope needs an id"));
			return false;
		}
		Out.Name = SagaString(Obj, TEXT("name"));
		for (const FString& Use : SagaStrings(Obj, TEXT("uses")))
		{
			ESimTropeUse Parsed;
			if (SagaEnumFrom(UseNames, Use, Parsed))
			{
				Out.Uses.AddUnique(Parsed);
			}
			else
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown use '%s'"), *Where, *Use));
			}
		}
		Out.Family = SagaName(Obj, TEXT("family"));
		Out.Spines = SagaNames(Obj, TEXT("spines"));
		Out.Weight = SagaInt(Obj, TEXT("weight"), 10);
		if (const TSharedPtr<FJsonObject> Tone = SagaObject(Obj, TEXT("tone")))
		{
			Out.Grim = SagaRange(*Tone, TEXT("grim"), Out.Grim);
			Out.Weird = SagaRange(*Tone, TEXT("weird"), Out.Weird);
			Out.Scale = SagaName(*Tone, TEXT("scale"));
		}
		Out.Themes = SagaNames(Obj, TEXT("themes"));
		Out.Content = SagaNames(Obj, TEXT("content"));
		Out.Incompatible = SagaNames(Obj, TEXT("incompatibleWith"));
		if (const TSharedPtr<FJsonObject> Hooks = SagaObject(Obj, TEXT("rewardHooks")))
		{
			const FString Rank = SagaString(*Hooks, TEXT("rank"));
			ESimQuestRank Parsed = ESimQuestRank::Dangerous;
			for (int32 Index = 0; Index < static_cast<int32>(ESimQuestRank::Count); ++Index)
			{
				Parsed = Rank.Equals(SimStory::ToString(static_cast<ESimQuestRank>(Index)), ESearchCase::IgnoreCase) ? static_cast<ESimQuestRank>(Index) : Parsed;
			}
			Out.RewardRank = Parsed;
			Out.PackTags = SagaNames(*Hooks, TEXT("packTags"));
		}
		Out.LlmBrief = SagaString(Obj, TEXT("llmBrief"));
		Out.HookBackgrounds = SagaNames(Obj, TEXT("backgrounds"));
		Out.HookTags = SagaNames(Obj, TEXT("tags"));
		Out.HookPass = SagaString(Obj, TEXT("pass"));
		Out.HookEpilogue = SagaString(Obj, TEXT("epilogue"));
		Out.Pitch = SagaString(Obj, TEXT("pitch"));
		Out.Villain = SagaName(Obj, TEXT("villain"));

		if (const TSharedPtr<FJsonObject> Roles = SagaObject(Obj, TEXT("roles")))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Roles->Values)
			{
				const TSharedPtr<FJsonObject>* RoleObj = nullptr;
				if (Pair.Value.IsValid() && Pair.Value->TryGetObject(RoleObj) && RoleObj && RoleObj->IsValid())
				{
					Out.Roles.Add(SagaRole(FName(*Pair.Key), **RoleObj, Where, OutErrors));
				}
				else
				{
					OutErrors.Add(FString::Printf(TEXT("%s: role '%s' needs an object"), *Where, *Pair.Key));
				}
			}
		}

		// Factions, clock and quest: the existing loaders, on the same shapes.
		FSimStoryRules Parts;
		if (const FSagaJsonArray* Factions = SagaArray(Obj, TEXT("factions")))
		{
			const TSharedRef<FJsonObject> Wrap = MakeShared<FJsonObject>();
			Wrap->SetArrayField(TEXT("factions"), *Factions);
			FSimStoryRules::LoadFrontsFromStrings(SagaWrite(Wrap), FString(), Parts, OutErrors);
			Out.Factions = Parts.Factions;
			SagaEach(Obj, TEXT("factions"), [&Out](const FJsonObject& FactionObj)
			{
				if (const TSharedPtr<FJsonObject> Members = SagaObject(FactionObj, TEXT("members")))
				{
					Out.FactionMemberRoles.Add(SagaName(FactionObj, TEXT("id")), SagaNames(*Members, TEXT("roles")));
				}
			});
		}
		if (const TSharedPtr<FJsonObject> Clock = SagaObject(Obj, TEXT("clock")))
		{
			const TSharedRef<FJsonObject> Wrap = MakeShared<FJsonObject>();
			TArray<TSharedPtr<FJsonValue>> One;
			TSharedPtr<FJsonObject> Parsed;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(SagaWithoutRoles(*Clock, Out.ClockRoles));
			FJsonSerializer::Deserialize(Reader, Parsed);
			One.Add(MakeShared<FJsonValueObject>(Parsed));
			Wrap->SetArrayField(TEXT("clocks"), One);
			FSimStoryRules ClockParts;
			FSimStoryRules::LoadFrontsFromStrings(FString(), SagaWrite(Wrap), ClockParts, OutErrors);
			if (ClockParts.Clocks.Num() == 1)
			{
				Out.bHasClock = true;
				Out.Clock = ClockParts.Clocks[0];
			}
		}
		if (const TSharedPtr<FJsonObject> Quest = SagaObject(Obj, TEXT("quest")))
		{
			const TSharedRef<FJsonObject> Wrap = MakeShared<FJsonObject>();
			TArray<TSharedPtr<FJsonValue>> One;
			TSharedPtr<FJsonObject> Parsed;
			const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(SagaWithoutRoles(*Quest, Out.QuestRoles));
			FJsonSerializer::Deserialize(Reader, Parsed);
			One.Add(MakeShared<FJsonValueObject>(Parsed));
			Wrap->SetArrayField(TEXT("quests"), One);
			FSimStoryRules QuestParts;
			FSimStoryRules::LoadFromString(SagaWrite(Wrap), QuestParts, OutErrors);
			if (QuestParts.Quests.Num() == 1)
			{
				Out.bHasQuest = true;
				Out.Quest = QuestParts.Quests[0];
			}
		}
		if (const TSharedPtr<FJsonObject> Dialogue = SagaObject(Obj, TEXT("dialogue")))
		{
			Out.Giver = SagaName(*Dialogue, TEXT("giver"));
			Out.OfferLine = SagaString(*Dialogue, TEXT("offer"));
			SagaEach(*Dialogue, TEXT("clues"), [&Out](const FJsonObject& ClueObj)
			{
				FSimTropeDialogueClue& Clue = Out.DialogueClues.AddDefaulted_GetRef();
				Clue.Clue = SagaName(ClueObj, TEXT("clue"));
				Clue.Role = SagaName(ClueObj, TEXT("role"));
				Clue.Ask = SagaString(ClueObj, TEXT("ask"));
			});
		}
		SagaEach(Obj, TEXT("resolutions"), [&](const FJsonObject& ResolutionObj)
		{
			Out.Resolutions.Add(SagaResolution(ResolutionObj, Where, OutErrors));
		});
		SagaEach(Obj, TEXT("variations"), [&](const FJsonObject& VariationObj)
		{
			FSimTropeVariation& Variation = Out.Variations.AddDefaulted_GetRef();
			Variation.Id = SagaName(VariationObj, TEXT("id"));
			Variation.Weight = FMath::Max(0, SagaInt(VariationObj, TEXT("weight"), 1));
			if (const TSharedPtr<FJsonObject> Roles = SagaObject(VariationObj, TEXT("roles")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Roles->Values)
				{
					const TSharedPtr<FJsonObject>* ChangeObj = nullptr;
					if (Pair.Value.IsValid() && Pair.Value->TryGetObject(ChangeObj) && ChangeObj && ChangeObj->IsValid())
					{
						FSimTropeRoleChange& Change = Variation.Roles.Add(FName(*Pair.Key));
						Change.Archetypes = SagaNames(**ChangeObj, TEXT("archetypes"));
						Change.ZoneKinds = SagaNames(**ChangeObj, TEXT("zoneKinds"));
						Change.Location = SagaName(**ChangeObj, TEXT("location"));
						Change.Titles = SagaStrings(**ChangeObj, TEXT("titles"));
					}
				}
			}
		});
		SagaEach(Obj, TEXT("subversions"), [&](const FJsonObject& SubObj)
		{
			FSimTropeSubversion& Sub = Out.Subversions.AddDefaulted_GetRef();
			Sub.Id = SagaName(SubObj, TEXT("id"));
			Sub.Weight = FMath::Max(0, SagaInt(SubObj, TEXT("weight"), 1));
			Sub.BudgetCost = FMath::Max(0, SagaInt(SubObj, TEXT("budgetCost"), 1));
			Sub.Conclusion = SagaString(SubObj, TEXT("conclusion"));
			if (const FSagaJsonArray* Outcomes = SagaArray(SubObj, TEXT("outcomes")))
			{
				// Outcomes in the quest shape: load them as a stand-in quest's.
				const TSharedRef<FJsonObject> Quest = MakeShared<FJsonObject>();
				Quest->SetStringField(TEXT("id"), TEXT("subversion"));
				Quest->SetStringField(TEXT("title"), TEXT("subversion"));
				Quest->SetArrayField(TEXT("outcomes"), *Outcomes);
				TArray<TSharedPtr<FJsonValue>> One;
				One.Add(MakeShared<FJsonValueObject>(Quest));
				const TSharedRef<FJsonObject> Wrap = MakeShared<FJsonObject>();
				Wrap->SetArrayField(TEXT("quests"), One);
				FSimStoryRules Parsed;
				FSimStoryRules::LoadFromString(SagaWrite(Wrap), Parsed, OutErrors);
				if (Parsed.Quests.Num() == 1)
				{
					Sub.Outcomes = Parsed.Quests[0].Outcomes;
				}
			}
			SagaEach(SubObj, TEXT("resolutions"), [&](const FJsonObject& ResolutionObj)
			{
				Sub.Resolutions.Add(SagaResolution(ResolutionObj, Where, OutErrors));
			});
		});
		return true;
	}

	FSimSagaClockPacing SagaPacing(const FJsonObject& Obj, const TCHAR* Field)
	{
		FSimSagaClockPacing Out;
		if (const TSharedPtr<FJsonObject> Pacing = SagaObject(Obj, Field))
		{
			Out.Segments = SagaInt(*Pacing, TEXT("segments"), Out.Segments);
			Out.EveryRests = SagaInt(*Pacing, TEXT("everyRests"), Out.EveryRests);
			Out.OnFlee = SagaInt(*Pacing, TEXT("onFlee"), Out.OnFlee);
			Out.DailyPercent = SagaInt(*Pacing, TEXT("dailyPercent"), Out.DailyPercent);
		}
		return Out;
	}

	/** Fills {role} slots with the names a pick cast. */
	FString SagaFill(const FString& Text, const FSimSagaPick& Pick)
	{
		FString Out = Text;
		for (const TPair<FName, FString>& Pair : Pick.Names)
		{
			// Ignoring case: an FName keeps the casing it was first made with ("Shrine" elsewhere makes {shrine} miss).
			Out.ReplaceInline(*FString::Printf(TEXT("{%s}"), *Pair.Key.ToString()), *Pair.Value, ESearchCase::IgnoreCase);
		}
		return Out;
	}

	template <typename ItemType, typename WeightFn>
	int32 SagaWeighted(FSimRng& Rng, const TArray<ItemType>& Items, WeightFn Weight)
	{
		double Total = 0.0;
		for (const ItemType& Item : Items)
		{
			Total += FMath::Max(0.0, static_cast<double>(Weight(Item)));
		}
		if (Total <= 0.0)
		{
			return INDEX_NONE;
		}
		double Roll = Rng.Uniform(0.0, Total);
		for (int32 Index = 0; Index < Items.Num(); ++Index)
		{
			Roll -= FMath::Max(0.0, static_cast<double>(Weight(Items[Index])));
			if (Roll < 0.0)
			{
				return Index;
			}
		}
		for (int32 Index = Items.Num() - 1; Index >= 0; --Index)
		{
			if (Weight(Items[Index]) > 0)
			{
				return Index;
			}
		}
		return INDEX_NONE;
	}

	/** How well a trope fits the tone point: 1 inside both ranges, down by a factor per step outside. */
	double SagaToneFit(const FSimTropeDef& Trope, int32 Grim, int32 Weird)
	{
		const auto Outside = [](int32 Value, FIntPoint Range) { return Value < Range.X ? Range.X - Value : (Value > Range.Y ? Value - Range.Y : 0); };
		return FMath::Pow(0.4, static_cast<double>(Outside(Grim, Trope.Grim) + Outside(Weird, Trope.Weird)));
	}

	/** One generation in progress. */
	struct FSagaBuild
	{
		const FSimSagaLibrary& Library;
		const FSimNpcRules& NpcRules;
		const FSimSagaOptions& Options;
		const FSimWorld& World;
		const FSimSpineDef* Spine = nullptr;
		FSimRng Rng;
		FSimSagaBible& Out;
		/** Zone index to how many roles were cast onto it (spread the campaign out). */
		TMap<int32, int32> ZoneUses;
		TSet<FName> UsedNpcs;
		TSet<FString> UsedNames;
		int32 Budget = 0;
		/** Casting a side situation or hook: lean towards zones the campaign already uses (its people meet again), not away. */
		bool bGather = false;
		/** Each campaign clock's segments as its trope wrote them (outcomes that move it are scaled to its new length). */
		TMap<FName, int32> TemplateSegments;

		FSagaBuild(const FSimSagaLibrary& InLibrary, const FSimNpcRules& InNpcRules, const FSimSagaOptions& InOptions, const FSimWorld& InWorld,
			uint64 Seed, FSimSagaBible& InOut)
			: Library(InLibrary), NpcRules(InNpcRules), Options(InOptions), World(InWorld), Rng(Seed, SagaStream), Out(InOut)
		{
		}

		TArray<int32> ZonesOf(const TArray<FName>& Kinds) const
		{
			TArray<int32> Out2;
			for (const FSimWorldZone& Zone : World.Zones)
			{
				if (!Zone.bSecret && Kinds.Contains(Zone.Kind))
				{
					Out2.Add(Zone.Index);
				}
			}
			return Out2;
		}

		/** The role with a variation's changes. */
		static FSimTropeRole Changed(const FSimTropeRole& Role, const FSimTropeVariation* Variation)
		{
			FSimTropeRole Out2 = Role;
			const FSimTropeRoleChange* Change = Variation ? Variation->Roles.Find(Role.Id) : nullptr;
			if (Change)
			{
				Out2.Archetypes = Change->Archetypes.Num() > 0 ? Change->Archetypes : Out2.Archetypes;
				Out2.ZoneKinds = Change->ZoneKinds.Num() > 0 ? Change->ZoneKinds : Out2.ZoneKinds;
				Out2.Location = Change->Location.IsNone() ? Out2.Location : Change->Location;
				Out2.Titles = Change->Titles.Num() > 0 ? Change->Titles : Out2.Titles;
			}
			return Out2;
		}

		const FSimNamedNpcDef* AuthoredFor(const FSimTropeRole& Role) const
		{
			if (!Options.bCastAuthored || !Role.ZoneOf.IsNone())
			{
				return nullptr;
			}
			for (const FSimNamedNpcDef& Def : NpcRules.Named)
			{
				if (UsedNpcs.Contains(Def.Id) || (Role.Archetypes.Num() > 0 && !Role.Archetypes.Contains(Def.Archetype)))
				{
					continue;
				}
				const FSimNpcArchetype* Archetype = NpcRules.FindArchetype(Def.Archetype);
				bool bFits = true;
				for (const FName Tag : Role.Tags)
				{
					bFits = bFits && (Def.Tags.Contains(Tag) || (Archetype && Archetype->Tags.Contains(Tag)));
				}
				for (const TPair<FName, FIntPoint>& Axis : Role.Personality)
				{
					const int32* Value = Def.Personality.Find(Axis.Key);
					bFits = bFits && (!Value || (*Value >= Axis.Value.X && *Value <= Axis.Value.Y));
				}
				bool bPlaced = false;
				for (const FName Kind : Def.Kinds)
				{
					bPlaced = bPlaced || (Role.ZoneKinds.Contains(Kind) && ZonesOf({ Kind }).Num() > 0);
				}
				if (bFits && bPlaced)
				{
					return &Def;
				}
			}
			return nullptr;
		}

		/** Can every role be cast in this world (ignoring who is taken, except hand-written NPCs)? */
		bool Feasible(const FSimTropeDef& Trope, const FSimTropeVariation* Variation) const
		{
			for (const FSimTropeRole& Base : Trope.Roles)
			{
				const FSimTropeRole Role = Changed(Base, Variation);
				if (Role.ZoneKinds.Num() > 0 && ZonesOf(Role.ZoneKinds).Num() == 0 && !(Role.Kind == ESimRoleKind::Npc && AuthoredFor(Role)))
				{
					return false;
				}
			}
			return true;
		}

		bool Compatible(const FSimTropeDef& Trope) const
		{
			for (const FSimSagaPick& Pick : Out.Picks)
			{
				const FSimTropeDef* Other = Library.FindTrope(Pick.Trope);
				if (Pick.Trope == Trope.Id || Trope.Incompatible.Contains(Pick.Trope) || (Other && Other->Incompatible.Contains(Trope.Id)))
				{
					return false;
				}
			}
			return true;
		}

		double FamilyFactor(const FSimTropeDef& Trope) const
		{
			for (const FSimSagaPick& Pick : Out.Picks)
			{
				const FSimTropeDef* Other = Library.FindTrope(Pick.Trope);
				if (Other && Other->Family == Trope.Family)
				{
					return 0.3;
				}
			}
			return 1.0;
		}

		int32 PickZone(const TArray<FName>& Kinds, const TSet<int32>& Avoid)
		{
			TArray<int32> Candidates = ZonesOf(Kinds);
			if (Candidates.Num() == 0)
			{
				return INDEX_NONE;
			}
			TArray<int32> Fresh = Candidates.FilterByPredicate([&Avoid](int32 Zone) { return !Avoid.Contains(Zone); });
			const TArray<int32>& From = Fresh.Num() > 0 ? Fresh : Candidates;
			const int32 Index = SagaWeighted(Rng, From, [this](int32 Zone) { return bGather ? 1.0 + 0.5 * ZoneUses.FindRef(Zone) : 1.0 / (1.0 + ZoneUses.FindRef(Zone)); });
			return From[FMath::Max(0, Index)];
		}

		FString PickName()
		{
			TArray<FString> Free = Library.NpcNames.FilterByPredicate([this](const FString& Name) { return !UsedNames.Contains(Name); });
			if (Free.Num() == 0)
			{
				const FString Name = FString::Printf(TEXT("Stranger %d"), UsedNames.Num() + 1);
				UsedNames.Add(Name);
				return Name;
			}
			const FString Name = Free[Rng.RangeInclusive(0, Free.Num() - 1)];
			UsedNames.Add(Name);
			return Name;
		}

		/**
		 * An NPC an earlier pick made who can play this role too, so the world reuses its people (the innkeeper of one
		 * story is the witness of another): side situations and hooks only, never a villain, nobody in three stories,
		 * nobody who fights or guards a secret, of the role's archetype and in the zone it would live in (where they already stand). Half the time when one fits.
		 */
		const FSimNamedNpcDef* ReuseFor(const FSimTropeDef& Trope, const FSimTropeRole& Role, const FSimSagaPick& Pick)
		{
			if (Options.bTemplatePacing || (Pick.Use != ESimTropeUse::Situation && Pick.Use != ESimTropeUse::Hook) || Trope.Villain == Role.Id
				|| !Role.Fight.IsNone() || Role.bGuardsSecret || !Role.ExposedFlag.IsNone())
			{
				return nullptr;
			}
			int32 Zone = INDEX_NONE;
			if (!Role.ZoneOf.IsNone())
			{
				const int32* Of = Pick.CastZones.Find(Role.ZoneOf);
				if (!Of)
				{
					return nullptr;
				}
				Zone = *Of;
			}
			TSet<FName> Villains;
			TMap<FName, int32> Uses;
			for (const FSimSagaPick& Other : Out.Picks)
			{
				const FSimTropeDef* OtherTrope = Library.FindTrope(Other.Trope);
				if (const FName* Villain = OtherTrope ? Other.CastNpcs.Find(OtherTrope->Villain) : nullptr)
				{
					Villains.Add(*Villain);
				}
				for (const TPair<FName, FName>& Pair : Other.CastNpcs)
				{
					Uses.FindOrAdd(Pair.Value)++;
				}
			}
			TArray<const FSimNamedNpcDef*> Fits;
			for (const FSimNamedNpcDef& Def : Out.Npcs)
			{
				const bool bWhere = Zone != INDEX_NONE ? Def.Zone == Zone
					: (World.Zones.IsValidIndex(Def.Zone) && Role.ZoneKinds.Contains(World.Zones[Def.Zone].Kind));
				bool bFits = bWhere && !Villains.Contains(Def.Id) && Uses.FindRef(Def.Id) < 2 && Def.Fight.IsNone() && !Def.bGuardsSecret && Def.ExposedFlag.IsNone()
					&& (Role.Archetypes.Num() == 0 || Role.Archetypes.Contains(Def.Archetype))
					&& !Pick.CastNpcs.FindKey(Def.Id);
				for (const TPair<FName, FIntPoint>& Axis : Role.Personality)
				{
					const int32* Value = Def.Personality.Find(Axis.Key);
					bFits = bFits && Value && *Value >= Axis.Value.X && *Value <= Axis.Value.Y;
				}
				if (bFits)
				{
					Fits.Add(&Def);
				}
			}
			if (Fits.Num() == 0 || Rng.RangeInclusive(1, 2) > 1)
			{
				return nullptr;
			}
			return Fits[Rng.RangeInclusive(0, Fits.Num() - 1)];
		}

		/** Casts every role of a trope; false (and nothing kept) if one can't be cast. */
		bool Cast(const FSimTropeDef& Trope, const FSimTropeVariation* Variation, FSimSagaPick& Pick)
		{
			TArray<FSimTropeRole> Roles;
			for (const FSimTropeRole& Base : Trope.Roles)
			{
				Roles.Add(Changed(Base, Variation));
			}
			const auto Find = [&Roles](FName Id) { return Roles.FindByPredicate([Id](const FSimTropeRole& Role) { return Role.Id == Id; }); };
			bGather = !Options.bTemplatePacing && (Pick.Use == ESimTropeUse::Situation || Pick.Use == ESimTropeUse::Hook);
			TSet<int32> Here;
			TArray<FSimNamedNpcDef> Made;
			TArray<FName> Authored;
			// Zone roles of their own kinds first, then NPCs, then zones of other roles.
			for (const FSimTropeRole& Role : Roles)
			{
				if (Role.Kind == ESimRoleKind::Zone && Role.ZoneKinds.Num() > 0)
				{
					const int32 Zone = PickZone(Role.ZoneKinds, Here);
					if (Zone == INDEX_NONE)
					{
						return false;
					}
					Pick.CastZones.Add(Role.Id, Zone);
					Pick.Names.Add(Role.Id, World.Zones[Zone].Name);
					Here.Add(Zone);
				}
			}
			for (const FSimTropeRole& Role : Roles)
			{
				if (Role.Kind != ESimRoleKind::Npc)
				{
					continue;
				}
				if (const FSimNamedNpcDef* Reuse = ReuseFor(Trope, Role, Pick))
				{
					Pick.CastNpcs.Add(Role.Id, Reuse->Id);
					Pick.CastZones.Add(Role.Id, Reuse->Zone);
					Pick.Names.Add(Role.Id, Reuse->Name);
					Pick.Reused.Add(Role.Id);
					Here.Add(Reuse->Zone);
					continue;
				}
				if (const FSimNamedNpcDef* Def = AuthoredFor(Role))
				{
					UsedNpcs.Add(Def->Id);
					Authored.Add(Def->Id);
					Pick.CastNpcs.Add(Role.Id, Def->Id);
					Pick.Names.Add(Role.Id, Def->Name);
					Pick.VillainArchetype = Trope.Villain == Role.Id ? Def->Archetype : Pick.VillainArchetype;
					continue;
				}
				int32 Zone = INDEX_NONE;
				if (!Role.ZoneOf.IsNone())
				{
					const int32* Of = Pick.CastZones.Find(Role.ZoneOf);
					Zone = Of ? *Of : INDEX_NONE;
				}
				else
				{
					Zone = PickZone(Role.ZoneKinds, Here);
				}
				if (!World.Zones.IsValidIndex(Zone))
				{
					return false;
				}
				Here.Add(Zone);
				FSimNamedNpcDef Def;
				Def.Id = FName(*FString::Printf(TEXT("saga_%s_%s"), *Trope.Id.ToString(), *Role.Id.ToString()));
				TArray<FName> Archetypes = Role.Archetypes.FilterByPredicate([this](FName Id) { return NpcRules.FindArchetype(Id) != nullptr; });
				Def.Archetype = Archetypes.Num() > 0 ? Archetypes[Rng.RangeInclusive(0, Archetypes.Num() - 1)] : NpcRules.FallbackArchetype;
				const FSimNpcArchetype* Archetype = NpcRules.FindArchetype(Def.Archetype);
				const TArray<FString>& Titles = Role.Titles.Num() > 0 ? Role.Titles : (Archetype ? Archetype->Roles : Role.Titles);
				Def.Role = Titles.Num() > 0 ? Titles[Rng.RangeInclusive(0, Titles.Num() - 1)] : Def.Archetype.ToString();
				Def.Name = PickName();
				Def.Kinds = { World.Zones[Zone].Kind };
				Def.Zone = Zone;
				Def.Location = Role.Location;
				for (const TPair<FName, FIntPoint>& Axis : Role.Personality)
				{
					Def.Personality.Add(Axis.Key, Rng.RangeInclusive(Axis.Value.X, Axis.Value.Y));
				}
				Def.Attitude = Role.Attitude;
				Def.Dialogue = Def.Id;
				Def.Fight = Role.Fight;
				Def.bGuardsSecret = Role.bGuardsSecret;
				Def.ExposedFlag = Role.ExposedFlag;
				for (const FName Tag : Role.Tags)
				{
					Def.Tags.AddUnique(Tag);
				}
				for (const FName Tag : Role.GiveTags)
				{
					Def.Tags.AddUnique(Tag);
				}
				Pick.CastNpcs.Add(Role.Id, Def.Id);
				Pick.CastZones.Add(Role.Id, Zone);
				Pick.Names.Add(Role.Id, Def.Name);
				Pick.VillainArchetype = Trope.Villain == Role.Id ? Def.Archetype : Pick.VillainArchetype;
				Made.Add(Def);
			}
			for (int32 Pass = 0; Pass < Roles.Num(); ++Pass)
			{
				for (const FSimTropeRole& Role : Roles)
				{
					if (Role.Kind != ESimRoleKind::Zone || Role.ZoneOf.IsNone() || Pick.Names.Contains(Role.Id) || !Pick.Names.Contains(Role.ZoneOf))
					{
						continue;
					}
					const int32* ZoneOf = Pick.CastZones.Find(Role.ZoneOf);
					if (ZoneOf)
					{
						const int32 Zone = *ZoneOf; // copied: the Add below can move the map's storage
						Pick.CastZones.Add(Role.Id, Zone);
						Pick.Names.Add(Role.Id, World.Zones[Zone].Name);
					}
					else
					{
						// The zone of a hand-written NPC: they are placed when the campaign starts.
						Pick.Names.Add(Role.Id, FString::Printf(TEXT("%s's home"), *Pick.Names[Role.ZoneOf]));
					}
				}
			}
			for (const FSimTropeRole& Role : Roles)
			{
				if (!Pick.Names.Contains(Role.Id))
				{
					return false;
				}
			}
			if (const FSimTropeRole* Villain = Find(Trope.Villain))
			{
				if (Villain->Kind == ESimRoleKind::Zone && Pick.CastZones.Contains(Villain->Id))
				{
					Pick.VillainArchetype = World.Zones[Pick.CastZones[Villain->Id]].Kind;
				}
			}
			for (const int32 Zone : Here)
			{
				ZoneUses.FindOrAdd(Zone)++;
			}
			for (const FSimNamedNpcDef& Def : Made)
			{
				UsedNpcs.Add(Def.Id);
				Out.Npcs.Add(Def);
			}
			for (const FName RoleId : Pick.Reused)
			{
				// The reused NPC takes on this role's tags too (faction members, what they give).
				const FSimTropeRole* Role = Find(RoleId);
				FSimNamedNpcDef* Def = Out.Npcs.FindByPredicate([&Pick, RoleId](const FSimNamedNpcDef& Each) { return Each.Id == Pick.CastNpcs.FindRef(RoleId); });
				for (const FName Tag : Role && Def ? Role->Tags : TArray<FName>())
				{
					Def->Tags.AddUnique(Tag);
				}
				for (const FName Tag : Role && Def ? Role->GiveTags : TArray<FName>())
				{
					Def->Tags.AddUnique(Tag);
				}
			}
			for (const FName Id : Authored)
			{
				Out.AuthoredNpcs.AddUnique(Id);
			}
			return true;
		}

		const FSimTropeVariation* PickVariation(const FSimTropeDef& Trope)
		{
			if (Options.bNoVariation)
			{
				return nullptr;
			}
			if (!Options.Variation.IsNone())
			{
				const FSimTropeVariation* Forced = Trope.Variations.FindByPredicate([this](const FSimTropeVariation& Each) { return Each.Id == Options.Variation; });
				if (Forced)
				{
					return Forced;
				}
			}
			// The trope as written weighs as much as two variations: the base shape stays the most common.
			TArray<const FSimTropeVariation*> Choices = { nullptr };
			for (const FSimTropeVariation& Each : Trope.Variations)
			{
				if (Feasible(Trope, &Each))
				{
					Choices.Add(&Each);
				}
			}
			const int32 Index = SagaWeighted(Rng, Choices, [](const FSimTropeVariation* Each) { return Each ? Each->Weight : 2; });
			return Choices[FMath::Max(0, Index)];
		}

		/** Picks and casts a trope for a use; false if none fits. */
		bool Add(const TArray<const FSimTropeDef*>& Candidates, ESimTropeUse Use, bool bPrimary)
		{
			TArray<const FSimTropeDef*> Left = Candidates;
			while (Left.Num() > 0)
			{
				const int32 Index = SagaWeighted(Rng, Left, [this, Use](const FSimTropeDef* Trope)
				{
					const double Library = Use == ESimTropeUse::Situation && !Trope->bSituation ? 0.35 : 1.0;
					const double Recent = Options.Ledger ? Options.Ledger->TropeFactor(Trope->Id) : 1.0;
					return Trope->Weight * SagaToneFit(*Trope, Out.Grim, Out.Weird) * FamilyFactor(*Trope) * Library * Recent;
				});
				if (Index == INDEX_NONE)
				{
					return false;
				}
				const FSimTropeDef* Trope = Left[Index];
				Left.RemoveAt(Index);
				FSimSagaPick Pick;
				Pick.Trope = Trope->Id;
				Pick.Use = Use;
				Pick.bPrimary = bPrimary;
				const FSimTropeVariation* Variation = PickVariation(*Trope);
				Pick.Variation = Variation ? Variation->Id : NAME_None;
				if (Cast(*Trope, Variation, Pick))
				{
					Out.Picks.Add(Pick);
					return true;
				}
			}
			return false;
		}

		/** A personal hook for a hero: one that names their background (three times as likely) or shares a tag. */
		bool AddHook(const FSimHookHero& Hero)
		{
			TArray<const FSimTropeDef*> Left;
			for (const FSimTropeDef& Trope : Library.Tropes)
			{
				const bool bFits = Trope.HookBackgrounds.Contains(Hero.Background) || Hero.Tags.ContainsByPredicate([&Trope](FName Tag) { return Trope.HookTags.Contains(Tag); });
				if (Trope.bHook && Trope.bHasQuest && bFits && Compatible(Trope) && Feasible(Trope, nullptr))
				{
					Left.Add(&Trope);
				}
			}
			while (Left.Num() > 0)
			{
				const int32 Index = SagaWeighted(Rng, Left, [this, &Hero](const FSimTropeDef* Trope)
				{
					const double Own = !Hero.Background.IsNone() && Trope->HookBackgrounds.Contains(Hero.Background) ? 3.0 : 1.0;
					return Trope->Weight * Own * SagaToneFit(*Trope, Out.Grim, Out.Weird) * FamilyFactor(*Trope);
				});
				if (Index == INDEX_NONE)
				{
					return false;
				}
				const FSimTropeDef* Trope = Left[Index];
				Left.RemoveAt(Index);
				FSimSagaPick Pick;
				Pick.Trope = Trope->Id;
				Pick.Use = ESimTropeUse::Hook;
				Pick.Hero = Hero.Hero;
				Pick.Background = Hero.Background;
				Pick.Names.Add(FName(TEXT("hero")), Hero.Name.IsEmpty() ? Hero.Hero.ToString() : Hero.Name);
				if (Cast(*Trope, nullptr, Pick))
				{
					Out.Picks.Add(Pick);
					return true;
				}
			}
			return false;
		}

		TArray<const FSimTropeDef*> Candidates(ESimTropeUse Use, bool bPrimary) const
		{
			TArray<const FSimTropeDef*> Found;
			for (const FSimTropeDef& Trope : Library.Tropes)
			{
				// Situations: the situation library, and fronts used without their clock (a front can be a side quest).
				const bool bUse = Trope.bHook ? false : Use == ESimTropeUse::Front ? (Trope.IsFront() && !Trope.bSituation) : Trope.bHasQuest;
				const bool bSpine = !bPrimary || Trope.Spines.Contains(Spine->Id);
				const bool bCooling = bPrimary && Options.Ledger && Options.Ledger->PrimaryCooling(Trope.Id);
				if (bUse && bSpine && !bCooling && Compatible(Trope) && Feasible(Trope, nullptr))
				{
					Found.Add(&Trope);
				}
			}
			return Found;
		}
	};

	FSimQuestRole SagaRoleFor(const FSimTropeDef& Trope, const FSimSagaPick& Pick, FName RoleId, const FSimWorld& World)
	{
		FSimQuestRole Out;
		Out.Id = RoleId;
		const FSimTropeRole* Role = Trope.FindRole(RoleId);
		if (!Role)
		{
			return Out;
		}
		if (Role->Kind == ESimRoleKind::Npc)
		{
			Out.Kind = ESimRoleKind::Npc;
			Out.Npc = Pick.CastNpcs.FindRef(RoleId);
			return Out;
		}
		Out.Kind = ESimRoleKind::Zone;
		const int32* Zone = Pick.CastZones.Find(RoleId);
		if (Zone && World.Zones.IsValidIndex(*Zone))
		{
			Out.Zone = *Zone;
			Out.ZoneKinds = { World.Zones[*Zone].Kind };
		}
		else
		{
			Out.ZoneOf = Role->ZoneOf;
			Out.ZoneKinds = Role->ZoneKinds;
		}
		return Out;
	}

	/** Moves portents onto a clock of a new length, keeping them in order and short of the doom. */
	void SagaRescale(FSimClockDef& Clock, int32 Segments)
	{
		const int32 Old = FMath::Max(1, Clock.Segments);
		Clock.Segments = FMath::Max(2, Segments);
		int32 Last = 0;
		for (FSimPortentDef& Portent : Clock.Portents)
		{
			const int32 Scaled = FMath::RoundToInt(static_cast<double>(Portent.At) * Clock.Segments / Old);
			Portent.At = FMath::Clamp(FMath::Max(Scaled, Last + 1), 1, Clock.Segments - 1);
			Last = Portent.At;
		}
	}

	FSimNpcEffect SagaQuestEffect(FName Quest, const FString& Do)
	{
		FSimNpcEffect Effect;
		Effect.Kind = ESimNpcEffectKind::Quest;
		Effect.Name = Quest;
		Effect.Arg = FName(*Do);
		return Effect;
	}

	const FName SagaStart(TEXT("start"));
	const FName SagaOffer(TEXT("offer"));
	const FName SagaEnd(TEXT("end"));

	/** The skeleton tree an NPC the generator made speaks: the quest offer, clues when asked, and the resolutions it offers. */
	FSimDialogueTree SagaTree(const FSimTropeDef& Trope, const FSimSagaPick& Pick, const FSimTropeRole& Role, FName NpcId, const FSimQuestDef& Quest,
		const TArray<FSimTropeResolution>& Resolutions, FName GateClock = NAME_None, int32 GateMin = 0)
	{
		FSimDialogueTree Tree;
		Tree.Id = NpcId;
		Tree.Start = SagaStart;
		FSimDialogueNode& Start = Tree.Nodes.AddDefaulted_GetRef();
		Start.Id = SagaStart;
		Start.Line = Role.Greeting.IsEmpty() ? TEXT("\"Yes?\"") : FString::Printf(TEXT("\"%s\""), *SagaFill(Role.Greeting, Pick));
		const FName QuestId = Quest.Id;
		if (Trope.bHasQuest && Trope.Giver == Role.Id)
		{
			FSimDialogueOption& Ask = Start.Options.AddDefaulted_GetRef();
			Ask.Text = TEXT("Any work going?");
			Ask.Conditions.Quests.Add(QuestId, ESimQuestStatus::None);
			if (!GateClock.IsNone() && GateMin > 0)
			{
				// A later band's work: offered once the main clock has moved on.
				Ask.Conditions.ClockMin.Add(GateClock, GateMin);
			}
			Ask.Effects.Add(SagaQuestEffect(QuestId, TEXT("offer")));
			Ask.Next = SagaOffer;
			FSimDialogueOption& Take = Start.Options.AddDefaulted_GetRef();
			Take.Text = TEXT("About that job: we'll take it.");
			Take.Conditions.Quests.Add(QuestId, ESimQuestStatus::Offered);
			Take.Effects.Add(SagaQuestEffect(QuestId, TEXT("start")));
			Take.Next = SagaStart;
		}
		for (const FSimTropeDialogueClue& Clue : Trope.DialogueClues)
		{
			if (Clue.Role != Role.Id)
			{
				continue;
			}
			FSimDialogueOption& Ask = Start.Options.AddDefaulted_GetRef();
			Ask.Text = SagaFill(Clue.Ask, Pick);
			Ask.Conditions.Quests.Add(QuestId, ESimQuestStatus::Active);
			FSimNpcEffect Effect;
			Effect.Kind = ESimNpcEffectKind::Clue;
			Effect.Name = Clue.Clue;
			Ask.Effects.Add(Effect);
			Ask.bOnce = true;
			Ask.Next = SagaStart;
		}
		const FName Conclusion = Quest.Conclusions.Num() > 0 ? Quest.Conclusions[0].Id : NAME_None;
		for (const FSimTropeResolution& Resolution : Resolutions)
		{
			if (Resolution.Role != Role.Id)
			{
				continue;
			}
			FSimDialogueOption& Option = Start.Options.AddDefaulted_GetRef();
			Option.Text = SagaFill(Resolution.Option, Pick);
			Option.Conditions.Quests.Add(QuestId, ESimQuestStatus::Active);
			if (!Resolution.Step.IsNone())
			{
				Option.Conditions.Steps.Add(QuestId, Resolution.Step);
			}
			if (Resolution.Clues > 0 && !Conclusion.IsNone())
			{
				Option.Conditions.Clues.Add(Conclusion, Resolution.Clues);
			}
			Option.Cost = Resolution.Cost;
			Option.Effects.Add(SagaQuestEffect(QuestId, Resolution.Then.IsNone() ? FString::Printf(TEXT("end:%s"), *Resolution.Outcome.ToString()) : Resolution.Then.ToString()));
			Option.Next = SagaEnd;
		}
		FSimDialogueOption& Bye = Start.Options.AddDefaulted_GetRef();
		Bye.Text = TEXT("Farewell.");
		Bye.Next = SagaEnd;
		if (Trope.bHasQuest && Trope.Giver == Role.Id)
		{
			FSimDialogueNode& Offer = Tree.Nodes.AddDefaulted_GetRef();
			Offer.Id = SagaOffer;
			Offer.Line = FString::Printf(TEXT("\"%s\""), *SagaFill(Trope.OfferLine.IsEmpty() ? Quest.Summary : Trope.OfferLine, Pick));
			FSimDialogueOption& Yes = Offer.Options.AddDefaulted_GetRef();
			Yes.Text = TEXT("We'll look into it.");
			Yes.Effects.Add(SagaQuestEffect(QuestId, TEXT("start")));
			Yes.Next = SagaStart;
			FSimDialogueOption& No = Offer.Options.AddDefaulted_GetRef();
			No.Text = TEXT("Not now.");
			No.Next = SagaStart;
		}
		return Tree;
	}

	/** Writes a pick's factions, clock, quest and dialogue into the bible. */
	void SagaInstantiate(FSagaBuild& Build, FSimSagaPick& Pick)
	{
		const FSimTropeDef& Trope = *Build.Library.FindTrope(Pick.Trope);
		FSimSagaBible& Out = Build.Out;
		const FSimTropeSubversion* Sub = Trope.Subversions.FindByPredicate([&Pick](const FSimTropeSubversion& Each) { return Each.Id == Pick.Subversion; });

		for (const FSimFactionDef& Base : Trope.Factions)
		{
			FSimFactionDef Faction = Base;
			Faction.Name = SagaFill(Faction.Name, Pick);
			for (const FName Role : Trope.FactionMemberRoles.FindRef(Faction.Id))
			{
				if (const FName* Npc = Pick.CastNpcs.Find(Role))
				{
					Faction.MemberNpcs.AddUnique(*Npc);
				}
			}
			FSimFactionDef* Existing = Out.Story.Factions.FindByPredicate([&Faction](const FSimFactionDef& Each) { return Each.Id == Faction.Id; });
			if (!Existing)
			{
				Out.Story.Factions.Add(Faction);
				continue;
			}
			// A faction more than one trope uses (the garrison): one faction, every member, every rival.
			for (const FName Npc : Faction.MemberNpcs)
			{
				Existing->MemberNpcs.AddUnique(Npc);
			}
			for (const FName Tag : Faction.MemberTags)
			{
				Existing->MemberTags.AddUnique(Tag);
			}
			for (const FName Rival : Faction.Rivals)
			{
				Existing->Rivals.AddUnique(Rival);
			}
		}
		// Rivals are mutual.
		for (FSimFactionDef& Faction : Out.Story.Factions)
		{
			for (const FName Rival : Faction.Rivals)
			{
				if (FSimFactionDef* Other = Out.Story.Factions.FindByPredicate([Rival](const FSimFactionDef& Each) { return Each.Id == Rival; }))
				{
					Other->Rivals.AddUnique(Faction.Id);
				}
			}
		}

		FName PrimaryClock;
		for (const FSimClockDef& Clock : Out.Story.Clocks)
		{
			PrimaryClock = Clock.bPrimary ? Clock.Id : PrimaryClock;
		}
		if (Trope.bHasClock && Pick.Use == ESimTropeUse::Front)
		{
			FSimClockDef Clock = Trope.Clock;
			Build.TemplateSegments.Add(Clock.Id, FMath::Max(1, Clock.Segments));
			Clock.Roles.Reset();
			for (const FName Role : Trope.ClockRoles)
			{
				Clock.Roles.Add(SagaRoleFor(Trope, Pick, Role, Build.World));
			}
			if (!Build.Options.bTemplatePacing)
			{
				const FSimSagaClockPacing& Pacing = Pick.bPrimary ? Build.Spine->PrimaryClock : Build.Spine->SecondaryClock;
				SagaRescale(Clock, Pacing.Segments);
				Clock.TickEveryRests = Pacing.EveryRests;
				Clock.TickOnFlee = Pacing.OnFlee;
				Clock.DailyPercent = Pacing.DailyPercent;
				Clock.bPrimary = Pick.bPrimary;
				// Sam (2026-12-04): only the primary front's final stage can end the run, after clear warning.
				Clock.bDoomEndsCampaign = Pick.bPrimary && Clock.Portents.Num() >= 2;
				Clock.bStartRevealed = false;
			}
			PrimaryClock = Clock.bPrimary ? Clock.Id : PrimaryClock;
			Out.Story.Clocks.Add(Clock);
		}
		const bool bClockHere = Trope.bHasClock && Pick.Use == ESimTropeUse::Front;

		if (!Trope.bHasQuest)
		{
			return;
		}
		FSimQuestDef Quest = Trope.Quest;
		Quest.Roles.Reset();
		for (const FName Role : Trope.QuestRoles)
		{
			Quest.Roles.Add(SagaRoleFor(Trope, Pick, Role, Build.World));
		}
		Quest.bGenerated = true;
		TArray<FSimTropeResolution> Resolutions = Trope.Resolutions;
		if (Sub)
		{
			if (Quest.Conclusions.Num() > 0 && !Sub->Conclusion.IsEmpty())
			{
				Quest.Conclusions[0].Text = Sub->Conclusion;
			}
			Quest.Outcomes.Append(Sub->Outcomes);
			Resolutions.Append(Sub->Resolutions);
		}
		for (FSimQuestOutcome& Outcome : Quest.Outcomes)
		{
			// '@primary': the campaign's primary clock; and no clock that this campaign hasn't got (a situation's trope clock).
			TMap<FName, int32> Clocks;
			for (const TPair<FName, int32>& Pair : Outcome.Clocks)
			{
				const FName Id = Pair.Key == FName(TEXT("@primary")) ? PrimaryClock : Pair.Key;
				const bool bKnown = Out.Story.FindClock(Id) != nullptr || (bClockHere && Id == Trope.Clock.Id);
				if (!Id.IsNone() && bKnown)
				{
					// Scaled with the clock: an outcome that ended the trope's clock still ends the campaign's (the primary is longer).
					const FSimClockDef* Target = Out.Story.FindClock(Id);
					const int32 Old = Build.TemplateSegments.Contains(Id) ? Build.TemplateSegments[Id] : (Target ? Target->Segments : 1);
					const int32 New = Target ? Target->Segments : Old;
					int32 Amount = Pair.Value;
					if (New != Old && Amount != 0)
					{
						Amount = Amount <= -Old ? -New : Amount >= Old ? New
							: FMath::Sign(Amount) * FMath::Max(1, FMath::RoundToInt(static_cast<double>(FMath::Abs(Amount)) * New / Old));
					}
					Clocks.Add(Id, Amount);
				}
			}
			Outcome.Clocks = Clocks;
			// Reputation only with factions this campaign has.
			TMap<FName, int32> Reputation;
			for (const TPair<FName, int32>& Pair : Outcome.Reputation)
			{
				if (Out.Story.FindFaction(Pair.Key))
				{
					Reputation.Add(Pair.Key, Pair.Value);
				}
			}
			Outcome.Reputation = Reputation;
		}
		if (!Build.Options.bTemplatePacing)
		{
			if (Pick.bPrimary)
			{
				Quest.Kind = ESimQuestKind::Campaign;
				Quest.Rank = FMath::Max(Quest.Rank, ESimQuestRank::Extreme);
			}
			else if (Pick.Use == ESimTropeUse::Front)
			{
				Quest.Kind = ESimQuestKind::Faction;
				Quest.Rank = FMath::Max(Quest.Rank, ESimQuestRank::Formidable);
			}
			else if (Pick.Use == ESimTropeUse::Hook)
			{
				Quest.Kind = ESimQuestKind::Personal;
			}
			else if (Quest.Kind == ESimQuestKind::Campaign || Quest.Kind == ESimQuestKind::Faction)
			{
				Quest.Kind = ESimQuestKind::Side;
			}
		}
		if (Pick.Use == ESimTropeUse::Hook)
		{
			Quest.Kind = ESimQuestKind::Personal;
			FSimHeroHookDef& Hook = Out.Story.HeroHooks.AddDefaulted_GetRef();
			Hook.Quest = Quest.Id;
			Hook.Hook = Trope.Id;
			Hook.Hero = Pick.Hero;
			Hook.HeroName = Pick.Names.FindRef(FName(TEXT("hero")));
			Hook.Backgrounds = Trope.HookBackgrounds;
			Hook.Tags = Trope.HookTags;
			Hook.Pass = SagaFill(Trope.HookPass, Pick);
			Hook.Epilogue = SagaFill(Trope.HookEpilogue, Pick);
		}
		Out.Story.Quests.Add(Quest);

		for (const FSimTropeRole& Role : Trope.Roles)
		{
			const FName* Npc = Pick.CastNpcs.Find(Role.Id);
			if (Role.Kind != ESimRoleKind::Npc || !Npc || Out.AuthoredNpcs.Contains(*Npc))
			{
				continue;
			}
			const FSimClockDef* Primary = Out.Story.FindClock(PrimaryClock);
			const bool bGated = Primary && Pick.Use == ESimTropeUse::Situation && !Build.Options.bTemplatePacing;
			FSimDialogueTree Tree = SagaTree(Trope, Pick, Role, *Npc, Quest, Resolutions, bGated ? PrimaryClock : NAME_None,
				bGated ? SimSaga::BandClockMin(Pick.Band, Primary->Segments) : 0);
			FSimDialogueTree* Existing = Out.Trees.FindByPredicate([&Tree](const FSimDialogueTree& Each) { return Each.Id == Tree.Id; });
			if (!Existing)
			{
				Out.Trees.Add(Tree);
				continue;
			}
			// A reused NPC: one tree with both stories in it (their own greeting, this quest's options before the farewell).
			const FName OfferId(*FString::Printf(TEXT("offer_%s"), *Quest.Id.ToString()));
			FSimDialogueNode* Start = Existing->Nodes.FindByPredicate([](const FSimDialogueNode& Node) { return Node.Id == SagaStart; });
			for (const FSimDialogueNode& Node : Tree.Nodes)
			{
				if (Node.Id == SagaStart && Start)
				{
					int32 At = Start->Options.IndexOfByPredicate([](const FSimDialogueOption& Option) { return Option.Next == SagaEnd && Option.Effects.Num() == 0 && Option.Conditions.Quests.Num() == 0; });
					At = At == INDEX_NONE ? Start->Options.Num() : At;
					for (const FSimDialogueOption& Base : Node.Options)
					{
						if (Base.Next == SagaEnd && Base.Effects.Num() == 0 && Base.Conditions.Quests.Num() == 0)
						{
							continue;
						}
						FSimDialogueOption Option = Base;
						Option.Next = Option.Next == SagaOffer ? OfferId : Option.Next;
						Start->Options.Insert(Option, At++);
					}
					continue;
				}
				FSimDialogueNode Copy = Node;
				Copy.Id = Node.Id == SagaOffer ? OfferId : Node.Id;
				Existing->Nodes.Add(Copy);
			}
		}
	}

	void SagaDigestRole(FString& Out, const FSimQuestRole& Role)
	{
		TArray<FName> Kinds = Role.ZoneKinds;
		Kinds.Sort(FNameLexicalLess());
		FString KindText;
		for (const FName Kind : Kinds)
		{
			KindText += Kind.ToString() + TEXT(",");
		}
		Out += FString::Printf(TEXT("  role %s %s npc=%s zoneOf=%s kinds=%s zone=%d\n"), *Role.Id.ToString(), Role.Kind == ESimRoleKind::Npc ? TEXT("npc") : TEXT("zone"),
			*Role.Npc.ToString(), *Role.ZoneOf.ToString(), *KindText, Role.Zone);
	}

	void SagaDigestRoles(FString& Out, const TArray<FSimQuestRole>& Roles)
	{
		TArray<FSimQuestRole> Sorted = Roles;
		Sorted.Sort([](const FSimQuestRole& A, const FSimQuestRole& B) { return A.Id.LexicalLess(B.Id); });
		for (const FSimQuestRole& Role : Sorted)
		{
			SagaDigestRole(Out, Role);
		}
	}

	FString SagaNameList(TArray<FName> Names)
	{
		Names.Sort(FNameLexicalLess());
		FString Out;
		for (const FName Name : Names)
		{
			Out += Name.ToString() + TEXT(",");
		}
		return Out;
	}

	FString SagaIntMap(const TMap<FName, int32>& Map)
	{
		TArray<FName> Keys;
		Map.GetKeys(Keys);
		Keys.Sort(FNameLexicalLess());
		FString Out;
		for (const FName Key : Keys)
		{
			Out += FString::Printf(TEXT("%s=%d,"), *Key.ToString(), Map[Key]);
		}
		return Out;
	}

	FString SagaChanges(const TArray<FSimWorldChange>& Changes)
	{
		FString Out;
		for (const FSimWorldChange& Change : Changes)
		{
			Out += FString::Printf(TEXT("%s:%s:%s:%d;"), SimStory::ToString(Change.Kind), *Change.Role.ToString(), *Change.Name.ToString(), Change.Amount);
		}
		return Out;
	}

	TSharedRef<FJsonValue> SagaJsonNames(const TArray<FName>& Names)
	{
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FName Name : Names)
		{
			Values.Add(MakeShared<FJsonValueString>(Name.ToString()));
		}
		return MakeShared<FJsonValueArray>(Values);
	}
}

int32 SimSaga::BandClockMin(int32 Band, int32 PrimarySegments)
{
	// Bands open at about a fifth, two fifths and three fifths of the main clock: well before its doom.
	return Band <= 0 ? 0 : FMath::Max(Band, Band * PrimarySegments / 5);
}

const TCHAR* SimSaga::ToString(ESimSagaPolicy Policy)
{
	static const TCHAR* const Names[] = { TEXT("idle"), TEXT("wander"), TEXT("flee") };
	static_assert(UE_ARRAY_COUNT(Names) == static_cast<int32>(ESimSagaPolicy::Count), "a name per policy");
	const int32 Index = static_cast<int32>(Policy);
	return Index >= 0 && Index < UE_ARRAY_COUNT(Names) ? Names[Index] : TEXT("?");
}

FSimSagaPace SimSaga::Pace(FSimWorldCampaign& Campaign, FSimPartyState& Party, const FSimCampaignRules& PartyRules, ESimSagaPolicy Policy, int32 MaxDays,
	uint64 PolicySeed)
{
	FSimSagaPace Out;
	Out.Policy = Policy;
	FSimRng Rng(PolicySeed, SagaStream + 1);
	for (const FSimClockDef& Def : Campaign.StoryRules.Clocks)
	{
		FSimSagaClockPace& Clock = Out.Clocks.AddDefaulted_GetRef();
		Clock.Clock = Def.Id;
		Clock.bPrimary = Def.bPrimary;
		Clock.Segments = Def.Segments;
		Clock.PortentDays.Init(0, Def.Portents.Num());
	}
	const auto Record = [&Campaign, &Out]()
	{
		for (FSimSagaClockPace& Clock : Out.Clocks)
		{
			const FSimClockState* State = Campaign.Story.FindClock(Clock.Clock);
			if (!State)
			{
				continue;
			}
			for (const int32 Fired : State->PortentsFired)
			{
				if (Clock.PortentDays.IsValidIndex(Fired) && Clock.PortentDays[Fired] == 0)
				{
					Clock.PortentDays[Fired] = Campaign.Clock.Day;
				}
			}
			Clock.DoomDay = State->bDoom && Clock.DoomDay == 0 ? Campaign.Clock.Day : Clock.DoomDay;
			Clock.Filled = State->Filled;
		}
	};
	const auto Settle = [&]()
	{
		for (int32 Guard = 0; Guard < 200; ++Guard)
		{
			if (Campaign.Phase == ESimCampaignPhase::Travelling)
			{
				Campaign.CommitTravel(Party, PartyRules);
			}
			else if (Campaign.Phase == ESimCampaignPhase::FightPending)
			{
				FName Scenario;
				Campaign.TakePendingFight(Scenario);
				Campaign.FightFinished(Policy != ESimSagaPolicy::Flee, false);
				++Out.Fights;
			}
			else
			{
				break;
			}
			Record();
		}
	};
	if (Policy != ESimSagaPolicy::Idle)
	{
		Campaign.RevealAll();
	}
	const int32 FirstDay = Campaign.Clock.Day;
	for (int32 Step = 0; Step < MaxDays * 4 && Campaign.Clock.Day - FirstDay < MaxDays && Campaign.Phase != ESimCampaignPhase::Over; ++Step)
	{
		FString Message;
		Settle();
		if (Policy != ESimSagaPolicy::Idle && Campaign.Phase != ESimCampaignPhase::Over)
		{
			TArray<int32> Next;
			for (const int32 Route : Campaign.World.RoutesOf(Campaign.Zone))
			{
				const int32 Other = Campaign.World.Routes[Route].Other(Campaign.Zone);
				if (Campaign.World.Zones.IsValidIndex(Other) && !Campaign.World.Zones[Other].bSecret)
				{
					Next.Add(Other);
				}
			}
			if (Next.Num() > 0)
			{
				Campaign.LeaveArea(Message);
				if (Campaign.SetOut(Next[Rng.RangeInclusive(0, Next.Num() - 1)], Message))
				{
					Settle();
				}
			}
		}
		if (Campaign.Phase == ESimCampaignPhase::OnMap)
		{
			// Rest on the map if the trip failed: go back in.
			Campaign.SetOut(Campaign.Zone, Message);
			Settle();
		}
		if (Campaign.Phase == ESimCampaignPhase::Over)
		{
			break;
		}
		const int32 DayBefore = Campaign.Clock.Day;
		if (Campaign.LongRest(Party, PartyRules, Message))
		{
			++Out.Rests;
		}
		Settle();
		Record();
		if (Campaign.Clock.Day == DayBefore && Policy == ESimSagaPolicy::Idle)
		{
			// The rest didn't pass the night (it isn't allowed here): nothing more an idle party can do.
			break;
		}
	}
	Record();
	Out.Days = Campaign.Clock.Day - FirstDay;
	Out.bOver = Campaign.Phase == ESimCampaignPhase::Over;
	for (const FSimWorldZone& Zone : Campaign.World.Zones)
	{
		Out.DangerAdded += Campaign.Story.DangerShift(Zone.Index);
	}
	return Out;
}

const TCHAR* SimSaga::ToString(ESimTropeUse Use)
{
	const int32 Index = static_cast<int32>(Use);
	return Index >= 0 && Index < UE_ARRAY_COUNT(UseNames) ? UseNames[Index] : TEXT("?");
}

const TCHAR* SimSaga::ToString(ESimResolutionVia Via)
{
	const int32 Index = static_cast<int32>(Via);
	return Index >= 0 && Index < UE_ARRAY_COUNT(ViaNames) ? ViaNames[Index] : TEXT("?");
}

const FSimTropeRole* FSimTropeDef::FindRole(FName RoleId) const
{
	return Roles.FindByPredicate([RoleId](const FSimTropeRole& Role) { return Role.Id == RoleId; });
}

const FSimTropeResolution* FSimTropeDef::FindResolution(FName Outcome) const
{
	return Resolutions.FindByPredicate([Outcome](const FSimTropeResolution& Each) { return Each.Outcome == Outcome; });
}

const FSimSpineDef* FSimSagaLibrary::FindSpine(FName Id) const
{
	return Spines.FindByPredicate([Id](const FSimSpineDef& Spine) { return Spine.Id == Id; });
}

const FSimTropeDef* FSimSagaLibrary::FindTrope(FName Id) const
{
	return Tropes.FindByPredicate([Id](const FSimTropeDef& Trope) { return Trope.Id == Id; });
}

bool FSimSagaLibrary::LoadFromString(const FString& Json, FSimSagaLibrary& Out, TArray<FString>& OutErrors, const FString& Source)
{
	const int32 Before = OutErrors.Num();
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		OutErrors.Add(FString::Printf(TEXT("%s: not valid JSON"), *Source));
		return false;
	}
	for (const FString& Name : SagaStrings(*Root, TEXT("npcNames")))
	{
		Out.NpcNames.AddUnique(Name);
	}
	SagaEach(*Root, TEXT("spines"), [&Out](const FJsonObject& Obj)
	{
		FSimSpineDef& Spine = Out.Spines.AddDefaulted_GetRef();
		Spine.Id = SagaName(Obj, TEXT("id"));
		Spine.Name = SagaString(Obj, TEXT("name"));
		Spine.Weight = FMath::Max(0, SagaInt(Obj, TEXT("weight"), 1));
		Spine.Premise = SagaString(Obj, TEXT("premise"));
		Spine.Question = SagaString(Obj, TEXT("question"));
		Spine.Vow = SagaString(Obj, TEXT("vow"));
		Spine.End = SagaString(Obj, TEXT("end"));
		Spine.Epilogue = SagaString(Obj, TEXT("epilogue"));
		Spine.Secondary = SagaRange(Obj, TEXT("secondary"), Spine.Secondary);
		Spine.Situations = SagaRange(Obj, TEXT("situations"), Spine.Situations);
		Spine.Twists = SagaRange(Obj, TEXT("twists"), Spine.Twists);
		Spine.PrimaryClock = SagaPacing(Obj, TEXT("primaryClock"));
		Spine.SecondaryClock = SagaPacing(Obj, TEXT("secondaryClock"));
	});
	for (const TCHAR* Field : { TEXT("tropes"), TEXT("situations"), TEXT("hooks") })
	{
		const bool bSituations = FCString::Strcmp(Field, TEXT("situations")) == 0;
		const bool bHooks = FCString::Strcmp(Field, TEXT("hooks")) == 0;
		SagaEach(*Root, Field, [&](const FJsonObject& Obj)
		{
			FSimTropeDef Trope;
			if (SagaLoadTrope(Obj, Trope, OutErrors))
			{
				Trope.bSituation = bSituations;
				Trope.bHook = bHooks;
				if (bSituations)
				{
					Trope.Uses.AddUnique(ESimTropeUse::Situation);
				}
				if (bHooks)
				{
					Trope.Uses.AddUnique(ESimTropeUse::Hook);
				}
				if (Out.FindTrope(Trope.Id))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: trope '%s' is there twice"), *Source, *Trope.Id.ToString()));
				}
				Out.Tropes.Add(Trope);
			}
		});
	}
	return OutErrors.Num() == Before;
}

bool FSimSagaLibrary::LoadFromDirectory(const FString& Directory, FSimSagaLibrary& Out, TArray<FString>& OutErrors)
{
	// tropes.json, then the library files its "include" lists (relative to SimData), in that order.
	TArray<FString> Files = { FPaths::Combine(Directory, TEXT("tropes.json")) };
	bool bOk = true;
	for (int32 Index = 0; Index < Files.Num(); ++Index)
	{
		const FString Path = Files[Index];
		FString Json;
		if (!FFileHelper::LoadFileToString(Json, *Path))
		{
			OutErrors.Add(FString::Printf(TEXT("Could not read %s"), *Path));
			bOk = false;
			continue;
		}
		bOk = LoadFromString(Json, Out, OutErrors, FPaths::GetCleanFilename(Path)) && bOk;
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		if (Index == 0 && FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid())
		{
			for (const FString& Each : SagaStrings(*Root, TEXT("include")))
			{
				Files.Add(FPaths::Combine(Directory, Each));
			}
		}
	}
	return bOk;
}

bool FSimSagaLibrary::Validate(const FSimNpcRules& NpcRules, const FSimWorldRules& WorldRules, TArray<FString>& OutErrors) const
{
	const int32 Before = OutErrors.Num();
	if (Spines.Num() == 0 || Tropes.Num() == 0)
	{
		OutErrors.Add(TEXT("tropes.json: needs spines and tropes"));
	}
	if (NpcNames.Num() < 20)
	{
		OutErrors.Add(TEXT("tropes.json: needs 20 or more npcNames"));
	}
	TMap<FName, FName> ClueOwner;
	TMap<FName, FName> QuestOwner;
	TMap<FName, FName> ClockOwner;
	for (const FSimSpineDef& Spine : Spines)
	{
		const FString Where = FString::Printf(TEXT("tropes.json: spine '%s'"), *Spine.Id.ToString());
		if (Spine.Premise.IsEmpty() || !Spine.Premise.Contains(TEXT("{pitch}")) || Spine.Vow.IsEmpty() || Spine.Epilogue.IsEmpty())
		{
			OutErrors.Add(FString::Printf(TEXT("%s: needs a premise with {pitch}, a vow and an epilogue"), *Where));
		}
		const bool bHasPrimary = Tropes.ContainsByPredicate([&Spine](const FSimTropeDef& Trope) { return Trope.IsFront() && Trope.Spines.Contains(Spine.Id); });
		if (!bHasPrimary)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: no front trope can be its primary"), *Where));
		}
		if (Spine.PrimaryClock.Segments < 3 || Spine.SecondaryClock.Segments < 3)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: clocks need 3 or more segments (2 portents and the doom)"), *Where));
		}
	}
	for (const FSimTropeDef& Trope : Tropes)
	{
		const FString Where = FString::Printf(TEXT("tropes.json: trope '%s'"), *Trope.Id.ToString());
		const auto RoleKnown = [&Trope](FName Role) { return Trope.FindRole(Role) != nullptr; };
		const auto NpcRole = [&Trope](FName Role) { const FSimTropeRole* Found = Trope.FindRole(Role); return Found && Found->Kind == ESimRoleKind::Npc; };
		// Casting order: zone roles with their own kinds, then NPCs in order, then zones of other roles. An NPC living in
		// another role's zone needs that zone cast first: a zone role with zoneKinds, or an NPC role listed before it.
		for (int32 Index = 0; Index < Trope.Roles.Num(); ++Index)
		{
			const FSimTropeRole& Role = Trope.Roles[Index];
			if (Role.Kind != ESimRoleKind::Npc || Role.ZoneOf.IsNone())
			{
				continue;
			}
			const int32 Of = Trope.Roles.IndexOfByPredicate([&Role](const FSimTropeRole& Each) { return Each.Id == Role.ZoneOf; });
			const bool bCastFirst = Of != INDEX_NONE && (Trope.Roles[Of].Kind == ESimRoleKind::Zone ? Trope.Roles[Of].ZoneKinds.Num() > 0 : Of < Index);
			if (!bCastFirst)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: NPC role '%s' lives in '%s', which isn't cast before it (a zone role with zoneKinds, or an NPC role listed earlier)"),
					*Where, *Role.Id.ToString(), *Role.ZoneOf.ToString()));
			}
		}
		if (Trope.Uses.Num() == 0 || Trope.Pitch.IsEmpty())
		{
			OutErrors.Add(FString::Printf(TEXT("%s: needs uses and a pitch"), *Where));
		}
		if (Trope.Can(ESimTropeUse::Front) && !Trope.bHasClock)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: a front needs a clock"), *Where));
		}
		if (Trope.bSituation && (Trope.bHasClock || Trope.Can(ESimTropeUse::Front)))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: a situation has no clock and is never a front"), *Where));
		}
		if (Trope.bHook)
		{
			if (Trope.bHasClock || Trope.Can(ESimTropeUse::Front) || (Trope.HookBackgrounds.Num() == 0 && Trope.HookTags.Num() == 0))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a hook has no clock, is never a front, and names the backgrounds or tags it fits"), *Where));
			}
			if (Trope.HookEpilogue.IsEmpty() || !Trope.HookPass.Contains(TEXT("{heir}")))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a hook needs an epilogue line and a pass line with {heir}"), *Where));
			}
			if (Trope.FindRole(FName(TEXT("hero"))) || Trope.FindRole(FName(TEXT("heir"))))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: 'hero' and 'heir' are the hook's own slots, not roles"), *Where));
			}
		}
		if (!Trope.bSituation && !Trope.bHook && (!Trope.IsFront() || Trope.Spines.Num() == 0))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: every trope can lead a campaign: it needs a clock, 'front' in its uses and the spines it can lead"), *Where));
		}
		if (!Trope.bSituation && !Trope.bHook && Trope.bHasClock && Trope.bHasQuest)
		{
			// The vow can be fulfilled when it leads: some outcome ends its clock.
			const auto Ends = [&Trope](const FSimQuestOutcome& Outcome)
			{
				const int32* Own = Outcome.Clocks.Find(Trope.Clock.Id);
				const int32* Primary = Outcome.Clocks.Find(FName(TEXT("@primary")));
				return (Own && *Own <= -Trope.Clock.Segments) || (Primary && *Primary <= -Trope.Clock.Segments);
			};
			if (!Trope.Quest.Outcomes.ContainsByPredicate(Ends))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: no outcome of its quest ends its clock (by -%d), so it couldn't be won as the primary"), *Where, Trope.Clock.Segments));
			}
		}
		if (!Trope.bHasQuest)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: needs a quest"), *Where));
		}
		if (!RoleKnown(Trope.Villain))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: the villain '%s' isn't a role"), *Where, *Trope.Villain.ToString()));
		}
		for (const FName Spine : Trope.Spines)
		{
			if (!FindSpine(Spine))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown spine '%s'"), *Where, *Spine.ToString()));
			}
		}
		for (const FName Other : Trope.Incompatible)
		{
			if (!FindTrope(Other))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: incompatible with unknown trope '%s'"), *Where, *Other.ToString()));
			}
		}
		for (const FSimTropeRole& Role : Trope.Roles)
		{
			for (const FName Archetype : Role.Archetypes)
			{
				if (!NpcRules.FindArchetype(Archetype))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: role '%s': unknown archetype '%s'"), *Where, *Role.Id.ToString(), *Archetype.ToString()));
				}
			}
			for (const FName Kind : Role.ZoneKinds)
			{
				if (!WorldRules.FindKind(Kind))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: role '%s': unknown zone kind '%s'"), *Where, *Role.Id.ToString(), *Kind.ToString()));
				}
			}
			for (const TPair<FName, FIntPoint>& Axis : Role.Personality)
			{
				if (!NpcRules.FindAxis(Axis.Key))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: role '%s': unknown personality axis '%s'"), *Where, *Role.Id.ToString(), *Axis.Key.ToString()));
				}
			}
			if (!Role.ZoneOf.IsNone())
			{
				const FSimTropeRole* Other = Trope.FindRole(Role.ZoneOf);
				const bool bOk = Other && Other != &Role && (Role.Kind == ESimRoleKind::Zone || Other->Kind == ESimRoleKind::Zone);
				if (!bOk)
				{
					OutErrors.Add(FString::Printf(TEXT("%s: role '%s' is in the zone of unknown role '%s' (an NPC lives in a zone role's zone)"), *Where, *Role.Id.ToString(),
						*Role.ZoneOf.ToString()));
				}
			}
		}
		for (const TPair<FName, TArray<FName>>& Pair : Trope.FactionMemberRoles)
		{
			for (const FName Role : Pair.Value)
			{
				if (!NpcRole(Role))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: faction '%s' member '%s' isn't an NPC role"), *Where, *Pair.Key.ToString(), *Role.ToString()));
				}
			}
		}
		for (const FName Role : Trope.ClockRoles)
		{
			if (!RoleKnown(Role))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: clock role '%s' isn't a role"), *Where, *Role.ToString()));
			}
		}
		for (const FName Role : Trope.QuestRoles)
		{
			if (!RoleKnown(Role))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: quest role '%s' isn't a role"), *Where, *Role.ToString()));
			}
		}
		if (Trope.bHasClock)
		{
			if (FName* Owner = ClockOwner.Find(Trope.Clock.Id))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: clock '%s' is also trope '%s''s"), *Where, *Trope.Clock.Id.ToString(), *Owner->ToString()));
			}
			ClockOwner.Add(Trope.Clock.Id, Trope.Id);
			if (Trope.Clock.Portents.Num() < 2)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a clock needs 2 or more portents (the doom can end the campaign only after clear warning)"), *Where));
			}
		}
		if (!Trope.bHasQuest)
		{
			continue;
		}
		const FSimQuestDef& Quest = Trope.Quest;
		if (FName* Owner = QuestOwner.Find(Quest.Id))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: quest '%s' is also trope '%s''s"), *Where, *Quest.Id.ToString(), *Owner->ToString()));
		}
		QuestOwner.Add(Quest.Id, Trope.Id);
		for (const FSimQuestConclusion& Conclusion : Quest.Conclusions)
		{
			for (const FSimQuestClue& Clue : Conclusion.Clues)
			{
				if (FName* Owner = ClueOwner.Find(Clue.Id))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: clue '%s' is also trope '%s''s"), *Where, *Clue.Id.ToString(), *Owner->ToString()));
				}
				ClueOwner.Add(Clue.Id, Trope.Id);
			}
		}
		if (!NpcRole(Trope.Giver))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: the quest giver '%s' isn't an NPC role"), *Where, *Trope.Giver.ToString()));
		}
		for (const FSimTropeDialogueClue& Clue : Trope.DialogueClues)
		{
			if (!NpcRole(Clue.Role) || !Quest.FindClue(Clue.Clue) || Clue.Ask.IsEmpty())
			{
				OutErrors.Add(FString::Printf(TEXT("%s: dialogue clue '%s' needs a clue of the quest, an NPC role and an ask"), *Where, *Clue.Clue.ToString()));
			}
		}
		// Ways to end: 2 or more, one not a fight, each with a way in.
		TArray<FSimTropeResolution> All = Trope.Resolutions;
		TArray<FSimQuestOutcome> Outcomes = Quest.Outcomes;
		for (const FSimTropeSubversion& Sub : Trope.Subversions)
		{
			All.Append(Sub.Resolutions);
			Outcomes.Append(Sub.Outcomes);
			for (const FSimTropeResolution& Resolution : Sub.Resolutions)
			{
				if (!Sub.Outcomes.ContainsByPredicate([&Resolution](const FSimQuestOutcome& Each) { return Each.Id == Resolution.Outcome; }))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: subversion '%s' resolves to an outcome it doesn't add"), *Where, *Sub.Id.ToString()));
				}
			}
		}
		int32 Ends = 0;
		bool bNotFight = false;
		for (const FSimQuestOutcome& Outcome : Quest.Outcomes)
		{
			const FSimTropeResolution* Resolution = Trope.FindResolution(Outcome.Id);
			if (!Resolution)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: outcome '%s' has no resolution (how it is reached)"), *Where, *Outcome.Id.ToString()));
				continue;
			}
			if (!Outcome.bFailed)
			{
				++Ends;
				bNotFight = bNotFight || (Resolution->Via != ESimResolutionVia::Fight && Resolution->Via != ESimResolutionVia::Ignore);
			}
		}
		if (Ends < 2 || !bNotFight)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: the quest needs 2 or more ways to end, one of them not a fight"), *Where));
		}
		for (const FSimTropeResolution& Resolution : All)
		{
			const FString What = FString::Printf(TEXT("%s: resolution '%s'"), *Where, *Resolution.Outcome.ToString());
			if (!Outcomes.ContainsByPredicate([&Resolution](const FSimQuestOutcome& Each) { return Each.Id == Resolution.Outcome; }))
			{
				OutErrors.Add(What + TEXT(": unknown outcome"));
			}
			if (!Resolution.Role.IsNone() && (!NpcRole(Resolution.Role) || Resolution.Option.IsEmpty()))
			{
				OutErrors.Add(What + TEXT(": offered by an NPC role, with option text"));
			}
			if (!Resolution.Step.IsNone() && !Quest.FindStep(Resolution.Step))
			{
				OutErrors.Add(What + FString::Printf(TEXT(": unknown step '%s'"), *Resolution.Step.ToString()));
			}
			FString Then = Resolution.Then.ToString();
			if (!Resolution.Then.IsNone() && (!Then.RemoveFromStart(TEXT("step:")) || !Quest.FindStep(FName(*Then))))
			{
				OutErrors.Add(What + FString::Printf(TEXT(": 'then' needs step:<a step of the quest>, not '%s'"), *Resolution.Then.ToString()));
			}
		}
		if (Trope.bHasClock)
		{
			bool bSetBack = false;
			for (const FSimQuestOutcome& Outcome : Quest.Outcomes)
			{
				bSetBack = bSetBack || Outcome.Clocks.FindRef(Trope.Clock.Id) < 0;
			}
			if (!bSetBack)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: no outcome sets the clock back"), *Where));
			}
		}
		for (const FSimTropeVariation& Variation : Trope.Variations)
		{
			for (const TPair<FName, FSimTropeRoleChange>& Change : Variation.Roles)
			{
				if (!RoleKnown(Change.Key))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: variation '%s' changes unknown role '%s'"), *Where, *Variation.Id.ToString(), *Change.Key.ToString()));
				}
				for (const FName Archetype : Change.Value.Archetypes)
				{
					if (!NpcRules.FindArchetype(Archetype))
					{
						OutErrors.Add(FString::Printf(TEXT("%s: variation '%s': unknown archetype '%s'"), *Where, *Variation.Id.ToString(), *Archetype.ToString()));
					}
				}
			}
		}
	}
	return OutErrors.Num() == Before;
}

const FSimSagaPick* FSimSagaBible::Primary() const
{
	return Picks.FindByPredicate([](const FSimSagaPick& Pick) { return Pick.bPrimary; });
}

bool SimSaga::Generate(const FSimSagaLibrary& Library, const FSimWorldRules& WorldRules, const FSimNpcRules& NpcRules, uint64 Seed,
	const FSimSagaOptions& Options, FSimSagaBible& OutBible, TArray<FString>& OutErrors)
{
	OutBible = FSimSagaBible();
	OutBible.Seed = Seed;
	OutBible.bTemplatePacing = Options.bTemplatePacing;
	FSimWorld World;
	if (!SimWorld::Generate(WorldRules, Seed, World, OutErrors))
	{
		return false;
	}
	FSagaBuild Build(Library, NpcRules, Options, World, Seed, OutBible);

	// Spine and tone.
	Build.Spine = Options.Spine.IsNone() ? nullptr : Library.FindSpine(Options.Spine);
	if (!Build.Spine)
	{
		// The ledger: never the last campaign's spine twice in a row, and less of the recent ones.
		const FSimSagaLedger* Ledger = Options.Ledger;
		const FName Last = Ledger && Library.Spines.Num() > 1 ? Ledger->LastSpine() : NAME_None;
		const int32 Index = SagaWeighted(Build.Rng, Library.Spines, [Ledger, Last](const FSimSpineDef& Spine)
		{
			if (Spine.Id == Last)
			{
				return 0.0;
			}
			double Factor = 1.0;
			for (int32 Age = 1; Ledger && Age <= Ledger->Entries.Num(); ++Age)
			{
				Factor *= Ledger->Entries[Ledger->Entries.Num() - Age].Spine == Spine.Id ? 1.0 - FMath::Pow(FSimSagaLedger::Decay, static_cast<double>(Age)) : 1.0;
			}
			return Spine.Weight * Factor;
		});
		Build.Spine = Library.Spines.IsValidIndex(Index) ? &Library.Spines[Index] : nullptr;
	}
	if (Options.Ledger)
	{
		OutBible.Ledger = *Options.Ledger;
	}
	if (!Build.Spine)
	{
		OutErrors.Add(TEXT("Saga: no spine"));
		return false;
	}
	OutBible.Spine = Build.Spine->Id;
	OutBible.Grim = Options.Grim != MIN_int32 ? FMath::Clamp(Options.Grim, -3, 3) : Build.Rng.RangeInclusive(-3, 3);
	OutBible.Weird = Options.Weird != MIN_int32 ? FMath::Clamp(Options.Weird, -3, 3) : Build.Rng.RangeInclusive(-3, 3);

	// Forced tropes, then the primary front, secondary fronts and situations.
	TArray<const FSimTropeDef*> Forced;
	for (const FName Id : Options.Tropes)
	{
		if (const FSimTropeDef* Trope = Library.FindTrope(Id))
		{
			Forced.Add(Trope);
		}
		else
		{
			OutErrors.Add(FString::Printf(TEXT("Saga: unknown trope '%s'"), *Id.ToString()));
			return false;
		}
	}
	const int32 SecondaryWanted = Build.Rng.RangeInclusive(Build.Spine->Secondary.X, Build.Spine->Secondary.Y);
	const int32 SituationsWanted = Build.Rng.RangeInclusive(Build.Spine->Situations.X, Build.Spine->Situations.Y);
	const auto Fronts = [&OutBible]() { return OutBible.Picks.FilterByPredicate([](const FSimSagaPick& Pick) { return Pick.Use == ESimTropeUse::Front; }).Num(); };
	for (int32 Index = 0; Index < Forced.Num(); ++Index)
	{
		const FSimTropeDef* Trope = Forced[Index];
		const bool bPrimary = Index == 0 && Trope->IsFront() && !Options.bTemplatePacing;
		const bool bFront = Trope->IsFront() && (Index == 0 || Fronts() < SecondaryWanted + 1);
		if (!Build.Add({ Trope }, bFront ? ESimTropeUse::Front : ESimTropeUse::Situation, bPrimary))
		{
			OutErrors.Add(FString::Printf(TEXT("Saga: trope '%s' can't be cast in this world (seed %llu)"), *Trope->Id.ToString(), Seed));
			return false;
		}
	}
	if (!Options.bOnlyForced)
	{
		if (!OutBible.Primary())
		{
			if (!Build.Add(Build.Candidates(ESimTropeUse::Front, true), ESimTropeUse::Front, true))
			{
				OutErrors.Add(FString::Printf(TEXT("Saga: no primary front fits this world (seed %llu, spine %s)"), Seed, *Build.Spine->Id.ToString()));
				return false;
			}
		}
		// The primary sets the tone's centre: pull the point into its ranges (unless the player forced it).
		const FSimTropeDef* PrimaryTrope = Library.FindTrope(OutBible.Primary()->Trope);
		if (Options.Grim == MIN_int32)
		{
			OutBible.Grim = FMath::Clamp(OutBible.Grim, PrimaryTrope->Grim.X, PrimaryTrope->Grim.Y);
		}
		if (Options.Weird == MIN_int32)
		{
			OutBible.Weird = FMath::Clamp(OutBible.Weird, PrimaryTrope->Weird.X, PrimaryTrope->Weird.Y);
		}
		while (Fronts() < SecondaryWanted + 1 && Build.Add(Build.Candidates(ESimTropeUse::Front, false), ESimTropeUse::Front, false))
		{
		}
		// Side situations band by band through the campaign: SituationsWanted is per band.
		int32 Situations = OutBible.Picks.Num() - Fronts();
		const int32 Bands = Options.bTemplatePacing ? 1 : SimSaga::SituationBands;
		for (int32 Band = 0; Band < Bands; ++Band)
		{
			const int32 Wanted = Band == 0 ? SituationsWanted : Build.Rng.RangeInclusive(Build.Spine->Situations.X, Build.Spine->Situations.Y);
			for (int32 Made = Band == 0 ? Situations : 0; Made < Wanted && Build.Add(Build.Candidates(ESimTropeUse::Situation, false), ESimTropeUse::Situation, false); ++Made)
			{
				OutBible.Picks.Last().Band = Band;
			}
		}
	}

	// A personal hook for each hero (story step 3), from the hook library, by background.
	for (const FSimHookHero& Hero : Options.Heroes)
	{
		Build.AddHook(Hero);
	}
	OutBible.Story.SagaHeroes = Options.Heroes;

	// The twist budget: subversions from different picks.
	// Research 4.2: 0 to 1 subversion per campaign, sometimes 2 in a weird one; from different families.
	const int32 TwistMax = Build.Spine->Twists.Y + (OutBible.Weird >= 2 && Build.Spine->Twists.Y > 0 ? 1 : 0);
	Build.Budget = Options.bNoSubversion ? 0 : Build.Rng.RangeInclusive(Build.Spine->Twists.X, TwistMax);
	OutBible.TwistBudget = Build.Budget;
	if (!Options.bNoSubversion && !Options.Subversion.IsNone())
	{
		for (FSimSagaPick& Pick : OutBible.Picks)
		{
			const FSimTropeDef* Trope = Library.FindTrope(Pick.Trope);
			if (Trope->Subversions.ContainsByPredicate([&Options](const FSimTropeSubversion& Sub) { return Sub.Id == Options.Subversion; }))
			{
				Pick.Subversion = Options.Subversion;
				Build.Budget = 0;
			}
		}
	}
	while (Build.Budget > 0)
	{
		struct FTwist
		{
			int32 Pick;
			const FSimTropeSubversion* Sub;
		};
		TArray<FTwist> Twists;
		for (int32 Index = 0; Index < OutBible.Picks.Num(); ++Index)
		{
			const FSimTropeDef* Trope = Library.FindTrope(OutBible.Picks[Index].Trope);
			for (const FSimTropeSubversion& Sub : Trope->Subversions)
			{
				const bool bFamilyTwisted = OutBible.Picks.ContainsByPredicate([&Library, Trope](const FSimSagaPick& Other)
				{
					const FSimTropeDef* OtherTrope = Library.FindTrope(Other.Trope);
					return !Other.Subversion.IsNone() && OtherTrope && OtherTrope->Family == Trope->Family;
				});
				const bool bCooling = Options.Ledger && Options.Ledger->TwistCooling(Sub.Id);
				if (OutBible.Picks[Index].Subversion.IsNone() && Sub.BudgetCost <= Build.Budget && !bFamilyTwisted && !bCooling)
				{
					Twists.Add({ Index, &Sub });
				}
			}
		}
		const int32 Index = SagaWeighted(Build.Rng, Twists, [](const FTwist& Twist) { return Twist.Sub->Weight; });
		if (Index == INDEX_NONE)
		{
			break;
		}
		OutBible.Picks[Twists[Index].Pick].Subversion = Twists[Index].Sub->Id;
		Build.Budget -= FMath::Max(1, Twists[Index].Sub->BudgetCost);
	}

	// Write it all out: the primary first (its clock is '@primary').
	OutBible.Picks.StableSort([](const FSimSagaPick& A, const FSimSagaPick& B) { return A.bPrimary && !B.bPrimary; });
	for (FSimSagaPick& Pick : OutBible.Picks)
	{
		SagaInstantiate(Build, Pick);
	}

	// The premise, filled.
	const FSimSagaPick* Primary = OutBible.Primary();
	const FSimSagaPick& Lead = Primary ? *Primary : OutBible.Picks[0];
	const FSimTropeDef* LeadTrope = Library.FindTrope(Lead.Trope);
	FString Pitch = SagaFill(LeadTrope->Pitch, Lead);
	const FString BeforePitch = Build.Spine->Premise.Left(Build.Spine->Premise.Find(TEXT("{pitch}"))).TrimEnd();
	if (Pitch.Len() > 0 && (BeforePitch.IsEmpty() || BeforePitch.EndsWith(TEXT(".")) || BeforePitch.EndsWith(TEXT("!")) || BeforePitch.EndsWith(TEXT("?"))))
	{
		// The pitch opens a sentence.
		Pitch[0] = FChar::ToUpper(Pitch[0]);
	}
	OutBible.Premise = Build.Spine->Premise.Replace(TEXT("{pitch}"), *Pitch);
	TArray<FString> Also;
	for (const FSimSagaPick& Pick : OutBible.Picks)
	{
		if (&Pick != &Lead && Pick.Use == ESimTropeUse::Front)
		{
			Also.Add(SagaFill(Library.FindTrope(Pick.Trope)->Pitch, Pick));
		}
	}
	if (Also.Num() > 0)
	{
		OutBible.Premise += TEXT(" Meanwhile, ") + FString::Join(Also, TEXT(" And ")) ;
	}
	OutBible.Question = Build.Spine->Question;
	OutBible.Vow = Build.Spine->Vow.Replace(TEXT("{villain}"), *Lead.Names.FindRef(LeadTrope->Villain));
	OutBible.End = Build.Spine->End;
	OutBible.Epilogue = Build.Spine->Epilogue.Replace(TEXT("{villain}"), *Lead.Names.FindRef(LeadTrope->Villain));
	if (OutBible.Epilogue.Len() > 0)
	{
		OutBible.Epilogue[0] = FChar::ToUpper(OutBible.Epilogue[0]);
	}
	for (FSimClockDef& Clock : OutBible.Story.Clocks)
	{
		Clock.EpilogueText = Clock.bPrimary ? OutBible.Epilogue : FString();
	}
	OutBible.Scale = LeadTrope->Scale;
	TArray<FName> Themes = LeadTrope->Themes;
	while (Themes.Num() > 2)
	{
		Themes.RemoveAt(Build.Rng.RangeInclusive(0, Themes.Num() - 1));
	}
	OutBible.Themes = Themes;
	if (OutBible.Premise.Len() > 0)
	{
		OutBible.Premise[0] = FChar::ToUpper(OutBible.Premise[0]);
	}

	OutBible.Story.SagaSeed = Seed;
	OutBible.Story.SagaSpine = OutBible.Spine;
	OutBible.Story.SagaLedger = Options.Ledger ? Options.Ledger->ToJson() : FString();
	FSimNpcRules Applied;
	FSimStoryRules Story;
	Apply(OutBible, NpcRules, Applied, Story);
	OutBible.Fingerprint = Fingerprint(Story, Applied);
	OutBible.Story.SagaFingerprint = OutBible.Fingerprint;
	return true;
}

void SimSaga::Apply(const FSimSagaBible& Bible, const FSimNpcRules& BaseNpcRules, FSimNpcRules& OutNpcRules, FSimStoryRules& OutStory)
{
	OutNpcRules = BaseNpcRules;
	// Only the hand-written named NPCs the bible cast: the rest speak of stories this campaign hasn't got.
	OutNpcRules.Named = BaseNpcRules.Named.FilterByPredicate([&Bible](const FSimNamedNpcDef& Def) { return Bible.AuthoredNpcs.Contains(Def.Id); });
	TSet<FName> Kept;
	for (const FSimNamedNpcDef& Def : OutNpcRules.Named)
	{
		Kept.Add(Def.Dialogue);
	}
	OutNpcRules.Trees = BaseNpcRules.Trees.FilterByPredicate([&Kept](const FSimDialogueTree& Tree) { return Kept.Contains(Tree.Id); });
	OutNpcRules.Named.Append(Bible.Npcs);
	OutNpcRules.Trees.Append(Bible.Trees);
	OutStory = Bible.Story;
	OutStory.SagaSeed = Bible.Seed;
	OutStory.SagaSpine = Bible.Spine;
}

bool SimSaga::Check(const FSimSagaBible& Bible, const FSimSagaLibrary& Library, const FSimNpcRules& NpcRules, const FSimWorldRules& WorldRules,
	TArray<FString>& OutErrors)
{
	const int32 Before = OutErrors.Num();
	TArray<FString> Warnings;
	Bible.Story.Validate(NpcRules, WorldRules, OutErrors, Warnings);
	// The vow can be fulfilled: some quest outcome ends the primary clock.
	for (const FSimClockDef& Clock : Bible.Story.Clocks)
	{
		if (!Clock.bPrimary)
		{
			continue;
		}
		const bool bEndable = Bible.Story.Quests.ContainsByPredicate([&Clock](const FSimQuestDef& Quest)
		{
			return Quest.Outcomes.ContainsByPredicate([&Clock](const FSimQuestOutcome& Outcome)
			{
				const int32* Amount = Outcome.Clocks.Find(Clock.Id);
				return Amount && *Amount <= -Clock.Segments;
			});
		});
		if (!bEndable)
		{
			OutErrors.Add(FString::Printf(TEXT("no quest outcome ends the primary clock '%s': the vow can't be fulfilled"), *Clock.Id.ToString()));
		}
	}
	TSet<FName> Cast;
	for (const FSimSagaPick& Pick : Bible.Picks)
	{
		const FSimTropeDef* Trope = Library.FindTrope(Pick.Trope);
		if (!Trope)
		{
			OutErrors.Add(FString::Printf(TEXT("pick of unknown trope '%s'"), *Pick.Trope.ToString()));
			continue;
		}
		for (const TPair<FName, FName>& Pair : Pick.CastNpcs)
		{
			if (Pick.Reused.Contains(Pair.Key))
			{
				continue;
			}
			if (Cast.Contains(Pair.Value))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: NPC '%s' is cast twice"), *Pick.Trope.ToString(), *Pair.Value.ToString()));
			}
			Cast.Add(Pair.Value);
		}
		const FSimQuestDef* Quest = Bible.Story.FindQuest(Trope->Quest.Id);
		if (!Quest)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: its quest is missing"), *Pick.Trope.ToString()));
			continue;
		}
		TArray<FSimTropeResolution> Resolutions = Trope->Resolutions;
		if (const FSimTropeSubversion* Sub = Trope->Subversions.FindByPredicate([&Pick](const FSimTropeSubversion& Each) { return Each.Id == Pick.Subversion; }))
		{
			Resolutions.Append(Sub->Resolutions);
		}
		int32 Ends = 0;
		bool bNotFight = false;
		for (const FSimQuestOutcome& Outcome : Quest->Outcomes)
		{
			const FSimTropeResolution* Resolution = Resolutions.FindByPredicate([&Outcome](const FSimTropeResolution& Each) { return Each.Outcome == Outcome.Id; });
			if (!Outcome.bFailed && Resolution)
			{
				++Ends;
				bNotFight = bNotFight || (Resolution->Via != ESimResolutionVia::Fight && Resolution->Via != ESimResolutionVia::Ignore);
			}
		}
		if (Ends < 2 || !bNotFight)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: fewer than 2 ways to end, or all of them fights"), *Quest->Id.ToString()));
		}
	}
	for (const FSimClockDef& Clock : Bible.Story.Clocks)
	{
		bool bSetBack = false;
		for (const FSimQuestDef& Quest : Bible.Story.Quests)
		{
			for (const FSimQuestOutcome& Outcome : Quest.Outcomes)
			{
				bSetBack = bSetBack || Outcome.Clocks.FindRef(Clock.Id) < 0;
			}
		}
		if (!bSetBack)
		{
			OutErrors.Add(FString::Printf(TEXT("clock '%s': nothing can set it back"), *Clock.Id.ToString()));
		}
		// Intention: every front's agenda is someone's (a faction of this campaign) or a danger's (no faction), and has a quest against it.
		if (!Clock.Faction.IsNone() && !Bible.Story.FindFaction(Clock.Faction))
		{
			OutErrors.Add(FString::Printf(TEXT("clock '%s': its faction '%s' isn't in this campaign"), *Clock.Id.ToString(), *Clock.Faction.ToString()));
		}
		if (Clock.bDoomEndsCampaign && (!Clock.bPrimary || Clock.Portents.Num() < 2))
		{
			OutErrors.Add(FString::Printf(TEXT("clock '%s': only the primary doom, after 2 or more portents, can end the campaign"), *Clock.Id.ToString()));
		}
	}
	for (const FSimNamedNpcDef& Def : Bible.Npcs)
	{
		if (!Bible.Trees.ContainsByPredicate([&Def](const FSimDialogueTree& Tree) { return Tree.Id == Def.Dialogue; }))
		{
			OutErrors.Add(FString::Printf(TEXT("made NPC '%s' has no dialogue"), *Def.Id.ToString()));
		}
	}
	if (!Bible.Primary() && !Bible.bTemplatePacing)
	{
		OutErrors.Add(TEXT("no primary front"));
	}
	return OutErrors.Num() == Before;
}

bool SimSaga::CheckInWorld(const FSimSagaBible& Bible, const FSimWorldRules& WorldRules, const FSimAreaRules& AreaRules, const FSimNpcRules& NpcRules,
	const FSimStoryRules& Story, TArray<FString>& OutErrors)
{
	const int32 Before = OutErrors.Num();
	FSimWorldCampaign Campaign;
	Campaign.StoryRules = Story;
	TArray<FString> StartErrors;
	if (!Campaign.Start(WorldRules, AreaRules, NpcRules, Bible.Seed, StartErrors))
	{
		OutErrors.Append(StartErrors);
		OutErrors.Add(TEXT("the campaign didn't start"));
		return false;
	}
	for (const FSimWorldLogEntry& Entry : Campaign.Log)
	{
		if (Entry.Text.StartsWith(TEXT("Error")) || Entry.Text.Contains(TEXT("sleeps:")) || Entry.Text.Contains(TEXT("nowhere to live")))
		{
			OutErrors.Add(TEXT("start: ") + Entry.Text);
		}
	}
	for (const FSimClockDef& Clock : Story.Clocks)
	{
		const FSimClockState* State = Campaign.Story.FindClock(Clock.Id);
		// (A hidden clock may already be revealed: the party can start in a zone that scouting it reveals.)
		if (!State || State->bStopped || (Clock.bStartRevealed && !State->bRevealed))
		{
			OutErrors.Add(FString::Printf(TEXT("clock '%s' didn't start as written"), *Clock.Id.ToString()));
		}
	}
	for (const FSimNamedNpcDef& Def : Bible.Npcs)
	{
		const FSimNpc* Npc = Campaign.Npcs.FindByPredicate([&Def](const FSimNpc& Each) { return Each.bNamed && Each.Id == Def.Id; });
		if (!Npc || Npc->Zone != Def.Zone)
		{
			OutErrors.Add(FString::Printf(TEXT("'%s' isn't where the generator cast them"), *Def.Id.ToString()));
		}
	}
	for (const FSimQuestDef& Quest : Story.Quests)
	{
		TArray<FString> Lines;
		Campaign.QuestAction(Quest.Id, FName(TEXT("offer")), Lines);
		if (Campaign.Story.StatusOf(Quest.Id) != ESimQuestStatus::Offered)
		{
			OutErrors.Add(FString::Printf(TEXT("quest '%s' can't be offered: %s"), *Quest.Id.ToString(), *FString::Join(Lines, TEXT(" "))));
		}
	}
	return OutErrors.Num() == Before;
}

FString SimSaga::DigestFaction(const FSimFactionDef& Faction)
{
	return FString::Printf(TEXT("faction %s '%s' npcs=%s tags=%s rivals=%s start=%d\n"), *Faction.Id.ToString(), *Faction.Name, *SagaNameList(Faction.MemberNpcs),
		*SagaNameList(Faction.MemberTags), *SagaNameList(Faction.Rivals), Faction.Start);
}

FString SimSaga::DigestClock(const FSimClockDef& Clock)
{
	FString Out = FString::Printf(TEXT("clock %s '%s' faction=%s segments=%d primary=%d startRevealed=%d ends=%d ticks=%d/%d/%d\n"), *Clock.Id.ToString(), *Clock.Name,
		*Clock.Faction.ToString(), Clock.Segments, Clock.bPrimary ? 1 : 0, Clock.bStartRevealed ? 1 : 0, Clock.bDoomEndsCampaign ? 1 : 0, Clock.TickEveryRests, Clock.TickOnFlee,
		Clock.DailyPercent);
	SagaDigestRoles(Out, Clock.Roles);
	for (const FSimPortentDef& Portent : Clock.Portents)
	{
		Out += FString::Printf(TEXT("  portent %d '%s' %s\n"), Portent.At, *Portent.Text, *SagaChanges(Portent.Changes));
	}
	Out += Clock.EpilogueText.IsEmpty() ? FString() : FString::Printf(TEXT("  epilogue '%s'\n"), *Clock.EpilogueText);
	Out += FString::Printf(TEXT("  doom '%s' %s\n  reveal clues=%s flags=%s rumor=%s scout=%s\n"), *Clock.DoomText, *SagaChanges(Clock.DoomChanges), *SagaNameList(Clock.RevealClues),
		*SagaNameList(Clock.RevealFlags), *Clock.RevealRumorRole.ToString(), *Clock.RevealScoutRole.ToString());
	return Out;
}

FString SimSaga::DigestQuest(const FSimQuestDef& Quest)
{
	FString Out = FString::Printf(TEXT("quest %s '%s' '%s' kind=%s rank=%s deadline=%d/%s\n"), *Quest.Id.ToString(), *Quest.Title, *Quest.Summary, SimStory::ToString(Quest.Kind),
		SimStory::ToString(Quest.Rank), Quest.DeadlineDays, *Quest.DeadlineOutcome.ToString());
	SagaDigestRoles(Out, Quest.Roles);
	for (const FSimQuestStep& Step : Quest.Steps)
	{
		Out += FString::Printf(TEXT("  step %s '%s' any=%d next=%s flags=%s\n"), *Step.Id.ToString(), *Step.Text, Step.bAny ? 1 : 0, *Step.Next.ToString(), *SagaNameList(Step.Flags));
		for (const FSimQuestObjective& Goal : Step.Objectives)
		{
			Out += FString::Printf(TEXT("    %s %s x%d '%s'\n"), SimStory::ToString(Goal.Kind), *Goal.Target.ToString(), Goal.Count, *Goal.Text);
		}
	}
	for (const FSimQuestConclusion& Conclusion : Quest.Conclusions)
	{
		Out += FString::Printf(TEXT("  conclusion %s '%s'\n"), *Conclusion.Id.ToString(), *Conclusion.Text);
		for (const FSimQuestClue& Clue : Conclusion.Clues)
		{
			Out += FString::Printf(TEXT("    clue %s '%s' search=%s@%s rumor=%s flag=%s\n"), *Clue.Id.ToString(), *Clue.Text, *Clue.SearchRole.ToString(), *Clue.SearchAt.ToString(),
				*Clue.RumorRole.ToString(), *Clue.Flag.ToString());
		}
	}
	for (const FSimQuestOutcome& Outcome : Quest.Outcomes)
	{
		Out += FString::Printf(TEXT("  outcome %s '%s' failed=%d reward=%s flags=%s clocks=%s reputation=%s\n"), *Outcome.Id.ToString(), *Outcome.Text, Outcome.bFailed ? 1 : 0,
			*Outcome.Reward.Describe(), *SagaNameList(Outcome.Flags), *SagaIntMap(Outcome.Clocks), *SagaIntMap(Outcome.Reputation));
	}
	return Out;
}

FString SimSaga::Digest(const FSimStoryRules& Story)
{
	FString Out;
	TArray<FSimFactionDef> Factions = Story.Factions;
	Factions.Sort([](const FSimFactionDef& A, const FSimFactionDef& B) { return A.Id.LexicalLess(B.Id); });
	for (const FSimFactionDef& Faction : Factions)
	{
		Out += DigestFaction(Faction);
	}
	TArray<FSimClockDef> Clocks = Story.Clocks;
	Clocks.Sort([](const FSimClockDef& A, const FSimClockDef& B) { return A.Id.LexicalLess(B.Id); });
	for (const FSimClockDef& Clock : Clocks)
	{
		Out += DigestClock(Clock);
	}
	TArray<FSimQuestDef> Quests = Story.Quests;
	Quests.Sort([](const FSimQuestDef& A, const FSimQuestDef& B) { return A.Id.LexicalLess(B.Id); });
	for (const FSimQuestDef& Quest : Quests)
	{
		Out += DigestQuest(Quest);
	}
	for (const FSimHeroHookDef& Hook : Story.HeroHooks)
	{
		Out += FString::Printf(TEXT("hook %s %s %s|%s|%s|%s|%s\n"), *Hook.Quest.ToString(), *Hook.Hero.ToString(), *Hook.HeroName, *SagaNameList(Hook.Backgrounds),
			*SagaNameList(Hook.Tags), *Hook.Pass, *Hook.Epilogue);
	}
	return Out;
}

uint32 SimSaga::Fingerprint(const FSimStoryRules& Story, const FSimNpcRules& NpcRules)
{
	uint32 Crc = FCrc::StrCrc32(*Digest(Story));
	for (const FSimNamedNpcDef& Def : NpcRules.Named)
	{
		Crc = FCrc::StrCrc32(*FString::Printf(TEXT("%s|%s|%s|%s|%d|%s"), *Def.Id.ToString(), *Def.Name, *Def.Role, *Def.Archetype.ToString(), Def.Zone, *SagaIntMap(Def.Personality)), Crc);
	}
	for (const FSimDialogueTree& Tree : NpcRules.Trees)
	{
		Crc = FCrc::StrCrc32(*FString::Printf(TEXT("%s|%d"), *Tree.Id.ToString(), Tree.Nodes.Num()), Crc);
		for (const FSimDialogueNode& Node : Tree.Nodes)
		{
			Crc = FCrc::StrCrc32(*FString::Printf(TEXT("%s|%d|%s"), *Node.Id.ToString(), Node.Options.Num(), *Node.Line), Crc);
		}
	}
	return Crc;
}

FSimSagaFeatures SimSaga::Features(const FSimSagaBible& Bible, const FSimSagaLibrary& Library)
{
	FSimSagaFeatures Out;
	Out.Spine = Bible.Spine;
	Out.Grim = Bible.Grim;
	Out.Weird = Bible.Weird;
	Out.Scale = Bible.Scale;
	Out.Themes = Bible.Themes;
	Out.Quests = Bible.Story.Quests.Num();
	Out.Npcs = Bible.Npcs.Num() + Bible.AuthoredNpcs.Num();
	Out.Twist = NAME_None;
	int32 Fights = 0;
	int32 Resolutions = 0;
	for (const FSimSagaPick& Pick : Bible.Picks)
	{
		const FSimTropeDef* Trope = Library.FindTrope(Pick.Trope);
		Out.Tropes.Add(Pick.Trope);
		Out.Signature.Add(Pick.Trope);
		if (!Pick.Variation.IsNone())
		{
			Out.Signature.Add(FName(*FString::Printf(TEXT("%s.%s"), *Pick.Trope.ToString(), *Pick.Variation.ToString())));
		}
		if (!Pick.Subversion.IsNone())
		{
			Out.Signature.Add(FName(*FString::Printf(TEXT("%s!%s"), *Pick.Trope.ToString(), *Pick.Subversion.ToString())));
			Out.Twist = Pick.Subversion;
		}
		Out.Fronts += Pick.Use == ESimTropeUse::Front ? 1 : 0;
		if (Pick.bPrimary && Trope)
		{
			Out.Primary = Pick.Trope;
			Out.PrimaryFamily = Trope->Family;
			Out.VillainArchetype = Pick.VillainArchetype;
		}
		if (Trope)
		{
			TArray<FSimTropeResolution> All = Trope->Resolutions;
			if (const FSimTropeSubversion* Sub = Trope->Subversions.FindByPredicate([&Pick](const FSimTropeSubversion& Each) { return Each.Id == Pick.Subversion; }))
			{
				All.Append(Sub->Resolutions);
			}
			for (const FSimTropeResolution& Resolution : All)
			{
				if (Resolution.Via != ESimResolutionVia::Ignore)
				{
					++Resolutions;
					Fights += Resolution.Via == ESimResolutionVia::Fight ? 1 : 0;
				}
			}
		}
	}
	int32 Clues = 0;
	int32 Conclusions = 0;
	for (const FSimQuestDef& Quest : Bible.Story.Quests)
	{
		for (const FSimQuestConclusion& Conclusion : Quest.Conclusions)
		{
			++Conclusions;
			Clues += Conclusion.Clues.Num();
		}
	}
	Out.ClueRedundancy = Conclusions > 0 ? static_cast<double>(Clues) / Conclusions : 0.0;
	Out.FightShare = Resolutions > 0 ? static_cast<double>(Fights) / Resolutions : 0.0;
	return Out;
}

double SimSaga::Distance(const FSimSagaFeatures& A, const FSimSagaFeatures& B)
{
	TSet<FName> SetA(A.Signature);
	TSet<FName> SetB(B.Signature);
	const int32 Both = SetA.Intersect(SetB).Num();
	const int32 Either = SetA.Union(SetB).Num();
	const double Jaccard = Either > 0 ? static_cast<double>(Both) / Either : 1.0;
	double Features = 0.0;
	int32 Count = 0;
	const auto Differ = [&Features, &Count](bool bDiffer) { Features += bDiffer ? 1.0 : 0.0; ++Count; };
	const auto Gap = [&Features, &Count](double X, double Y, double Range) { Features += FMath::Min(1.0, FMath::Abs(X - Y) / Range); ++Count; };
	Differ(A.Spine != B.Spine);
	Differ(A.Primary != B.Primary);
	Differ(A.VillainArchetype != B.VillainArchetype);
	Differ(A.Twist != B.Twist);
	Differ(A.Scale != B.Scale);
	Gap(A.Grim, B.Grim, 6.0);
	Gap(A.Weird, B.Weird, 6.0);
	Gap(A.Fronts, B.Fronts, 2.0);
	Gap(A.Quests, B.Quests, 4.0);
	Gap(A.FightShare, B.FightShare, 1.0);
	return 0.5 * (1.0 - Jaccard) + 0.5 * (Count > 0 ? Features / Count : 0.0);
}

FString FSimSagaBible::ToJson() const
{
	const TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
	Root->SetStringField(TEXT("seed"), FString::Printf(TEXT("%llu"), static_cast<unsigned long long>(Seed)));
	Root->SetStringField(TEXT("spine"), Spine.ToString());
	const TSharedRef<FJsonObject> Tone = MakeShared<FJsonObject>();
	Tone->SetNumberField(TEXT("grim"), Grim);
	Tone->SetNumberField(TEXT("weird"), Weird);
	Tone->SetStringField(TEXT("scale"), Scale.ToString());
	Root->SetObjectField(TEXT("tone"), Tone);
	Root->SetField(TEXT("themes"), SagaJsonNames(Themes));
	Root->SetStringField(TEXT("premise"), Premise);
	Root->SetStringField(TEXT("question"), Question);
	Root->SetStringField(TEXT("vow"), Vow);
	Root->SetStringField(TEXT("end"), End);
	Root->SetStringField(TEXT("epilogue"), Epilogue);
	TArray<TSharedPtr<FJsonValue>> PickValues;
	for (const FSimSagaPick& Pick : Picks)
	{
		const TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("trope"), Pick.Trope.ToString());
		Obj->SetStringField(TEXT("use"), SimSaga::ToString(Pick.Use));
		if (!Pick.Hero.IsNone())
		{
			Obj->SetStringField(TEXT("hero"), Pick.Hero.ToString());
			Obj->SetStringField(TEXT("background"), Pick.Background.ToString());
		}
		Obj->SetBoolField(TEXT("primary"), Pick.bPrimary);
		if (!Pick.Variation.IsNone())
		{
			Obj->SetStringField(TEXT("variation"), Pick.Variation.ToString());
		}
		if (!Pick.Subversion.IsNone())
		{
			Obj->SetStringField(TEXT("twist"), Pick.Subversion.ToString());
		}
		const TSharedRef<FJsonObject> Cast = MakeShared<FJsonObject>();
		for (const TPair<FName, FString>& Pair : Pick.Names)
		{
			Cast->SetStringField(Pair.Key.ToString(), Pair.Value);
		}
		Obj->SetObjectField(TEXT("cast"), Cast);
		PickValues.Add(MakeShared<FJsonValueObject>(Obj));
	}
	Root->SetArrayField(TEXT("tropes"), PickValues);
	TArray<TSharedPtr<FJsonValue>> NpcValues;
	for (const FSimNamedNpcDef& Def : Npcs)
	{
		const TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("id"), Def.Id.ToString());
		Obj->SetStringField(TEXT("name"), Def.Name);
		Obj->SetStringField(TEXT("role"), Def.Role);
		Obj->SetStringField(TEXT("archetype"), Def.Archetype.ToString());
		Obj->SetNumberField(TEXT("zone"), Def.Zone);
		NpcValues.Add(MakeShared<FJsonValueObject>(Obj));
	}
	Root->SetArrayField(TEXT("npcs"), NpcValues);
	Root->SetField(TEXT("authoredNpcs"), SagaJsonNames(AuthoredNpcs));
	TArray<TSharedPtr<FJsonValue>> FactionValues;
	for (const FSimFactionDef& Faction : Story.Factions)
	{
		const TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("id"), Faction.Id.ToString());
		Obj->SetStringField(TEXT("name"), Faction.Name);
		Obj->SetField(TEXT("members"), SagaJsonNames(Faction.MemberNpcs));
		Obj->SetField(TEXT("rivals"), SagaJsonNames(Faction.Rivals));
		Obj->SetNumberField(TEXT("start"), Faction.Start);
		FactionValues.Add(MakeShared<FJsonValueObject>(Obj));
	}
	Root->SetArrayField(TEXT("factions"), FactionValues);
	TArray<TSharedPtr<FJsonValue>> ClockValues;
	for (const FSimClockDef& Clock : Story.Clocks)
	{
		const TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("id"), Clock.Id.ToString());
		Obj->SetStringField(TEXT("name"), Clock.Name);
		Obj->SetStringField(TEXT("faction"), Clock.Faction.ToString());
		Obj->SetNumberField(TEXT("segments"), Clock.Segments);
		Obj->SetBoolField(TEXT("primary"), Clock.bPrimary);
		Obj->SetBoolField(TEXT("doomEndsCampaign"), Clock.bDoomEndsCampaign);
		TArray<TSharedPtr<FJsonValue>> Portents;
		for (const FSimPortentDef& Portent : Clock.Portents)
		{
			Portents.Add(MakeShared<FJsonValueString>(FString::Printf(TEXT("%d: %s"), Portent.At, *Portent.Text)));
		}
		Obj->SetArrayField(TEXT("portents"), Portents);
		Obj->SetStringField(TEXT("doom"), Clock.DoomText);
		ClockValues.Add(MakeShared<FJsonValueObject>(Obj));
	}
	Root->SetArrayField(TEXT("clocks"), ClockValues);
	TArray<TSharedPtr<FJsonValue>> QuestValues;
	for (const FSimQuestDef& Quest : Story.Quests)
	{
		const TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("id"), Quest.Id.ToString());
		Obj->SetStringField(TEXT("title"), Quest.Title);
		Obj->SetStringField(TEXT("summary"), Quest.Summary);
		Obj->SetStringField(TEXT("kind"), SimStory::ToString(Quest.Kind));
		Obj->SetStringField(TEXT("rank"), SimStory::ToString(Quest.Rank));
		TArray<TSharedPtr<FJsonValue>> Outcomes;
		for (const FSimQuestOutcome& Outcome : Quest.Outcomes)
		{
			Outcomes.Add(MakeShared<FJsonValueString>(Outcome.Id.ToString()));
		}
		Obj->SetArrayField(TEXT("outcomes"), Outcomes);
		QuestValues.Add(MakeShared<FJsonValueObject>(Obj));
	}
	Root->SetArrayField(TEXT("quests"), QuestValues);
	Root->SetStringField(TEXT("fingerprint"), FString::Printf(TEXT("%08x"), Fingerprint));
	FString Out;
	const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&Out);
	FJsonSerializer::Serialize(Root, Writer);
	return Out;
}

void FSimSagaLedger::Add(const FSimSagaBible& Bible)
{
	FSimSagaLedgerEntry& Entry = Entries.AddDefaulted_GetRef();
	Entry.Seed = Bible.Seed;
	Entry.Spine = Bible.Spine;
	for (const FSimSagaPick& Pick : Bible.Picks)
	{
		Entry.Tropes.Add(Pick.Trope);
		if (Pick.bPrimary)
		{
			Entry.Primary = Pick.Trope;
			Entry.Villain = Pick.VillainArchetype;
		}
		if (!Pick.Subversion.IsNone())
		{
			Entry.Twists.Add(Pick.Subversion);
		}
	}
	while (Entries.Num() > Keep)
	{
		Entries.RemoveAt(0);
	}
}

double FSimSagaLedger::TropeFactor(FName Trope) const
{
	double Factor = 1.0;
	for (int32 Age = 1; Age <= Entries.Num(); ++Age)
	{
		if (Entries[Entries.Num() - Age].Tropes.Contains(Trope))
		{
			Factor *= 1.0 - FMath::Pow(Decay, static_cast<double>(Age));
		}
	}
	return Factor;
}

bool FSimSagaLedger::PrimaryCooling(FName Trope) const
{
	for (int32 Age = 1; Age <= FMath::Min(PrimaryCooldown, Entries.Num()); ++Age)
	{
		if (Entries[Entries.Num() - Age].Primary == Trope)
		{
			return true;
		}
	}
	return false;
}

bool FSimSagaLedger::TwistCooling(FName Twist) const
{
	for (int32 Age = 1; Age <= FMath::Min(TwistCooldown, Entries.Num()); ++Age)
	{
		if (Entries[Entries.Num() - Age].Twists.Contains(Twist))
		{
			return true;
		}
	}
	return false;
}

FString FSimSagaLedger::ToJson() const
{
	if (Entries.Num() == 0)
	{
		return FString();
	}
	TArray<TSharedPtr<FJsonValue>> Array;
	const auto Names = [](const TArray<FName>& In)
	{
		TArray<TSharedPtr<FJsonValue>> Out;
		for (const FName Each : In)
		{
			Out.Add(MakeShared<FJsonValueString>(Each.ToString()));
		}
		return Out;
	};
	for (const FSimSagaLedgerEntry& Entry : Entries)
	{
		const TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetStringField(TEXT("seed"), FString::Printf(TEXT("%llu"), static_cast<unsigned long long>(Entry.Seed)));
		Obj->SetStringField(TEXT("spine"), Entry.Spine.ToString());
		Obj->SetStringField(TEXT("primary"), Entry.Primary.ToString());
		Obj->SetStringField(TEXT("villain"), Entry.Villain.ToString());
		Obj->SetArrayField(TEXT("tropes"), Names(Entry.Tropes));
		Obj->SetArrayField(TEXT("twists"), Names(Entry.Twists));
		Array.Add(MakeShared<FJsonValueObject>(Obj));
	}
	FString Out;
	const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Out);
	FJsonSerializer::Serialize(Array, Writer);
	return Out;
}

bool FSimSagaLedger::FromJson(const FString& Json, FSimSagaLedger& Out)
{
	Out = FSimSagaLedger();
	if (Json.IsEmpty())
	{
		return true;
	}
	TArray<TSharedPtr<FJsonValue>> Array;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
	if (!FJsonSerializer::Deserialize(Reader, Array))
	{
		return false;
	}
	const auto Name = [](const FJsonObject& Obj, const TCHAR* Field)
	{
		const FString Text = Obj.GetStringField(Field);
		return Text.IsEmpty() || Text == TEXT("None") ? NAME_None : FName(*Text);
	};
	for (const TSharedPtr<FJsonValue>& Value : Array)
	{
		const TSharedPtr<FJsonObject>* Obj = nullptr;
		if (!Value.IsValid() || !Value->TryGetObject(Obj) || !Obj)
		{
			return false;
		}
		FSimSagaLedgerEntry& Entry = Out.Entries.AddDefaulted_GetRef();
		// The seed as decimal text (a JSON number can't hold every uint64).
		for (const TCHAR Digit : (*Obj)->GetStringField(TEXT("seed")))
		{
			if (Digit >= TEXT('0') && Digit <= TEXT('9'))
			{
				Entry.Seed = Entry.Seed * 10 + static_cast<uint64>(Digit - TEXT('0'));
			}
		}
		Entry.Spine = Name(**Obj, TEXT("spine"));
		Entry.Primary = Name(**Obj, TEXT("primary"));
		Entry.Villain = Name(**Obj, TEXT("villain"));
		const TArray<TSharedPtr<FJsonValue>>* List = nullptr;
		if ((*Obj)->TryGetArrayField(TEXT("tropes"), List))
		{
			for (const TSharedPtr<FJsonValue>& Each : *List)
			{
				Entry.Tropes.Add(FName(*Each->AsString()));
			}
		}
		if ((*Obj)->TryGetArrayField(TEXT("twists"), List))
		{
			for (const TSharedPtr<FJsonValue>& Each : *List)
			{
				Entry.Twists.Add(FName(*Each->AsString()));
			}
		}
	}
	return true;
}
