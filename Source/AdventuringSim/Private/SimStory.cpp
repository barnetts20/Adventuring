// Adventuring - headless rules core.

#include "SimStory.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SimFightRunner.h"
#include "SimFormulas.h"
#include "SimNpc.h"
#include "SimState.h"
#include "SimWorld.h"
#include "SimWorldCampaign.h"

namespace
{
	using FStoryJsonArray = TArray<TSharedPtr<FJsonValue>>;

	const TCHAR* const QuestKindNames[] = { TEXT("campaign"), TEXT("faction"), TEXT("personal"), TEXT("side") };
	static_assert(UE_ARRAY_COUNT(QuestKindNames) == static_cast<int32>(ESimQuestKind::Count), "a name per quest kind");
	const TCHAR* const QuestRankNames[] = { TEXT("troublesome"), TEXT("dangerous"), TEXT("formidable"), TEXT("extreme"), TEXT("epic") };
	static_assert(UE_ARRAY_COUNT(QuestRankNames) == static_cast<int32>(ESimQuestRank::Count), "a name per quest rank");
	const TCHAR* const QuestStatusNames[] = { TEXT("none"), TEXT("offered"), TEXT("active"), TEXT("done"), TEXT("failed"), TEXT("abandoned") };
	static_assert(UE_ARRAY_COUNT(QuestStatusNames) == static_cast<int32>(ESimQuestStatus::Count), "a name per quest status");
	const TCHAR* const ObjectiveNames[] = { TEXT("flag"), TEXT("talk"), TEXT("reach"), TEXT("clear"), TEXT("win"), TEXT("defeat"), TEXT("learn"), TEXT("coin") };
	static_assert(UE_ARRAY_COUNT(ObjectiveNames) == static_cast<int32>(ESimObjectiveKind::Count), "a name per objective kind");
	const TCHAR* const EventNames[] = { TEXT("quest offered"), TEXT("quest started"), TEXT("quest step"), TEXT("quest ended"), TEXT("quest failed"),
		TEXT("clue found"), TEXT("NPC met"), TEXT("attitude band"), TEXT("zone entered"), TEXT("secret found"), TEXT("dungeon cleared"), TEXT("fight won"),
		TEXT("fight lost"), TEXT("fight fled"), TEXT("hero downed"), TEXT("hero near death"), TEXT("boss defeated"), TEXT("NPC defeated"),
		TEXT("check failed badly"), TEXT("long rest"), TEXT("reward gained"), TEXT("clock advanced"), TEXT("clock revealed"), TEXT("portent"),
		TEXT("doom"), TEXT("reputation band"), TEXT("hook advanced"), TEXT("epilogue"), TEXT("campaign continued") };
	static_assert(UE_ARRAY_COUNT(EventNames) == static_cast<int32>(ESimStoryEventType::Count), "a name per story event");
	const TCHAR* const WorldChangeNames[] = { TEXT("danger"), TEXT("attitude"), TEXT("closeService"), TEXT("prices"), TEXT("flag") };
	static_assert(UE_ARRAY_COUNT(WorldChangeNames) == static_cast<int32>(ESimWorldChangeKind::Count), "a name per world change");

	struct FStoryRepBand
	{
		const TCHAR* Name;
		int32 Min;
	};
	/** Lowest first. */
	const FStoryRepBand RepBands[] = { { TEXT("hated"), -100 }, { TEXT("disliked"), -59 }, { TEXT("neutral"), -19 }, { TEXT("liked"), 20 }, { TEXT("honoured"), 60 } };

	template <typename EnumType, int32 N>
	bool StoryEnumFrom(const TCHAR* const (&Names)[N], const FString& Text, EnumType& Out)
	{
		for (int32 Index = 0; Index < N; ++Index)
		{
			if (Text.Equals(Names[Index], ESearchCase::IgnoreCase))
			{
				Out = static_cast<EnumType>(Index);
				return true;
			}
		}
		return false;
	}

	FString StoryString(const FJsonObject& Obj, const TCHAR* Field)
	{
		FString Out;
		Obj.TryGetStringField(Field, Out);
		return Out;
	}

	FName StoryName(const FJsonObject& Obj, const TCHAR* Field)
	{
		const FString Text = StoryString(Obj, Field);
		return Text.IsEmpty() ? NAME_None : FName(*Text);
	}

	TArray<FName> StoryNames(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FName> Out;
		const FStoryJsonArray* Values = nullptr;
		if (Obj.TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				FString Text;
				if (Value.IsValid() && Value->TryGetString(Text) && !Text.IsEmpty())
				{
					Out.Add(FName(*Text));
				}
			}
		}
		return Out;
	}

	TSharedPtr<FJsonObject> StoryObject(const FJsonObject& Obj, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Out = nullptr;
		return Obj.TryGetObjectField(Field, Out) && Out ? *Out : TSharedPtr<FJsonObject>();
	}

	TSharedPtr<FJsonObject> StoryAsObject(const TSharedPtr<FJsonValue>& Value)
	{
		const TSharedPtr<FJsonObject>* Out = nullptr;
		return Value.IsValid() && Value->TryGetObject(Out) && Out ? *Out : TSharedPtr<FJsonObject>();
	}

	/** Calls Each for every object in an array field. */
	template <typename FnType>
	void StoryEach(const FJsonObject& Obj, const TCHAR* Field, FnType Each)
	{
		const FStoryJsonArray* Values = nullptr;
		if (Obj.TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				if (const TSharedPtr<FJsonObject> Item = StoryAsObject(Value))
				{
					Each(*Item);
				}
			}
		}
	}

	/** Roles: { "giver": { "npc": "captain_hollis" }, "place": { "zoneOf": "culprit" }, "town": { "zoneKinds": ["town"] } } */
	void StoryLoadRoles(const FJsonObject& Obj, const FString& Where, TArray<FSimQuestRole>& OutRoles, TArray<FString>& OutErrors)
	{
		const TSharedPtr<FJsonObject> Roles = StoryObject(Obj, TEXT("roles"));
		if (!Roles.IsValid())
		{
			return;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Roles->Values)
		{
			const TSharedPtr<FJsonObject> RoleObj = StoryAsObject(Pair.Value);
			FSimQuestRole& Role = OutRoles.AddDefaulted_GetRef();
			Role.Id = FName(*Pair.Key);
			if (!RoleObj.IsValid())
			{
				OutErrors.Add(FString::Printf(TEXT("%s: role '%s' needs an object"), *Where, *Pair.Key));
				continue;
			}
			Role.Npc = StoryName(*RoleObj, TEXT("npc"));
			Role.ZoneOf = StoryName(*RoleObj, TEXT("zoneOf"));
			Role.ZoneKinds = StoryNames(*RoleObj, TEXT("zoneKinds"));
			Role.Kind = Role.Npc.IsNone() ? ESimRoleKind::Zone : ESimRoleKind::Npc;
			const int32 Ways = (Role.Npc.IsNone() ? 0 : 1) + (Role.ZoneOf.IsNone() ? 0 : 1) + (Role.ZoneKinds.Num() > 0 ? 1 : 0);
			if (RoleObj->HasField(TEXT("archetype")))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: role '%s': archetype roles come with the generator (story step 4)"), *Where, *Pair.Key));
			}
			else if (Ways != 1)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: role '%s' needs exactly one of npc, zoneOf, zoneKinds"), *Where, *Pair.Key));
			}
		}
	}

	/** { "faction": number, ... } */
	TMap<FName, int32> StoryIntMap(const FJsonObject& Obj, const TCHAR* Field)
	{
		TMap<FName, int32> Out;
		if (const TSharedPtr<FJsonObject> Map = StoryObject(Obj, Field))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Map->Values)
			{
				int32 Value = 0;
				if (Pair.Value.IsValid() && Pair.Value->TryGetNumber(Value))
				{
					Out.Add(FName(*Pair.Key), Value);
				}
			}
		}
		return Out;
	}

	/** World changes: [{ "danger": 1, "role": "place" }, { "closeService": "room", "role": "place" }, { "flag": "x" }] */
	TArray<FSimWorldChange> StoryLoadChanges(const FJsonObject& Obj, const TCHAR* Field, const FString& Where, TArray<FString>& OutErrors)
	{
		TArray<FSimWorldChange> Out;
		StoryEach(Obj, Field, [&](const FJsonObject& ChangeObj)
		{
			FSimWorldChange Change;
			int32 Kinds = 0;
			for (int32 Index = 0; Index < static_cast<int32>(ESimWorldChangeKind::Count); ++Index)
			{
				if (ChangeObj.HasField(WorldChangeNames[Index]))
				{
					Change.Kind = static_cast<ESimWorldChangeKind>(Index);
					++Kinds;
				}
			}
			if (Kinds != 1)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a world change needs exactly one of danger, attitude, closeService, prices, flag"), *Where));
				return;
			}
			const TCHAR* Key = WorldChangeNames[static_cast<int32>(Change.Kind)];
			Change.Role = StoryName(ChangeObj, TEXT("role"));
			const bool bNamed = Change.Kind == ESimWorldChangeKind::CloseService || Change.Kind == ESimWorldChangeKind::Flag;
			if (bNamed ? (Change.Name = StoryName(ChangeObj, Key)).IsNone() : !ChangeObj.TryGetNumberField(Key, Change.Amount))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: '%s' takes %s"), *Where, Key, bNamed ? TEXT("a name") : TEXT("a number")));
				return;
			}
			if (Change.Kind != ESimWorldChangeKind::Flag && Change.Role.IsNone())
			{
				OutErrors.Add(FString::Printf(TEXT("%s: '%s' needs a 'role'"), *Where, Key));
				return;
			}
			Out.Add(Change);
		});
		return Out;
	}

	bool StoryLoadQuest(const FJsonObject& Obj, FSimQuestDef& Quest, TArray<FString>& OutErrors)
	{
		Quest.Id = StoryName(Obj, TEXT("id"));
		if (Quest.Id.IsNone())
		{
			OutErrors.Add(TEXT("quests.json: a quest needs an 'id'"));
			return false;
		}
		const FString Where = FString::Printf(TEXT("quests.json: quest '%s'"), *Quest.Id.ToString());
		Quest.Title = StoryString(Obj, TEXT("title"));
		Quest.Summary = StoryString(Obj, TEXT("summary"));
		const FString Kind = StoryString(Obj, TEXT("kind"));
		if (!Kind.IsEmpty() && !StoryEnumFrom(QuestKindNames, Kind, Quest.Kind))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown kind '%s'"), *Where, *Kind));
		}
		const FString Rank = StoryString(Obj, TEXT("rank"));
		if (!Rank.IsEmpty() && !StoryEnumFrom(QuestRankNames, Rank, Quest.Rank))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown rank '%s'"), *Where, *Rank));
		}
		Obj.TryGetBoolField(TEXT("generated"), Quest.bGenerated);

		StoryLoadRoles(Obj, Where, Quest.Roles, OutErrors);

		StoryEach(Obj, TEXT("steps"), [&](const FJsonObject& StepObj)
		{
			FSimQuestStep& Step = Quest.Steps.AddDefaulted_GetRef();
			Step.Id = StoryName(StepObj, TEXT("id"));
			Step.Text = StoryString(StepObj, TEXT("text"));
			Step.bAny = StoryString(StepObj, TEXT("mode")).Equals(TEXT("any"), ESearchCase::IgnoreCase);
			Step.Next = StoryName(StepObj, TEXT("next"));
			Step.Flags = StoryNames(StepObj, TEXT("flags"));
			const FString StepWhere = FString::Printf(TEXT("%s, step '%s'"), *Where, *Step.Id.ToString());
			// Objectives: { "learn": "priest_behind_it", "count": 2, "text": "..." } — one kind key each.
			StoryEach(StepObj, TEXT("objectives"), [&](const FJsonObject& GoalObj)
			{
				FSimQuestObjective Goal;
				int32 Kinds = 0;
				for (int32 Index = 0; Index < static_cast<int32>(ESimObjectiveKind::Count); ++Index)
				{
					if (GoalObj.HasField(ObjectiveNames[Index]))
					{
						Goal.Kind = static_cast<ESimObjectiveKind>(Index);
						++Kinds;
					}
				}
				if (Kinds != 1)
				{
					OutErrors.Add(FString::Printf(TEXT("%s: an objective needs exactly one of flag, talk, reach, clear, win, defeat, learn, coin"), *StepWhere));
					return;
				}
				const TCHAR* Key = ObjectiveNames[static_cast<int32>(Goal.Kind)];
				if (Goal.Kind == ESimObjectiveKind::Coin)
				{
					GoalObj.TryGetNumberField(Key, Goal.Count);
				}
				else
				{
					Goal.Target = StoryName(GoalObj, Key);
					GoalObj.TryGetNumberField(TEXT("count"), Goal.Count);
				}
				Goal.Text = StoryString(GoalObj, TEXT("text"));
				if ((Goal.Kind != ESimObjectiveKind::Coin && Goal.Target.IsNone()) || Goal.Count < 1)
				{
					OutErrors.Add(FString::Printf(TEXT("%s: objective '%s' needs a target and a count of 1 or more"), *StepWhere, Key));
					return;
				}
				Step.Objectives.Add(Goal);
			});
		});

		StoryEach(Obj, TEXT("conclusions"), [&](const FJsonObject& ConclusionObj)
		{
			FSimQuestConclusion& Conclusion = Quest.Conclusions.AddDefaulted_GetRef();
			Conclusion.Id = StoryName(ConclusionObj, TEXT("id"));
			Conclusion.Text = StoryString(ConclusionObj, TEXT("text"));
			StoryEach(ConclusionObj, TEXT("clues"), [&](const FJsonObject& ClueObj)
			{
				FSimQuestClue& Clue = Conclusion.Clues.AddDefaulted_GetRef();
				Clue.Id = StoryName(ClueObj, TEXT("id"));
				Clue.Text = StoryString(ClueObj, TEXT("text"));
				Clue.Conclusion = Conclusion.Id;
				if (const TSharedPtr<FJsonObject> Search = StoryObject(ClueObj, TEXT("search")))
				{
					Clue.SearchRole = StoryName(*Search, TEXT("role"));
					Clue.SearchAt = StoryName(*Search, TEXT("at"));
				}
				Clue.RumorRole = StoryName(ClueObj, TEXT("rumor"));
				Clue.Flag = StoryName(ClueObj, TEXT("flag"));
			});
		});

		StoryEach(Obj, TEXT("outcomes"), [&](const FJsonObject& OutcomeObj)
		{
			FSimQuestOutcome& Outcome = Quest.Outcomes.AddDefaulted_GetRef();
			Outcome.Id = StoryName(OutcomeObj, TEXT("id"));
			Outcome.Text = StoryString(OutcomeObj, TEXT("text"));
			OutcomeObj.TryGetBoolField(TEXT("failed"), Outcome.bFailed);
			Outcome.Flags = StoryNames(OutcomeObj, TEXT("flags"));
			Outcome.Clocks = StoryIntMap(OutcomeObj, TEXT("clocks"));
			Outcome.Reputation = StoryIntMap(OutcomeObj, TEXT("reputation"));
			if (const TSharedPtr<FJsonObject> Reward = StoryObject(OutcomeObj, TEXT("reward")))
			{
				SimStory::ParseReward(*Reward, FString::Printf(TEXT("%s, outcome '%s'"), *Where, *Outcome.Id.ToString()), Outcome.Reward, OutErrors);
			}
		});

		if (const TSharedPtr<FJsonObject> Deadline = StoryObject(Obj, TEXT("deadline")))
		{
			Deadline->TryGetNumberField(TEXT("days"), Quest.DeadlineDays);
			Quest.DeadlineOutcome = StoryName(*Deadline, TEXT("outcome"));
		}
		return true;
	}

	/** Every effect in the dialogue trees and verbs, with where it is. */
	template <typename FnType>
	void StoryEachEffect(const FSimNpcRules& NpcRules, FnType Each)
	{
		for (const FSimNpcVerbDef& Verb : NpcRules.Verbs)
		{
			const FString Where = FString::Printf(TEXT("interactions.json: verb '%s'"), *Verb.Id.ToString());
			for (const FSimNpcEffect& Effect : Verb.Success) { Each(Effect, Where); }
			for (const FSimNpcEffect& Effect : Verb.Failure) { Each(Effect, Where); }
		}
		for (const FSimDialogueTree& Tree : NpcRules.Trees)
		{
			for (const FSimDialogueNode& Node : Tree.Nodes)
			{
				const FString Where = FString::Printf(TEXT("dialogue.json: %s.%s"), *Tree.Id.ToString(), *Node.Id.ToString());
				for (const FSimDialogueOption& Option : Node.Options)
				{
					for (const FSimNpcEffect& Effect : Option.Effects) { Each(Effect, Where); }
					for (const FSimNpcEffect& Effect : Option.Success) { Each(Effect, Where); }
					for (const FSimNpcEffect& Effect : Option.Failure) { Each(Effect, Where); }
				}
			}
		}
	}
}

// ---- Rewards ----

FString FSimRewardSpec::Describe() const
{
	TArray<FString> Parts;
	// FName keeps the casing it was first made with anywhere ("Uncommon" from the card data): always say bands in lower case.
	const FString BandText = Band.ToString().ToLower();
	if (Coin != 0)
	{
		Parts.Add(FString::Printf(TEXT("%d silver"), Coin));
	}
	if (Pick > 0)
	{
		Parts.Add(FString::Printf(TEXT("a pick of %d %s cards"), Pick, *BandText));
	}
	if (Packs > 0)
	{
		Parts.Add(Packs == 1 ? FString::Printf(TEXT("a %s pack"), *BandText) : FString::Printf(TEXT("%d %s packs"), Packs, *BandText));
	}
	if (!Card.IsNone())
	{
		Parts.Add(FString::Printf(TEXT("the card %s"), *Card.ToString()));
	}
	if (!Gear.IsNone())
	{
		Parts.Add(Gear.ToString());
	}
	if (bRank)
	{
		Parts.Add(TEXT("the job's due"));
	}
	return Parts.Num() > 0 ? FString::Join(Parts, TEXT(", ")) : FString(TEXT("nothing"));
}

// ---- Definitions ----

const FSimQuestRole* FSimQuestDef::FindRole(FName RoleId) const
{
	return Roles.FindByPredicate([RoleId](const FSimQuestRole& Role) { return Role.Id == RoleId; });
}

const FSimQuestStep* FSimQuestDef::FindStep(FName StepId) const
{
	return Steps.FindByPredicate([StepId](const FSimQuestStep& Step) { return Step.Id == StepId; });
}

const FSimQuestOutcome* FSimQuestDef::FindOutcome(FName OutcomeId) const
{
	return Outcomes.FindByPredicate([OutcomeId](const FSimQuestOutcome& Outcome) { return Outcome.Id == OutcomeId; });
}

const FSimQuestConclusion* FSimQuestDef::FindConclusion(FName ConclusionId) const
{
	return Conclusions.FindByPredicate([ConclusionId](const FSimQuestConclusion& Conclusion) { return Conclusion.Id == ConclusionId; });
}

const FSimQuestClue* FSimQuestDef::FindClue(FName ClueId) const
{
	for (const FSimQuestConclusion& Conclusion : Conclusions)
	{
		if (const FSimQuestClue* Clue = Conclusion.Clues.FindByPredicate([ClueId](const FSimQuestClue& Each) { return Each.Id == ClueId; }))
		{
			return Clue;
		}
	}
	return nullptr;
}

const FSimQuestDef* FSimStoryRules::FindQuest(FName Id) const
{
	return Quests.FindByPredicate([Id](const FSimQuestDef& Quest) { return Quest.Id == Id; });
}

const FSimQuestDef* FSimStoryRules::QuestOfClue(FName ClueId) const
{
	return Quests.FindByPredicate([ClueId](const FSimQuestDef& Quest) { return Quest.FindClue(ClueId) != nullptr; });
}

const FSimQuestClue* FSimStoryRules::FindClue(FName ClueId) const
{
	const FSimQuestDef* Quest = QuestOfClue(ClueId);
	return Quest ? Quest->FindClue(ClueId) : nullptr;
}

bool FSimStoryRules::LoadFromString(const FString& QuestsJson, FSimStoryRules& Out, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(QuestsJson);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		OutErrors.Add(TEXT("quests.json: not valid JSON"));
		return false;
	}
	const FStoryJsonArray* Quests = nullptr;
	if (!Root->TryGetArrayField(TEXT("quests"), Quests))
	{
		OutErrors.Add(TEXT("quests.json: needs 'quests'"));
		return false;
	}
	for (const TSharedPtr<FJsonValue>& Value : *Quests)
	{
		const TSharedPtr<FJsonObject> Obj = StoryAsObject(Value);
		FSimQuestDef Quest;
		if (Obj.IsValid() && StoryLoadQuest(*Obj, Quest, OutErrors))
		{
			if (Out.FindQuest(Quest.Id))
			{
				OutErrors.Add(FString::Printf(TEXT("quests.json: quest '%s' twice"), *Quest.Id.ToString()));
				continue;
			}
			Out.Quests.Add(Quest);
		}
	}
	return OutErrors.Num() == StartErrors;
}

bool FSimStoryRules::LoadFromDirectory(const FString& Directory, FSimStoryRules& Out, TArray<FString>& OutErrors)
{
	FString Text;
	const FString Path = FPaths::Combine(Directory, TEXT("quests.json"));
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		OutErrors.Add(FString::Printf(TEXT("Couldn't read %s"), *Path));
		return false;
	}
	// Factions and clocks are optional files.
	FString Factions;
	FString Clocks;
	FFileHelper::LoadFileToString(Factions, *FPaths::Combine(Directory, TEXT("factions.json")));
	FFileHelper::LoadFileToString(Clocks, *FPaths::Combine(Directory, TEXT("clocks.json")));
	const bool bQuests = LoadFromString(Text, Out, OutErrors);
	return LoadFrontsFromStrings(Factions, Clocks, Out, OutErrors) && bQuests;
}

bool FSimStoryRules::LoadFrontsFromStrings(const FString& FactionsJson, const FString& ClocksJson, FSimStoryRules& Out, TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	const auto Parse = [&OutErrors](const FString& Json, const TCHAR* File, const TCHAR* Field, const FStoryJsonArray*& OutArray, TSharedPtr<FJsonObject>& OutRoot)
	{
		OutArray = nullptr;
		if (Json.TrimStartAndEnd().IsEmpty())
		{
			return false;
		}
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		if (!FJsonSerializer::Deserialize(Reader, OutRoot) || !OutRoot.IsValid() || !OutRoot->TryGetArrayField(Field, OutArray))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: not valid JSON, or no '%s'"), File, Field));
			return false;
		}
		return true;
	};
	TSharedPtr<FJsonObject> FactionRoot;
	const FStoryJsonArray* Factions = nullptr;
	if (Parse(FactionsJson, TEXT("factions.json"), TEXT("factions"), Factions, FactionRoot))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Factions)
		{
			const TSharedPtr<FJsonObject> Obj = StoryAsObject(Value);
			if (!Obj.IsValid())
			{
				continue;
			}
			FSimFactionDef Def;
			Def.Id = StoryName(*Obj, TEXT("id"));
			Def.Name = StoryString(*Obj, TEXT("name"));
			if (const TSharedPtr<FJsonObject> Members = StoryObject(*Obj, TEXT("members")))
			{
				Def.MemberNpcs = StoryNames(*Members, TEXT("npcs"));
				Def.MemberTags = StoryNames(*Members, TEXT("tags"));
			}
			Def.Rivals = StoryNames(*Obj, TEXT("rivals"));
			Obj->TryGetNumberField(TEXT("start"), Def.Start);
			if (Def.Id.IsNone() || Out.FindFaction(Def.Id))
			{
				OutErrors.Add(FString::Printf(TEXT("factions.json: a faction needs an id of its own ('%s')"), *Def.Id.ToString()));
				continue;
			}
			Out.Factions.Add(Def);
		}
	}
	TSharedPtr<FJsonObject> ClockRoot;
	const FStoryJsonArray* Clocks = nullptr;
	if (Parse(ClocksJson, TEXT("clocks.json"), TEXT("clocks"), Clocks, ClockRoot))
	{
		for (const TSharedPtr<FJsonValue>& Value : *Clocks)
		{
			const TSharedPtr<FJsonObject> Obj = StoryAsObject(Value);
			if (!Obj.IsValid())
			{
				continue;
			}
			FSimClockDef Def;
			Def.Id = StoryName(*Obj, TEXT("id"));
			const FString Where = FString::Printf(TEXT("clocks.json: clock '%s'"), *Def.Id.ToString());
			Def.Name = StoryString(*Obj, TEXT("name"));
			Def.Faction = StoryName(*Obj, TEXT("faction"));
			Obj->TryGetNumberField(TEXT("segments"), Def.Segments);
			Obj->TryGetBoolField(TEXT("primary"), Def.bPrimary);
			Obj->TryGetBoolField(TEXT("startRevealed"), Def.bStartRevealed);
			StoryLoadRoles(*Obj, Where, Def.Roles, OutErrors);
			if (const TSharedPtr<FJsonObject> Tick = StoryObject(*Obj, TEXT("tick")))
			{
				Tick->TryGetNumberField(TEXT("everyRests"), Def.TickEveryRests);
				Tick->TryGetNumberField(TEXT("onFlee"), Def.TickOnFlee);
				Tick->TryGetNumberField(TEXT("dailyPercent"), Def.DailyPercent);
			}
			StoryEach(*Obj, TEXT("portents"), [&](const FJsonObject& PortentObj)
			{
				FSimPortentDef& Portent = Def.Portents.AddDefaulted_GetRef();
				PortentObj.TryGetNumberField(TEXT("at"), Portent.At);
				Portent.Text = StoryString(PortentObj, TEXT("text"));
				Portent.Changes = StoryLoadChanges(PortentObj, TEXT("changes"), Where, OutErrors);
			});
			if (const TSharedPtr<FJsonObject> Doom = StoryObject(*Obj, TEXT("doom")))
			{
				Def.DoomText = StoryString(*Doom, TEXT("text"));
				Def.DoomChanges = StoryLoadChanges(*Doom, TEXT("changes"), Where, OutErrors);
				Doom->TryGetBoolField(TEXT("endsCampaign"), Def.bDoomEndsCampaign);
			}
			Def.EpilogueText = StoryString(*Obj, TEXT("epilogue"));
			if (const TSharedPtr<FJsonObject> Reveal = StoryObject(*Obj, TEXT("revealedBy")))
			{
				Def.RevealClues = StoryNames(*Reveal, TEXT("clues"));
				Def.RevealFlags = StoryNames(*Reveal, TEXT("flags"));
				Def.RevealRumorRole = StoryName(*Reveal, TEXT("rumor"));
				Def.RevealScoutRole = StoryName(*Reveal, TEXT("scout"));
			}
			if (Def.Id.IsNone() || Out.FindClock(Def.Id))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a clock needs an id of its own"), *Where));
				continue;
			}
			Out.Clocks.Add(Def);
		}
	}
	return OutErrors.Num() == StartErrors;
}

const FSimFactionDef* FSimStoryRules::FindFaction(FName Id) const
{
	return Factions.FindByPredicate([Id](const FSimFactionDef& Def) { return Def.Id == Id; });
}

const FSimClockDef* FSimStoryRules::FindClock(FName Id) const
{
	return Clocks.FindByPredicate([Id](const FSimClockDef& Def) { return Def.Id == Id; });
}

bool FSimStoryRules::Validate(const FSimNpcRules& NpcRules, const FSimWorldRules& WorldRules, TArray<FString>& OutErrors, TArray<FString>& OutWarnings) const
{
	const int32 StartErrors = OutErrors.Num();

	// Clues the dialogue and verbs give, for the carrier check.
	TSet<FName> GivenClues;
	StoryEachEffect(NpcRules, [&GivenClues](const FSimNpcEffect& Effect, const FString&)
	{
		if (Effect.Kind == ESimNpcEffectKind::Clue)
		{
			GivenClues.Add(Effect.Name);
		}
	});

	TSet<FName> ClueIds;
	for (const FSimQuestDef& Quest : Quests)
	{
		const FString Where = FString::Printf(TEXT("quests.json: quest '%s'"), *Quest.Id.ToString());
		if (Quest.Title.IsEmpty())
		{
			OutErrors.Add(FString::Printf(TEXT("%s: needs a title"), *Where));
		}
		if (Quest.Steps.Num() == 0)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: needs at least one step"), *Where));
		}
		if (Quest.Outcomes.Num() == 0)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: needs at least one outcome"), *Where));
		}
		for (const FSimQuestRole& Role : Quest.Roles)
		{
			if (Role.Kind == ESimRoleKind::Npc && !NpcRules.Named.ContainsByPredicate([&Role](const FSimNamedNpcDef& Def) { return Def.Id == Role.Npc; }))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: role '%s' names unknown NPC '%s'"), *Where, *Role.Id.ToString(), *Role.Npc.ToString()));
			}
			if (!Role.ZoneOf.IsNone() && (!Quest.FindRole(Role.ZoneOf) || Role.ZoneOf == Role.Id))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: role '%s' is the zone of unknown role '%s'"), *Where, *Role.Id.ToString(), *Role.ZoneOf.ToString()));
			}
			for (const FName Kind : Role.ZoneKinds)
			{
				if (!WorldRules.FindKind(Kind))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: role '%s': unknown zone kind '%s'"), *Where, *Role.Id.ToString(), *Kind.ToString()));
				}
			}
		}
		TSet<FName> StepIds;
		for (const FSimQuestStep& Step : Quest.Steps)
		{
			const FString StepWhere = FString::Printf(TEXT("%s, step '%s'"), *Where, *Step.Id.ToString());
			if (Step.Id.IsNone() || StepIds.Contains(Step.Id) || Quest.FindOutcome(Step.Id))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a step needs its own id (not another step's or an outcome's)"), *StepWhere));
			}
			StepIds.Add(Step.Id);
			if (!Step.Next.IsNone() && !Quest.FindStep(Step.Next) && !Quest.FindOutcome(Step.Next))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: next '%s' is neither a step nor an outcome"), *StepWhere, *Step.Next.ToString()));
			}
			if (!Step.Next.IsNone() && Step.Objectives.Num() == 0)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a step with a 'next' needs objectives"), *StepWhere));
			}
			for (const FSimQuestObjective& Goal : Step.Objectives)
			{
				switch (Goal.Kind)
				{
				case ESimObjectiveKind::Talk:
				case ESimObjectiveKind::Defeat:
				{
					const FSimQuestRole* Role = Quest.FindRole(Goal.Target);
					if (!Role || Role->Kind != ESimRoleKind::Npc)
					{
						OutErrors.Add(FString::Printf(TEXT("%s: '%s' needs an NPC role, not '%s'"), *StepWhere, SimStory::ToString(Goal.Kind), *Goal.Target.ToString()));
					}
					break;
				}
				case ESimObjectiveKind::Reach:
				case ESimObjectiveKind::Clear:
					if (!Quest.FindRole(Goal.Target))
					{
						OutErrors.Add(FString::Printf(TEXT("%s: '%s' names unknown role '%s'"), *StepWhere, SimStory::ToString(Goal.Kind), *Goal.Target.ToString()));
					}
					break;
				case ESimObjectiveKind::Learn:
				{
					const FSimQuestConclusion* Conclusion = Quest.FindConclusion(Goal.Target);
					if (!Conclusion)
					{
						OutErrors.Add(FString::Printf(TEXT("%s: 'learn' names unknown conclusion '%s'"), *StepWhere, *Goal.Target.ToString()));
						break;
					}
					if (Goal.Count > Conclusion->Clues.Num())
					{
						OutErrors.Add(FString::Printf(TEXT("%s: needs %d clues for '%s', which has only %d"), *StepWhere, Goal.Count, *Goal.Target.ToString(),
							Conclusion->Clues.Num()));
					}
					// The Three Clue Rule: whatever the party must work out has at least three ways to find it.
					if (Conclusion->Clues.Num() < 3)
					{
						const FString Line = FString::Printf(TEXT("%s: conclusion '%s' has %d clues; the Three Clue Rule wants 3 or more"), *StepWhere,
							*Goal.Target.ToString(), Conclusion->Clues.Num());
						(Quest.bGenerated ? OutErrors : OutWarnings).Add(Line);
					}
					break;
				}
				default:
					break;
				}
			}
		}
		for (const FSimQuestConclusion& Conclusion : Quest.Conclusions)
		{
			if (Conclusion.Id.IsNone() || Conclusion.Text.IsEmpty())
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a conclusion needs an id and text"), *Where));
			}
			for (const FSimQuestClue& Clue : Conclusion.Clues)
			{
				const FString ClueWhere = FString::Printf(TEXT("%s, clue '%s'"), *Where, *Clue.Id.ToString());
				if (Clue.Id.IsNone() || ClueIds.Contains(Clue.Id))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: a clue needs an id of its own (unique across quests)"), *ClueWhere));
				}
				ClueIds.Add(Clue.Id);
				if (Clue.Text.IsEmpty())
				{
					OutErrors.Add(FString::Printf(TEXT("%s: needs text"), *ClueWhere));
				}
				if (!Clue.SearchRole.IsNone())
				{
					const FSimQuestRole* Role = Quest.FindRole(Clue.SearchRole);
					if (!Role || (Role->Kind == ESimRoleKind::Zone && Clue.SearchAt.IsNone()))
					{
						OutErrors.Add(FString::Printf(TEXT("%s: a search needs an NPC role, or a zone role and 'at'"), *ClueWhere));
					}
				}
				if (!Clue.RumorRole.IsNone() && !Quest.FindRole(Clue.RumorRole))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: rumour from unknown role '%s'"), *ClueWhere, *Clue.RumorRole.ToString()));
				}
				if (Clue.SearchRole.IsNone() && Clue.RumorRole.IsNone() && Clue.Flag.IsNone() && !GivenClues.Contains(Clue.Id))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: nothing gives this clue (no search, rumour, flag, or clue effect)"), *ClueWhere));
				}
			}
		}
		for (const FSimQuestOutcome& Outcome : Quest.Outcomes)
		{
			if (Outcome.Id.IsNone() || Outcome.Text.IsEmpty())
			{
				OutErrors.Add(FString::Printf(TEXT("%s: an outcome needs an id and text"), *Where));
			}
		}
		if (Quest.DeadlineDays < 0 || (!Quest.DeadlineOutcome.IsNone() && !Quest.FindOutcome(Quest.DeadlineOutcome)))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: the deadline needs days of 0 or more and a real outcome"), *Where));
		}
	}

	// What the dialogue and verbs name has to exist.
	StoryEachEffect(NpcRules, [this, &OutErrors](const FSimNpcEffect& Effect, const FString& Where)
	{
		if (Effect.Kind == ESimNpcEffectKind::Clue && !FindClue(Effect.Name))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown clue '%s'"), *Where, *Effect.Name.ToString()));
		}
		if (Effect.Kind != ESimNpcEffectKind::Quest)
		{
			return;
		}
		const FSimQuestDef* Quest = FindQuest(Effect.Name);
		if (!Quest)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown quest '%s'"), *Where, *Effect.Name.ToString()));
			return;
		}
		const FString Do = Effect.Arg.ToString();
		if (Do.StartsWith(TEXT("step:")) && !Quest->FindStep(FName(*Do.Mid(5))))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: quest '%s' has no step '%s'"), *Where, *Quest->Id.ToString(), *Do.Mid(5)));
		}
		if (Do.StartsWith(TEXT("end:")) && !Quest->FindOutcome(FName(*Do.Mid(4))))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: quest '%s' has no outcome '%s'"), *Where, *Quest->Id.ToString(), *Do.Mid(4)));
		}
	});
	for (const FSimDialogueTree& Tree : NpcRules.Trees)
	{
		for (const FSimDialogueNode& Node : Tree.Nodes)
		{
			const FString Where = FString::Printf(TEXT("dialogue.json: %s.%s"), *Tree.Id.ToString(), *Node.Id.ToString());
			for (const FSimDialogueOption& Option : Node.Options)
			{
				for (const TPair<FName, ESimQuestStatus>& Pair : Option.Conditions.Quests)
				{
					if (!FindQuest(Pair.Key))
					{
						OutErrors.Add(FString::Printf(TEXT("%s: condition on unknown quest '%s'"), *Where, *Pair.Key.ToString()));
					}
				}
				for (const TPair<FName, FName>& Pair : Option.Conditions.Steps)
				{
					const FSimQuestDef* Quest = FindQuest(Pair.Key);
					if (!Quest || !Quest->FindStep(Pair.Value))
					{
						OutErrors.Add(FString::Printf(TEXT("%s: condition on unknown step '%s' of '%s'"), *Where, *Pair.Value.ToString(), *Pair.Key.ToString()));
					}
				}
				for (const TPair<FName, int32>& Pair : Option.Conditions.Clues)
				{
					const bool bKnown = Quests.ContainsByPredicate([&Pair](const FSimQuestDef& Quest) { return Quest.FindConclusion(Pair.Key) != nullptr; });
					if (!bKnown)
					{
						OutErrors.Add(FString::Printf(TEXT("%s: condition on unknown conclusion '%s'"), *Where, *Pair.Key.ToString()));
					}
				}
			}
		}
	}

	// Step 2: factions, clocks, and what quests, dialogue and verbs say about them.
	const auto CheckRoles = [&](const TArray<FSimQuestRole>& Roles, const FString& Where)
	{
		for (const FSimQuestRole& Role : Roles)
		{
			const auto RoleOf = [&Roles](FName Id) { return Roles.FindByPredicate([Id](const FSimQuestRole& Each) { return Each.Id == Id; }); };
			if (Role.Kind == ESimRoleKind::Npc && !NpcRules.Named.ContainsByPredicate([&Role](const FSimNamedNpcDef& Def) { return Def.Id == Role.Npc; }))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: role '%s' names unknown NPC '%s'"), *Where, *Role.Id.ToString(), *Role.Npc.ToString()));
			}
			if (!Role.ZoneOf.IsNone() && (!RoleOf(Role.ZoneOf) || Role.ZoneOf == Role.Id))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: role '%s' is the zone of unknown role '%s'"), *Where, *Role.Id.ToString(), *Role.ZoneOf.ToString()));
			}
			for (const FName Kind : Role.ZoneKinds)
			{
				if (!WorldRules.FindKind(Kind))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: role '%s': unknown zone kind '%s'"), *Where, *Role.Id.ToString(), *Kind.ToString()));
				}
			}
		}
	};
	for (const FSimFactionDef& Faction : Factions)
	{
		const FString Where = FString::Printf(TEXT("factions.json: faction '%s'"), *Faction.Id.ToString());
		if (Faction.Name.IsEmpty() || Faction.Start < -100 || Faction.Start > 100)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: needs a name and a start of -100 to 100"), *Where));
		}
		for (const FName Npc : Faction.MemberNpcs)
		{
			if (!NpcRules.Named.ContainsByPredicate([Npc](const FSimNamedNpcDef& Def) { return Def.Id == Npc; }))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown member NPC '%s'"), *Where, *Npc.ToString()));
			}
		}
		for (const FName Rival : Faction.Rivals)
		{
			if (!FindFaction(Rival) || Rival == Faction.Id)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown rival '%s'"), *Where, *Rival.ToString()));
			}
		}
	}
	int32 Primaries = 0;
	for (const FSimClockDef& Clock : Clocks)
	{
		const FString Where = FString::Printf(TEXT("clocks.json: clock '%s'"), *Clock.Id.ToString());
		Primaries += Clock.bPrimary ? 1 : 0;
		if (Clock.Name.IsEmpty() || Clock.Segments < 2 || Clock.Segments > 12)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: needs a name and 2 to 12 segments"), *Where));
		}
		if (!Clock.Faction.IsNone() && !FindFaction(Clock.Faction))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown faction '%s'"), *Where, *Clock.Faction.ToString()));
		}
		if (Clock.bDoomEndsCampaign && !Clock.bPrimary)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: only the primary clock's doom may end the campaign"), *Where));
		}
		if (Clock.DoomText.IsEmpty())
		{
			OutErrors.Add(FString::Printf(TEXT("%s: needs a doom"), *Where));
		}
		if (!Clock.EpilogueText.IsEmpty() && !Clock.bPrimary)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: only the primary clock has an epilogue (ending it fulfils the vow)"), *Where));
		}
		// A doom that ends the campaign comes after clear warning.
		if (Clock.bDoomEndsCampaign && Clock.Portents.Num() < 2)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: a doom that ends the campaign needs at least 2 portents before it"), *Where));
		}
		if (Clock.TickEveryRests < 0 || Clock.TickOnFlee < 0 || Clock.DailyPercent < 0 || Clock.DailyPercent > 100)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: ticks can't be negative (daily percent 0 to 100)"), *Where));
		}
		CheckRoles(Clock.Roles, Where);
		const auto CheckChanges = [&](const TArray<FSimWorldChange>& Changes)
		{
			for (const FSimWorldChange& Change : Changes)
			{
				if (!Change.Role.IsNone() && !Clock.Roles.ContainsByPredicate([&Change](const FSimQuestRole& Role) { return Role.Id == Change.Role; }))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: a change names unknown role '%s'"), *Where, *Change.Role.ToString()));
				}
			}
		};
		int32 LastAt = 0;
		for (const FSimPortentDef& Portent : Clock.Portents)
		{
			if (Portent.At <= LastAt || Portent.At >= Clock.Segments || Portent.Text.IsEmpty())
			{
				OutErrors.Add(FString::Printf(TEXT("%s: portents need text and rising segments below the doom's (%d)"), *Where, Clock.Segments));
			}
			LastAt = Portent.At;
			CheckChanges(Portent.Changes);
		}
		CheckChanges(Clock.DoomChanges);
		for (const FName Clue : Clock.RevealClues)
		{
			if (!FindClue(Clue))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: revealed by unknown clue '%s'"), *Where, *Clue.ToString()));
			}
		}
		for (const FName Role : { Clock.RevealRumorRole, Clock.RevealScoutRole })
		{
			if (!Role.IsNone() && !Clock.Roles.ContainsByPredicate([Role](const FSimQuestRole& Each) { return Each.Id == Role; }))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: revealed through unknown role '%s'"), *Where, *Role.ToString()));
			}
		}
	}
	if (Primaries > 1)
	{
		OutErrors.Add(TEXT("clocks.json: only one clock can be primary"));
	}
	for (const FSimQuestDef& Quest : Quests)
	{
		for (const FSimQuestOutcome& Outcome : Quest.Outcomes)
		{
			const FString Where = FString::Printf(TEXT("quests.json: quest '%s', outcome '%s'"), *Quest.Id.ToString(), *Outcome.Id.ToString());
			for (const TPair<FName, int32>& Pair : Outcome.Clocks)
			{
				if (!FindClock(Pair.Key))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: unknown clock '%s'"), *Where, *Pair.Key.ToString()));
				}
			}
			for (const TPair<FName, int32>& Pair : Outcome.Reputation)
			{
				if (!FindFaction(Pair.Key))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: unknown faction '%s'"), *Where, *Pair.Key.ToString()));
				}
			}
		}
	}
	StoryEachEffect(NpcRules, [this, &OutErrors](const FSimNpcEffect& Effect, const FString& Where)
	{
		if ((Effect.Kind == ESimNpcEffectKind::Clock || Effect.Kind == ESimNpcEffectKind::Reveal) && !FindClock(Effect.Name))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown clock '%s'"), *Where, *Effect.Name.ToString()));
		}
		if (Effect.Kind == ESimNpcEffectKind::Reputation && !FindFaction(Effect.Name))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown faction '%s'"), *Where, *Effect.Name.ToString()));
		}
	});
	for (const FSimDialogueTree& Tree : NpcRules.Trees)
	{
		for (const FSimDialogueNode& Node : Tree.Nodes)
		{
			const FString Where = FString::Printf(TEXT("dialogue.json: %s.%s"), *Tree.Id.ToString(), *Node.Id.ToString());
			for (const FSimDialogueOption& Option : Node.Options)
			{
				for (const TPair<FName, int32>& Pair : Option.Conditions.ClockMin)
				{
					if (!FindClock(Pair.Key))
					{
						OutErrors.Add(FString::Printf(TEXT("%s: condition on unknown clock '%s'"), *Where, *Pair.Key.ToString()));
					}
				}
				for (const FName Clock : Option.Conditions.Revealed)
				{
					if (!FindClock(Clock))
					{
						OutErrors.Add(FString::Printf(TEXT("%s: condition on unknown clock '%s'"), *Where, *Clock.ToString()));
					}
				}
				for (const TPair<FName, int32>& Pair : Option.Conditions.ReputationMin)
				{
					if (!FindFaction(Pair.Key))
					{
						OutErrors.Add(FString::Printf(TEXT("%s: condition on unknown faction '%s'"), *Where, *Pair.Key.ToString()));
					}
				}
			}
		}
	}
	// Personal hooks: a personal quest each, with lines for passing it on and for closing it.
	for (const FSimHeroHookDef& Hook : HeroHooks)
	{
		const FSimQuestDef* Quest = FindQuest(Hook.Quest);
		if (!Quest || Quest->Kind != ESimQuestKind::Personal)
		{
			OutErrors.Add(FString::Printf(TEXT("hook '%s': its quest '%s' must exist and be personal"), *Hook.Hook.ToString(), *Hook.Quest.ToString()));
		}
		if (Hook.Hero.IsNone() || Hook.Epilogue.IsEmpty() || !Hook.Pass.Contains(TEXT("{heir}")))
		{
			OutErrors.Add(FString::Printf(TEXT("hook '%s': needs a hero, an epilogue line and a pass line with {heir}"), *Hook.Hook.ToString()));
		}
	}
	return OutErrors.Num() == StartErrors;
}

bool FSimHeroHookDef::Fits(const FSimHookHero& Candidate) const
{
	return (!Candidate.Background.IsNone() && Backgrounds.Contains(Candidate.Background))
		|| Candidate.Tags.ContainsByPredicate([this](FName Tag) { return Tags.Contains(Tag); });
}

const FSimHeroHookDef* FSimStoryRules::FindHeroHook(FName Quest) const
{
	return HeroHooks.FindByPredicate([Quest](const FSimHeroHookDef& Each) { return Each.Quest == Quest; });
}

const FSimHookOwner* FSimStory::FindHookOwner(FName Quest) const
{
	return HookOwners.FindByPredicate([Quest](const FSimHookOwner& Each) { return Each.Quest == Quest; });
}

// ---- State ----

const FSimQuestState* FSimStory::FindQuest(FName Id) const
{
	return Quests.FindByPredicate([Id](const FSimQuestState& Quest) { return Quest.Quest == Id; });
}

FSimQuestState* FSimStory::FindQuest(FName Id)
{
	return Quests.FindByPredicate([Id](const FSimQuestState& Quest) { return Quest.Quest == Id; });
}

ESimQuestStatus FSimStory::StatusOf(FName Quest) const
{
	const FSimQuestState* State = FindQuest(Quest);
	return State ? State->Status : ESimQuestStatus::None;
}

FName FSimStory::StepOf(FName Quest) const
{
	const FSimQuestState* State = FindQuest(Quest);
	return State && State->Status == ESimQuestStatus::Active ? State->Step : NAME_None;
}

int32 FSimStory::CluesFor(FName Conclusion) const
{
	const int32* Count = ConclusionClues.Find(Conclusion);
	return Count ? *Count : 0;
}

const FSimClockState* FSimStory::FindClock(FName Id) const
{
	return Clocks.FindByPredicate([Id](const FSimClockState& Clock) { return Clock.Clock == Id; });
}

FSimClockState* FSimStory::FindClock(FName Id)
{
	return Clocks.FindByPredicate([Id](const FSimClockState& Clock) { return Clock.Clock == Id; });
}

int32 FSimStory::ClockFilled(FName Id) const
{
	const FSimClockState* Clock = FindClock(Id);
	return Clock ? Clock->Filled : 0;
}

bool FSimStory::IsRevealed(FName Id) const
{
	const FSimClockState* Clock = FindClock(Id);
	return Clock && Clock->bRevealed;
}

int32 FSimStory::ReputationWith(FName Faction) const
{
	const int32* Value = Reputation.Find(Faction);
	return Value ? *Value : 0;
}

int32 FSimStory::HookStage(FName Hook) const
{
	const int32* Value = Hooks.Find(Hook);
	return Value ? *Value : 0;
}

int32 FSimStory::DangerShift(int32 Zone) const
{
	int32 Shift = 0;
	for (const FSimZoneChange& Change : ZoneChanges)
	{
		Shift += Change.Zone == Zone && Change.Kind == ESimWorldChangeKind::Danger ? Change.Amount : 0;
	}
	return Shift;
}

TArray<FSimRewardGrant> FSimStory::TakeRewards(int32 PartyLevel)
{
	TArray<FSimRewardGrant> Out;
	TArray<FSimRewardGrant> Waiting;
	for (const FSimRewardGrant& Grant : Rewards)
	{
		const bool bGated = (Grant.Reward.Pick > 0 || Grant.Reward.Packs > 0) && PartyLevel < SimStory::BandLevel(Grant.Reward.Band);
		(bGated ? Waiting : Out).Add(Grant);
	}
	Rewards = Waiting;
	return Out;
}

// ---- Helpers ----

namespace SimStory
{
	const TCHAR* ToString(ESimQuestKind Kind)
	{
		const int32 Index = static_cast<int32>(Kind);
		return Index >= 0 && Index < UE_ARRAY_COUNT(QuestKindNames) ? QuestKindNames[Index] : TEXT("?");
	}

	const TCHAR* ToString(ESimQuestRank Rank)
	{
		const int32 Index = static_cast<int32>(Rank);
		return Index >= 0 && Index < UE_ARRAY_COUNT(QuestRankNames) ? QuestRankNames[Index] : TEXT("?");
	}

	const TCHAR* ToString(ESimQuestStatus Status)
	{
		const int32 Index = static_cast<int32>(Status);
		return Index >= 0 && Index < UE_ARRAY_COUNT(QuestStatusNames) ? QuestStatusNames[Index] : TEXT("?");
	}

	const TCHAR* ToString(ESimObjectiveKind Kind)
	{
		const int32 Index = static_cast<int32>(Kind);
		return Index >= 0 && Index < UE_ARRAY_COUNT(ObjectiveNames) ? ObjectiveNames[Index] : TEXT("?");
	}

	const TCHAR* ToString(ESimStoryEventType Type)
	{
		const int32 Index = static_cast<int32>(Type);
		return Index >= 0 && Index < UE_ARRAY_COUNT(EventNames) ? EventNames[Index] : TEXT("?");
	}

	const TCHAR* ToString(ESimCampaignEnding Ending)
	{
		switch (Ending)
		{
		case ESimCampaignEnding::None: return TEXT("none");
		case ESimCampaignEnding::Victory: return TEXT("victory");
		case ESimCampaignEnding::Doom: return TEXT("doom");
		default: return TEXT("?");
		}
	}

	const TCHAR* ToString(ESimWorldChangeKind Kind)
	{
		const int32 Index = static_cast<int32>(Kind);
		return Index >= 0 && Index < UE_ARRAY_COUNT(WorldChangeNames) ? WorldChangeNames[Index] : TEXT("?");
	}

	FName ReputationBand(int32 Reputation)
	{
		const TCHAR* Band = RepBands[0].Name;
		for (const FStoryRepBand& Each : RepBands)
		{
			Band = Reputation >= Each.Min ? Each.Name : Band;
		}
		return FName(Band);
	}

	bool ReputationBandMin(FName Band, int32& OutMin)
	{
		for (const FStoryRepBand& Each : RepBands)
		{
			if (Band == FName(Each.Name))
			{
				OutMin = Each.Min;
				return true;
			}
		}
		return false;
	}

	bool StatusFromString(const FString& Text, ESimQuestStatus& Out)
	{
		return StoryEnumFrom(QuestStatusNames, Text, Out);
	}

	bool ParseReward(const FJsonObject& Obj, const FString& Where, FSimRewardSpec& Out, TArray<FString>& OutErrors)
	{
		static const TCHAR* const Known[] = { TEXT("coin"), TEXT("pick"), TEXT("packs"), TEXT("band"), TEXT("card"), TEXT("gear"), TEXT("rank") };
		bool bOk = true;
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Obj.Values)
		{
			bool bKnown = false;
			for (const TCHAR* Name : Known)
			{
				bKnown = bKnown || Pair.Key == Name;
			}
			if (!bKnown)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown reward field '%s'"), *Where, *Pair.Key));
				bOk = false;
			}
		}
		Obj.TryGetNumberField(TEXT("coin"), Out.Coin);
		Obj.TryGetNumberField(TEXT("pick"), Out.Pick);
		Obj.TryGetNumberField(TEXT("packs"), Out.Packs);
		Out.Band = StoryName(Obj, TEXT("band"));
		Out.Card = StoryName(Obj, TEXT("card"));
		Out.Gear = StoryName(Obj, TEXT("gear"));
		Obj.TryGetBoolField(TEXT("rank"), Out.bRank);
		static const FName Bands[] = { FName(TEXT("common")), FName(TEXT("uncommon")), FName(TEXT("rare")), FName(TEXT("legendary")) };
		const bool bBandKnown = Out.Band.IsNone() || Out.Band == Bands[0] || Out.Band == Bands[1] || Out.Band == Bands[2] || Out.Band == Bands[3];
		if ((Out.Pick > 0 || Out.Packs > 0) != !Out.Band.IsNone() || !bBandKnown || Out.Pick < 0 || Out.Packs < 0)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: a pick or pack needs a band (common, uncommon, rare, legendary), and a band needs one"), *Where));
			bOk = false;
		}
		return bOk;
	}

	int32 BandLevel(FName Band)
	{
		if (Band == FName(TEXT("legendary")))
		{
			return SimFormulas::LegendaryUnlockLevel;
		}
		if (Band == FName(TEXT("rare")))
		{
			return SimFormulas::RareUnlockLevel;
		}
		if (Band == FName(TEXT("uncommon")))
		{
			return SimFormulas::UncommonUnlockLevel;
		}
		return 1;
	}

	FSimRewardSpec RankReward(ESimQuestRank Rank)
	{
		// Placeholders until tuning (no tuning before every base deck has had its card pass).
		FSimRewardSpec Out;
		switch (Rank)
		{
		case ESimQuestRank::Troublesome: Out.Coin = 25; break;
		case ESimQuestRank::Dangerous: Out.Coin = 50; Out.Pick = 3; Out.Band = FName(TEXT("uncommon")); break;
		case ESimQuestRank::Formidable: Out.Coin = 100; Out.Pick = 3; Out.Band = FName(TEXT("rare")); break;
		case ESimQuestRank::Extreme: Out.Coin = 200; Out.Packs = 1; Out.Band = FName(TEXT("rare")); break;
		case ESimQuestRank::Epic: Out.Coin = 400; Out.Pick = 3; Out.Band = FName(TEXT("legendary")); break;
		default: break;
		}
		return Out;
	}

	bool IsNotable(const FSimStoryEvent& Event)
	{
		switch (Event.Type)
		{
		case ESimStoryEventType::LongRest:
		case ESimStoryEventType::NpcMet:
		case ESimStoryEventType::FightWon:
			return false;
		default:
			return true;
		}
	}

	FSimFightSummary SummarizeFight(const FSimFightResult& Result, const FSimState& End)
	{
		FSimFightSummary Out;
		for (const FSimUnit& Unit : End.Units)
		{
			if (Unit.Team != ESimTeam::Party || Unit.bIllusion)
			{
				continue;
			}
			if (!Unit.IsAlive())
			{
				Out.Downed.Add(Unit.Name);
			}
			else if (Unit.HP * 4 <= Unit.Stats.MaxHP)
			{
				Out.NearDeath.Add(Unit.Name);
			}
		}
		for (const FSimUnitFightStats& Stats : Result.UnitStats)
		{
			if (Stats.Team == ESimTeam::Party && Stats.Downs > Out.TopDowns)
			{
				Out.TopDowns = Stats.Downs;
				Out.TopHero = Stats.Name;
			}
		}
		Out.bFled = Result.Winner != ESimTeam::Party && Result.PartyAlive > 0;
		return Out;
	}

	FSimJournal BuildJournal(const FSimWorldCampaign& Campaign)
	{
		FSimJournal Out;
		for (const FSimQuestState& State : Campaign.Story.Quests)
		{
			const FSimQuestDef* Def = Campaign.StoryRules.FindQuest(State.Quest);
			if (!Def || State.Status == ESimQuestStatus::None)
			{
				continue;
			}
			FSimJournalQuest Entry;
			Entry.Id = Def->Id;
			Entry.Title = Campaign.QuestText(Def->Id, Def->Title);
			Entry.Summary = Campaign.QuestText(Def->Id, Def->Summary);
			Entry.Kind = Def->Kind;
			Entry.Status = State.Status;
			Entry.DeadlineDay = State.IsOpen() ? State.DeadlineDay : 0;
			if (const FSimQuestStep* Step = State.Status == ESimQuestStatus::Active ? Def->FindStep(State.Step) : nullptr)
			{
				Entry.StepText = Campaign.QuestText(Def->Id, Step->Text);
				for (int32 Index = 0; Index < Step->Objectives.Num(); ++Index)
				{
					FSimJournalObjective& Goal = Entry.Objectives.AddDefaulted_GetRef();
					Goal.bDone = Campaign.ObjectiveProgress(State, Index, Goal.Have, Goal.Need);
					Goal.Text = Campaign.ObjectiveText(Def->Id, Step->Objectives[Index]);
				}
			}
			// What is known: the clues found, then each conclusion with enough of them to be sure.
			for (const FSimQuestConclusion& Conclusion : Def->Conclusions)
			{
				int32 Found = 0;
				for (const FSimQuestClue& Clue : Conclusion.Clues)
				{
					if (Campaign.Story.HasClue(Clue.Id))
					{
						Entry.Known.Add(Campaign.QuestText(Def->Id, Clue.Text));
						++Found;
					}
				}
				if (Found >= FMath::Min(2, Conclusion.Clues.Num()) && Found > 0)
				{
					Entry.Known.Add(Campaign.QuestText(Def->Id, Conclusion.Text));
				}
			}
			if (const FSimQuestOutcome* Outcome = State.IsOpen() ? nullptr : Def->FindOutcome(State.Outcome))
			{
				Entry.OutcomeText = Campaign.QuestText(Def->Id, Outcome->Text);
			}
			else if (!State.IsOpen())
			{
				Entry.OutcomeText = State.Status == ESimQuestStatus::Abandoned ? TEXT("You gave it up.") : TEXT("It came to nothing.");
			}
			if (const FSimHookOwner* Owner = Campaign.Story.FindHookOwner(Def->Id))
			{
				Entry.Hero = Owner->Name;
			}
			(State.IsOpen() ? Out.Active : Out.Finished).Add(Entry);
		}
		for (const FSimStoryEvent& Event : Campaign.Story.Events)
		{
			if (IsNotable(Event))
			{
				Out.Timeline.Add(Event);
			}
		}
		for (const FSimClockState& State : Campaign.Story.Clocks)
		{
			const FSimClockDef* Def = Campaign.StoryRules.FindClock(State.Clock);
			if (!Def || !State.bRevealed)
			{
				continue;
			}
			FSimJournalClock& Entry = Out.Clocks.AddDefaulted_GetRef();
			Entry.Id = Def->Id;
			Entry.Name = Campaign.ClockText(Def->Id, Def->Name);
			const FSimFactionDef* Faction = Campaign.StoryRules.FindFaction(Def->Faction);
			Entry.Faction = Faction ? Faction->Name : FString();
			Entry.Filled = State.Filled;
			Entry.Segments = Def->Segments;
			Entry.bPrimary = Def->bPrimary;
			Entry.bDoom = State.bDoom;
			Entry.bStopped = State.bStopped;
			if (State.bDoom)
			{
				Entry.LastPortent = Campaign.ClockText(Def->Id, Def->DoomText);
			}
			else if (State.PortentsFired.Num() > 0 && Def->Portents.IsValidIndex(State.PortentsFired.Last()))
			{
				Entry.LastPortent = Campaign.ClockText(Def->Id, Def->Portents[State.PortentsFired.Last()].Text);
			}
		}
		for (const FSimFactionDef& Def : Campaign.StoryRules.Factions)
		{
			FSimJournalFaction& Entry = Out.Factions.AddDefaulted_GetRef();
			Entry.Id = Def.Id;
			Entry.Name = Def.Name;
			Entry.Reputation = Campaign.Story.ReputationWith(Def.Id);
			Entry.Band = ReputationBand(Entry.Reputation);
		}
		Out.Ending = Campaign.Story.Ending;
		Out.EndingDay = Campaign.Story.EndingDay;
		Out.Epilogue = Campaign.Story.Epilogue;
		Out.bEpiloguePending = Campaign.Story.bEpiloguePending;
		Out.bContinued = Campaign.Story.bContinued;
		Out.HookEpilogues = Campaign.Story.HookEpilogues;
		return Out;
	}
}
