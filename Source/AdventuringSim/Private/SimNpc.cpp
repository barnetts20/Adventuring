// Adventuring - headless rules core.

#include "SimNpc.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Misc/Crc.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SimCampaign.h"
#include "SimContent.h"
#include "SimWorld.h"

namespace
{
	/** Random streams for hero personalities: this plus a hash of the hero's template id. */
	constexpr uint64 HeroPersonalityStream = 7000;
	/** Hero backgrounds roll on their own stream, so adding them never moved anyone's personality. */
	constexpr uint64 HeroBackgroundStream = 7100;

	using FNpcJsonArray = TArray<TSharedPtr<FJsonValue>>;

	const TCHAR* const NpcEffectNames[] = { TEXT("attitude"), TEXT("coin"), TEXT("rumor"), TEXT("secretHere"), TEXT("personality"), TEXT("flag"),
		TEXT("remember"), TEXT("fightIf"), TEXT("stealCoin"), TEXT("rest"), TEXT("heal"), TEXT("quest"), TEXT("clue"), TEXT("reward"),
		TEXT("clock"), TEXT("reputation"), TEXT("reveal"), TEXT("hook") };
	static_assert(UE_ARRAY_COUNT(NpcEffectNames) == static_cast<int32>(ESimNpcEffectKind::Count), "a name per NPC effect");

	FString NpcString(const FJsonObject& Obj, const TCHAR* Field)
	{
		FString Out;
		Obj.TryGetStringField(Field, Out);
		return Out;
	}

	FName NpcName(const FJsonObject& Obj, const TCHAR* Field)
	{
		const FString Text = NpcString(Obj, Field);
		return Text.IsEmpty() ? NAME_None : FName(*Text);
	}

	int32 NpcInt(const FJsonObject& Obj, const TCHAR* Field, int32 Default)
	{
		int32 Out = Default;
		Obj.TryGetNumberField(Field, Out);
		return Out;
	}

	bool NpcBool(const FJsonObject& Obj, const TCHAR* Field, bool bDefault)
	{
		bool bOut = bDefault;
		Obj.TryGetBoolField(Field, bOut);
		return bOut;
	}

	TArray<FString> NpcStrings(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FString> Out;
		const FNpcJsonArray* Values = nullptr;
		if (Obj.TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				FString Text;
				if (Value.IsValid() && Value->TryGetString(Text))
				{
					Out.Add(Text);
				}
			}
		}
		return Out;
	}

	TArray<FName> NpcNames(const FJsonObject& Obj, const TCHAR* Field)
	{
		TArray<FName> Out;
		for (const FString& Text : NpcStrings(Obj, Field))
		{
			Out.Add(FName(*Text));
		}
		return Out;
	}

	TSharedPtr<FJsonObject> NpcObject(const FJsonObject& Obj, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Out = nullptr;
		return Obj.TryGetObjectField(Field, Out) && Out ? *Out : TSharedPtr<FJsonObject>();
	}

	TSharedPtr<FJsonObject> NpcAsObject(const TSharedPtr<FJsonValue>& Value)
	{
		const TSharedPtr<FJsonObject>* Out = nullptr;
		return Value.IsValid() && Value->TryGetObject(Out) && Out ? *Out : TSharedPtr<FJsonObject>();
	}

	/** {"axis": number, ...} */
	TMap<FName, int32> NpcIntMap(const FJsonObject& Obj, const TCHAR* Field)
	{
		TMap<FName, int32> Out;
		if (const TSharedPtr<FJsonObject> Map = NpcObject(Obj, Field))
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

	/** {"axis": [min, max] or number, ...} */
	TMap<FName, FIntPoint> NpcRangeMap(const FJsonObject& Obj, const TCHAR* Field)
	{
		TMap<FName, FIntPoint> Out;
		if (const TSharedPtr<FJsonObject> Map = NpcObject(Obj, Field))
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Map->Values)
			{
				const FNpcJsonArray* Pair2 = nullptr;
				int32 Single = 0;
				if (Pair.Value.IsValid() && Pair.Value->TryGetArray(Pair2) && Pair2->Num() == 2 && (*Pair2)[0].IsValid() && (*Pair2)[1].IsValid())
				{
					const int32 Low = FMath::RoundToInt((*Pair2)[0]->AsNumber());
					Out.Add(FName(*Pair.Key), FIntPoint(Low, FMath::Max(Low, FMath::RoundToInt((*Pair2)[1]->AsNumber()))));
				}
				else if (Pair.Value.IsValid() && Pair.Value->TryGetNumber(Single))
				{
					Out.Add(FName(*Pair.Key), FIntPoint(Single, Single));
				}
			}
		}
		return Out;
	}

	bool NpcParseEffect(const FJsonObject& Obj, const FString& Where, FSimNpcEffect& Out, TArray<FString>& OutErrors)
	{
		// { "quest": "missing_folk", "do": "start" } is the one effect with a second key.
		FString QuestDo;
		const bool bQuest = Obj.HasField(TEXT("quest")) && Obj.TryGetStringField(TEXT("do"), QuestDo);
		if (Obj.Values.Num() != (bQuest ? 2 : 1))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: an effect has exactly one key (a quest effect: 'quest' and 'do')"), *Where));
			return false;
		}
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Obj.Values)
		{
			if (bQuest && Pair.Key == TEXT("do"))
			{
				continue;
			}
			int32 Kind = INDEX_NONE;
			for (int32 Index = 0; Index < static_cast<int32>(ESimNpcEffectKind::Count); ++Index)
			{
				if (Pair.Key.Equals(NpcEffectNames[Index], ESearchCase::IgnoreCase))
				{
					Kind = Index;
				}
			}
			if (Kind == INDEX_NONE || !Pair.Value.IsValid())
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown effect '%s'"), *Where, *Pair.Key));
				return false;
			}
			Out.Kind = static_cast<ESimNpcEffectKind>(Kind);
			switch (Out.Kind)
			{
			case ESimNpcEffectKind::Attitude:
			case ESimNpcEffectKind::Coin:
			case ESimNpcEffectKind::Rumor:
			case ESimNpcEffectKind::SecretHere:
				if (!Pair.Value->TryGetNumber(Out.Amount))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: '%s' takes a number"), *Where, *Pair.Key));
					return false;
				}
				break;
			case ESimNpcEffectKind::Quest:
			{
				FString Text;
				if (!bQuest || !Pair.Value->TryGetString(Text) || Text.IsEmpty())
				{
					OutErrors.Add(FString::Printf(TEXT("%s: 'quest' takes { \"quest\": id, \"do\": offer | start | step:<id> | end:<outcome> | fail | abandon }"), *Where));
					return false;
				}
				Out.Name = FName(*Text);
				Out.Arg = FName(*QuestDo);
				const bool bKnown = QuestDo == TEXT("offer") || QuestDo == TEXT("start") || QuestDo == TEXT("fail") || QuestDo == TEXT("abandon")
					|| (QuestDo.StartsWith(TEXT("step:")) && QuestDo.Len() > 5) || (QuestDo.StartsWith(TEXT("end:")) && QuestDo.Len() > 4);
				if (!bKnown)
				{
					OutErrors.Add(FString::Printf(TEXT("%s: unknown quest action '%s'"), *Where, *QuestDo));
					return false;
				}
				break;
			}
			case ESimNpcEffectKind::Reward:
			{
				const TSharedPtr<FJsonObject> RewardObj = NpcAsObject(Pair.Value);
				if (!RewardObj.IsValid() || !SimStory::ParseReward(*RewardObj, Where, Out.Reward, OutErrors) || Out.Reward.IsEmpty())
				{
					OutErrors.Add(FString::Printf(TEXT("%s: 'reward' takes { coin, pick, packs, band, card, gear }"), *Where));
					return false;
				}
				break;
			}
			case ESimNpcEffectKind::Clock:
			case ESimNpcEffectKind::Reputation:
			{
				// { "clock": { "cult_rising": -2 } }, { "reputation": { "garrison": 10 } }
				const TSharedPtr<FJsonObject> Map = NpcAsObject(Pair.Value);
				bool bOk = Map.IsValid() && Map->Values.Num() == 1;
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Entry : bOk ? Map->Values : TMap<FString, TSharedPtr<FJsonValue>>())
				{
					Out.Name = FName(*Entry.Key);
					bOk = Entry.Value.IsValid() && Entry.Value->TryGetNumber(Out.Amount);
				}
				if (!bOk)
				{
					OutErrors.Add(FString::Printf(TEXT("%s: '%s' takes { \"id\": number }"), *Where, *Pair.Key));
					return false;
				}
				break;
			}
			case ESimNpcEffectKind::Hook:
				Out.Amount = 1;
				[[fallthrough]];
			case ESimNpcEffectKind::Reveal:
			case ESimNpcEffectKind::Clue:
			case ESimNpcEffectKind::Flag:
			case ESimNpcEffectKind::Remember:
			{
				FString Text;
				if (!Pair.Value->TryGetString(Text) || Text.IsEmpty())
				{
					OutErrors.Add(FString::Printf(TEXT("%s: '%s' takes a name"), *Where, *Pair.Key));
					return false;
				}
				Out.Name = FName(*Text);
				break;
			}
			case ESimNpcEffectKind::FightIf:
			{
				const TSharedPtr<FJsonObject> Test = NpcAsObject(Pair.Value);
				if (!Test.IsValid() || Test->Values.Num() != 1)
				{
					OutErrors.Add(FString::Printf(TEXT("%s: 'fightIf' takes {\"trait\": threshold}"), *Where));
					return false;
				}
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Trait : Test->Values)
				{
					Out.Name = FName(*Trait.Key);
					if (!Trait.Value.IsValid() || !Trait.Value->TryGetNumber(Out.Threshold))
					{
						OutErrors.Add(FString::Printf(TEXT("%s: 'fightIf' takes {\"trait\": threshold}"), *Where));
						return false;
					}
				}
				break;
			}
			default:
				break;
			}
		}
		return true;
	}

	TArray<FSimNpcEffect> NpcEffects(const FJsonObject& Obj, const TCHAR* Field, const FString& Where, TArray<FString>& OutErrors)
	{
		TArray<FSimNpcEffect> Out;
		const FNpcJsonArray* Values = nullptr;
		if (Obj.TryGetArrayField(Field, Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				const TSharedPtr<FJsonObject> Effect = NpcAsObject(Value);
				FSimNpcEffect Parsed;
				if (Effect.IsValid() && NpcParseEffect(*Effect, Where, Parsed, OutErrors))
				{
					Out.Add(Parsed);
				}
			}
		}
		return Out;
	}

	FSimNpcCheck NpcCheck(const FJsonObject& Obj, const FString& Where, TArray<FString>& OutErrors)
	{
		FSimNpcCheck Out;
		const TSharedPtr<FJsonObject> Check = NpcObject(Obj, TEXT("check"));
		if (!Check.IsValid())
		{
			return Out;
		}
		const FString Kind = NpcString(*Check, TEXT("kind"));
		if (!Kind.IsEmpty() && !SimChecks::Parse(Kind, Out.Kind))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown check kind '%s'"), *Where, *Kind));
		}
		Out.Skills = NpcNames(*Check, TEXT("skills"));
		Out.DC = NpcInt(*Check, TEXT("dc"), Out.DC);
		Out.Traits = NpcIntMap(*Check, TEXT("traits"));
		Out.Memory = NpcIntMap(*Check, TEXT("memory"));
		if (Out.Skills.Num() == 0)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: a check needs 'skills'"), *Where));
		}
		return Out;
	}

	bool NpcParseRoot(const FString& JsonText, const TCHAR* File, TSharedPtr<FJsonObject>& OutRoot, TArray<FString>& OutErrors)
	{
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
		if (!FJsonSerializer::Deserialize(Reader, OutRoot) || !OutRoot.IsValid())
		{
			OutErrors.Add(FString::Printf(TEXT("%s: not valid JSON"), File));
			return false;
		}
		return true;
	}

	void NpcLoadNpcs(const FJsonObject& Root, FSimNpcRules& Out, TArray<FString>& OutErrors)
	{
		const FNpcJsonArray* Values = nullptr;
		if (Root.TryGetArrayField(TEXT("axes"), Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				const TSharedPtr<FJsonObject> Obj = NpcAsObject(Value);
				if (Obj.IsValid())
				{
					FSimNpcAxis& Axis = Out.Axes.AddDefaulted_GetRef();
					Axis.Id = NpcName(*Obj, TEXT("id"));
					Axis.Low = NpcString(*Obj, TEXT("low"));
					Axis.High = NpcString(*Obj, TEXT("high"));
				}
			}
		}
		if (Root.TryGetArrayField(TEXT("attitudeBands"), Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				const TSharedPtr<FJsonObject> Obj = NpcAsObject(Value);
				if (Obj.IsValid())
				{
					FSimAttitudeBand& Band = Out.Bands.AddDefaulted_GetRef();
					Band.Id = NpcName(*Obj, TEXT("id"));
					Band.Min = NpcInt(*Obj, TEXT("min"), -100);
					Band.DC = NpcInt(*Obj, TEXT("dc"), 0);
				}
			}
			Out.Bands.Sort([](const FSimAttitudeBand& A, const FSimAttitudeBand& B) { return A.Min < B.Min; });
		}
		Out.DispositionAttitude = NpcIntMap(Root, TEXT("dispositionAttitude"));
		Out.FallbackArchetype = NpcName(Root, TEXT("fallbackArchetype"));
		if (Root.TryGetArrayField(TEXT("archetypes"), Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				const TSharedPtr<FJsonObject> Obj = NpcAsObject(Value);
				if (!Obj.IsValid())
				{
					continue;
				}
				FSimNpcArchetype Def;
				Def.Id = NpcName(*Obj, TEXT("id"));
				if (Def.Id.IsNone())
				{
					OutErrors.Add(TEXT("npcs.json: an archetype needs an 'id'"));
					continue;
				}
				Def.Roles = NpcStrings(*Obj, TEXT("roles"));
				Def.Personality = NpcRangeMap(*Obj, TEXT("personality"));
				Def.Rumours = NpcInt(*Obj, TEXT("rumours"), Def.Rumours);
				const FNpcJsonArray* Coin = nullptr;
				if (Obj->TryGetArrayField(TEXT("coin"), Coin) && Coin->Num() == 2 && (*Coin)[0].IsValid() && (*Coin)[1].IsValid())
				{
					Def.CoinMin = FMath::RoundToInt((*Coin)[0]->AsNumber());
					Def.CoinMax = FMath::Max(Def.CoinMin, FMath::RoundToInt((*Coin)[1]->AsNumber()));
				}
				Def.Services = NpcNames(*Obj, TEXT("services"));
				Def.RoomPrice = NpcInt(*Obj, TEXT("roomPrice"), Def.RoomPrice);
				Def.HealPrice = NpcInt(*Obj, TEXT("healPrice"), Def.HealPrice);
				Def.Fight = NpcName(*Obj, TEXT("fight"));
				Def.bKnowsSecrets = NpcBool(*Obj, TEXT("knowsSecrets"), false);
				Def.Tags = NpcNames(*Obj, TEXT("tags"));
				Out.Archetypes.Add(Def);
			}
		}
		if (Root.TryGetArrayField(TEXT("npcs"), Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				const TSharedPtr<FJsonObject> Obj = NpcAsObject(Value);
				if (!Obj.IsValid())
				{
					continue;
				}
				FSimNamedNpcDef Def;
				Def.Id = NpcName(*Obj, TEXT("id"));
				Def.Name = NpcString(*Obj, TEXT("name"));
				if (Def.Id.IsNone() || Def.Name.IsEmpty())
				{
					OutErrors.Add(TEXT("npcs.json: a named NPC needs an 'id' and a 'name'"));
					continue;
				}
				Def.Role = NpcString(*Obj, TEXT("role"));
				Def.Archetype = NpcName(*Obj, TEXT("archetype"));
				if (const TSharedPtr<FJsonObject> Placement = NpcObject(*Obj, TEXT("placement")))
				{
					Def.Kinds = NpcNames(*Placement, TEXT("kinds"));
					Def.Location = NpcName(*Placement, TEXT("location"));
				}
				Def.Personality = NpcIntMap(*Obj, TEXT("personality"));
				Def.Attitude = NpcInt(*Obj, TEXT("attitude"), 0);
				Def.Dialogue = NpcName(*Obj, TEXT("dialogue"));
				bool bKnows = false;
				if (Obj->TryGetBoolField(TEXT("knowsSecrets"), bKnows))
				{
					Def.KnowsSecrets = bKnows ? 1 : 0;
				}
				Def.Fight = NpcName(*Obj, TEXT("fight"));
				Def.bGuardsSecret = NpcBool(*Obj, TEXT("guardsSecret"), false);
				Def.ExposedFlag = NpcName(*Obj, TEXT("exposedFlag"));
				Def.Tags = NpcNames(*Obj, TEXT("tags"));
				Out.Named.Add(Def);
			}
		}
		if (Root.TryGetArrayField(TEXT("backgrounds"), Values))
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				const TSharedPtr<FJsonObject> Obj = NpcAsObject(Value);
				if (!Obj.IsValid())
				{
					continue;
				}
				FSimHeroBackground Def;
				Def.Id = NpcName(*Obj, TEXT("id"));
				Def.Name = NpcString(*Obj, TEXT("name"));
				if (Def.Id.IsNone() || Def.Name.IsEmpty())
				{
					OutErrors.Add(TEXT("npcs.json: a background needs an 'id' and a 'name'"));
					continue;
				}
				if (Out.FindBackground(Def.Id))
				{
					OutErrors.Add(FString::Printf(TEXT("npcs.json: background '%s' is listed twice"), *Def.Id.ToString()));
					continue;
				}
				Def.Text = NpcString(*Obj, TEXT("text"));
				Def.Tags = NpcNames(*Obj, TEXT("tags"));
				Def.Classes = NpcNames(*Obj, TEXT("classes"));
				Def.Weight = FMath::Max(0, NpcInt(*Obj, TEXT("weight"), 1));
				Out.Backgrounds.Add(Def);
			}
		}
	}

	void NpcLoadVerbs(const FJsonObject& Root, FSimNpcRules& Out, TArray<FString>& OutErrors)
	{
		const FNpcJsonArray* Values = nullptr;
		if (!Root.TryGetArrayField(TEXT("verbs"), Values))
		{
			OutErrors.Add(TEXT("interactions.json: needs 'verbs'"));
			return;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Values)
		{
			const TSharedPtr<FJsonObject> Obj = NpcAsObject(Value);
			if (!Obj.IsValid())
			{
				continue;
			}
			FSimNpcVerbDef Def;
			Def.Id = NpcName(*Obj, TEXT("id"));
			Def.Name = NpcString(*Obj, TEXT("name"));
			if (Def.Id.IsNone() || Def.Name.IsEmpty())
			{
				OutErrors.Add(TEXT("interactions.json: a verb needs an 'id' and a 'name'"));
				continue;
			}
			const FString Where = FString::Printf(TEXT("interactions.json: verb '%s'"), *Def.Id.ToString());
			Def.MinAttitude = NpcName(*Obj, TEXT("minAttitude"));
			const FString Limit = NpcString(*Obj, TEXT("limit"));
			Def.Limit = Limit.Equals(TEXT("once"), ESearchCase::IgnoreCase) ? ESimVerbLimit::Once
				: (Limit.Equals(TEXT("daily"), ESearchCase::IgnoreCase) ? ESimVerbLimit::Daily : ESimVerbLimit::None);
			if (!Limit.IsEmpty() && Def.Limit == ESimVerbLimit::None && !Limit.Equals(TEXT("none"), ESearchCase::IgnoreCase))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: limit is once, daily or none"), *Where));
			}
			Def.bAttitudeCounts = NpcBool(*Obj, TEXT("attitude"), true);
			Def.Cost = NpcInt(*Obj, TEXT("cost"), 0);
			Def.Service = NpcName(*Obj, TEXT("service"));
			Def.Check = NpcCheck(*Obj, Where, OutErrors);
			Def.Success = NpcEffects(*Obj, TEXT("success"), Where, OutErrors);
			Def.Failure = NpcEffects(*Obj, TEXT("failure"), Where, OutErrors);
			Out.Verbs.Add(Def);
		}
	}

	FSimNpcConditions NpcConditions(const FJsonObject& Obj, const FString& Where, TArray<FString>& OutErrors)
	{
		FSimNpcConditions Out;
		if (const TSharedPtr<FJsonObject> Conditions = NpcObject(Obj, TEXT("conditions")))
		{
			static const TCHAR* const Known[] = { TEXT("minAttitude"), TEXT("maxAttitude"), TEXT("flags"), TEXT("notFlags"), TEXT("memory"),
				TEXT("notMemory"), TEXT("quest"), TEXT("step"), TEXT("clues"), TEXT("clock"), TEXT("reputation"), TEXT("reveal"), TEXT("hook"),
				TEXT("backgrounds") };
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Conditions->Values)
			{
				bool bKnown = false;
				for (const TCHAR* Name : Known)
				{
					bKnown = bKnown || Pair.Key == Name;
				}
				if (!bKnown)
				{
					OutErrors.Add(FString::Printf(TEXT("%s: unknown condition '%s'"), *Where, *Pair.Key));
				}
			}
			if (const TSharedPtr<FJsonObject> Quests = NpcObject(*Conditions, TEXT("quest")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Quests->Values)
				{
					FString Text;
					ESimQuestStatus Status = ESimQuestStatus::None;
					if (Pair.Value.IsValid() && Pair.Value->TryGetString(Text) && SimStory::StatusFromString(Text, Status))
					{
						Out.Quests.Add(FName(*Pair.Key), Status);
					}
					else
					{
						OutErrors.Add(FString::Printf(TEXT("%s: quest condition '%s' needs a status (none, offered, active, done, failed, abandoned)"), *Where, *Pair.Key));
					}
				}
			}
			if (const TSharedPtr<FJsonObject> Steps = NpcObject(*Conditions, TEXT("step")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Steps->Values)
				{
					FString Text;
					if (Pair.Value.IsValid() && Pair.Value->TryGetString(Text) && !Text.IsEmpty())
					{
						Out.Steps.Add(FName(*Pair.Key), FName(*Text));
					}
					else
					{
						OutErrors.Add(FString::Printf(TEXT("%s: step condition '%s' needs a step id"), *Where, *Pair.Key));
					}
				}
			}
			Out.Clues = NpcIntMap(*Conditions, TEXT("clues"));
			Out.ClockMin = NpcIntMap(*Conditions, TEXT("clock"));
			Out.HookMin = NpcIntMap(*Conditions, TEXT("hook"));
			Out.Revealed = NpcNames(*Conditions, TEXT("reveal"));
			// Reputation: { "garrison": "liked" } (a band's floor) or { "garrison": 25 }.
			if (const TSharedPtr<FJsonObject> Reputation = NpcObject(*Conditions, TEXT("reputation")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Reputation->Values)
				{
					FString Band;
					int32 Min = 0;
					if (Pair.Value.IsValid() && Pair.Value->TryGetString(Band) && SimStory::ReputationBandMin(FName(*Band), Min))
					{
						Out.ReputationMin.Add(FName(*Pair.Key), Min);
					}
					else if (Pair.Value.IsValid() && Pair.Value->Type == EJson::Number)
					{
						Out.ReputationMin.Add(FName(*Pair.Key), FMath::RoundToInt(Pair.Value->AsNumber()));
					}
					else
					{
						OutErrors.Add(FString::Printf(TEXT("%s: reputation condition '%s' needs a band (hated, disliked, neutral, liked, honoured) or a number"), *Where, *Pair.Key));
					}
				}
			}
			Out.MinAttitude = NpcName(*Conditions, TEXT("minAttitude"));
			Out.MaxAttitude = NpcName(*Conditions, TEXT("maxAttitude"));
			Out.Flags = NpcNames(*Conditions, TEXT("flags"));
			Out.NotFlags = NpcNames(*Conditions, TEXT("notFlags"));
			Out.Memory = NpcNames(*Conditions, TEXT("memory"));
			Out.NotMemory = NpcNames(*Conditions, TEXT("notMemory"));
			Out.Backgrounds = NpcNames(*Conditions, TEXT("backgrounds"));
		}
		return Out;
	}

	void NpcLoadDialogue(const FJsonObject& Root, FSimNpcRules& Out, TArray<FString>& OutErrors)
	{
		const FNpcJsonArray* Trees = nullptr;
		if (!Root.TryGetArrayField(TEXT("trees"), Trees))
		{
			OutErrors.Add(TEXT("dialogue.json: needs 'trees'"));
			return;
		}
		for (const TSharedPtr<FJsonValue>& TreeValue : *Trees)
		{
			const TSharedPtr<FJsonObject> TreeObj = NpcAsObject(TreeValue);
			if (!TreeObj.IsValid())
			{
				continue;
			}
			FSimDialogueTree Tree;
			Tree.Id = NpcName(*TreeObj, TEXT("id"));
			Tree.Start = NpcName(*TreeObj, TEXT("start"));
			if (Tree.Id.IsNone())
			{
				OutErrors.Add(TEXT("dialogue.json: a tree needs an 'id'"));
				continue;
			}
			const FNpcJsonArray* Nodes = nullptr;
			if (TreeObj->TryGetArrayField(TEXT("nodes"), Nodes))
			{
				for (const TSharedPtr<FJsonValue>& NodeValue : *Nodes)
				{
					const TSharedPtr<FJsonObject> NodeObj = NpcAsObject(NodeValue);
					if (!NodeObj.IsValid())
					{
						continue;
					}
					FSimDialogueNode& Node = Tree.Nodes.AddDefaulted_GetRef();
					Node.Id = NpcName(*NodeObj, TEXT("id"));
					Node.Line = NpcString(*NodeObj, TEXT("line"));
					const FString Where = FString::Printf(TEXT("dialogue.json: %s.%s"), *Tree.Id.ToString(), *Node.Id.ToString());
					const FNpcJsonArray* Options = nullptr;
					if (NodeObj->TryGetArrayField(TEXT("options"), Options))
					{
						for (const TSharedPtr<FJsonValue>& OptionValue : *Options)
						{
							const TSharedPtr<FJsonObject> OptionObj = NpcAsObject(OptionValue);
							if (!OptionObj.IsValid())
							{
								continue;
							}
							FSimDialogueOption& Option = Node.Options.AddDefaulted_GetRef();
							Option.Text = NpcString(*OptionObj, TEXT("text"));
							Option.Conditions = NpcConditions(*OptionObj, Where, OutErrors);
							Option.Cost = NpcInt(*OptionObj, TEXT("cost"), 0);
							Option.Check = NpcCheck(*OptionObj, Where, OutErrors);
							Option.Effects = NpcEffects(*OptionObj, TEXT("effects"), Where, OutErrors);
							Option.Success = NpcEffects(*OptionObj, TEXT("success"), Where, OutErrors);
							Option.Failure = NpcEffects(*OptionObj, TEXT("failure"), Where, OutErrors);
							Option.Next = NpcName(*OptionObj, TEXT("next"));
							Option.FailNext = NpcName(*OptionObj, TEXT("failNext"));
							Option.bOnce = NpcBool(*OptionObj, TEXT("once"), false);
						}
					}
				}
			}
			Out.Trees.Add(Tree);
		}
	}

	bool NpcLoadFile(const FString& Directory, const TCHAR* File, FString& OutText, TArray<FString>& OutErrors)
	{
		const FString Path = FPaths::Combine(Directory, File);
		if (!FFileHelper::LoadFileToString(OutText, *Path))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: could not read %s"), File, *Path));
			return false;
		}
		return true;
	}

	bool NpcIsEnd(FName Node)
	{
		return Node.IsNone() || Node == FName(TEXT("end"));
	}
}

const FSimDialogueNode* FSimDialogueTree::FindNode(FName NodeId) const
{
	return Nodes.FindByPredicate([NodeId](const FSimDialogueNode& Node) { return Node.Id == NodeId; });
}

const FSimNpcArchetype* FSimNpcRules::FindArchetype(FName Id) const
{
	return Archetypes.FindByPredicate([Id](const FSimNpcArchetype& Def) { return Def.Id == Id; });
}

const FSimNpcArchetype* FSimNpcRules::ArchetypeForRole(const FString& Role) const
{
	for (const FSimNpcArchetype& Def : Archetypes)
	{
		for (const FString& Each : Def.Roles)
		{
			if (Each.Equals(Role, ESearchCase::IgnoreCase))
			{
				return &Def;
			}
		}
	}
	return FindArchetype(FallbackArchetype);
}

const FSimNpcVerbDef* FSimNpcRules::FindVerb(FName Id) const
{
	return Verbs.FindByPredicate([Id](const FSimNpcVerbDef& Def) { return Def.Id == Id; });
}

const FSimDialogueTree* FSimNpcRules::FindTree(FName Id) const
{
	return Trees.FindByPredicate([Id](const FSimDialogueTree& Def) { return Def.Id == Id; });
}

const FSimNpcAxis* FSimNpcRules::FindAxis(FName Id) const
{
	return Axes.FindByPredicate([Id](const FSimNpcAxis& Def) { return Def.Id == Id; });
}

const FSimHeroBackground* FSimNpcRules::FindBackground(FName Id) const
{
	return Backgrounds.FindByPredicate([Id](const FSimHeroBackground& Def) { return Def.Id == Id; });
}

int32 FSimNpcRules::BandIndex(FName Id) const
{
	return Bands.IndexOfByPredicate([Id](const FSimAttitudeBand& Band) { return Band.Id == Id; });
}

int32 FSimNpcRules::BandIndexFor(int32 Attitude) const
{
	int32 Found = 0;
	for (int32 Index = 0; Index < Bands.Num(); ++Index)
	{
		if (Attitude >= Bands[Index].Min)
		{
			Found = Index;
		}
	}
	return Found;
}

FName FSimNpcRules::BandFor(int32 Attitude) const
{
	return Bands.Num() > 0 ? Bands[BandIndexFor(Attitude)].Id : NAME_None;
}

bool FSimNpcRules::LoadFromStrings(const FString& NpcsJson, const FString& VerbsJson, const FString& DialogueJson, FSimNpcRules& Out,
	TArray<FString>& OutErrors)
{
	const int32 StartErrors = OutErrors.Num();
	Out = FSimNpcRules();
	TSharedPtr<FJsonObject> Root;
	if (NpcParseRoot(NpcsJson, TEXT("npcs.json"), Root, OutErrors))
	{
		NpcLoadNpcs(*Root, Out, OutErrors);
	}
	if (NpcParseRoot(VerbsJson, TEXT("interactions.json"), Root, OutErrors))
	{
		NpcLoadVerbs(*Root, Out, OutErrors);
	}
	if (NpcParseRoot(DialogueJson, TEXT("dialogue.json"), Root, OutErrors))
	{
		NpcLoadDialogue(*Root, Out, OutErrors);
	}
	return OutErrors.Num() == StartErrors;
}

bool FSimNpcRules::LoadFromDirectory(const FString& Directory, FSimNpcRules& Out, TArray<FString>& OutErrors)
{
	FString Npcs;
	FString Verbs;
	FString Dialogue;
	bool bRead = NpcLoadFile(Directory, TEXT("npcs.json"), Npcs, OutErrors);
	bRead = NpcLoadFile(Directory, TEXT("interactions.json"), Verbs, OutErrors) && bRead;
	bRead = NpcLoadFile(Directory, TEXT("dialogue.json"), Dialogue, OutErrors) && bRead;
	return bRead && LoadFromStrings(Npcs, Verbs, Dialogue, Out, OutErrors);
}

bool FSimNpcRules::Validate(const FSimUtilityContent& Utility, const FSimWorldRules& WorldRules, const FSimContent& Content, TArray<FString>& OutErrors) const
{
	const int32 StartErrors = OutErrors.Num();
	const auto CheckBand = [this, &OutErrors](FName Band, const FString& Where)
	{
		if (!Band.IsNone() && BandIndex(Band) == INDEX_NONE)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown attitude band '%s'"), *Where, *Band.ToString()));
		}
	};
	const auto CheckAxis = [this, &OutErrors](FName Axis, const FString& Where)
	{
		if (!FindAxis(Axis))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown personality axis '%s'"), *Where, *Axis.ToString()));
		}
	};
	const auto CheckCheck = [&](const FSimNpcCheck& Check, const FString& Where)
	{
		for (const FName Skill : Check.Skills)
		{
			if (!Utility.FindSkill(Skill))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown skill '%s'"), *Where, *Skill.ToString()));
			}
		}
		for (const TPair<FName, int32>& Trait : Check.Traits)
		{
			CheckAxis(Trait.Key, Where);
		}
	};
	const auto CheckEffects = [&](const TArray<FSimNpcEffect>& Effects, const FString& Where)
	{
		for (const FSimNpcEffect& Effect : Effects)
		{
			if (Effect.Kind == ESimNpcEffectKind::FightIf)
			{
				CheckAxis(Effect.Name, Where);
			}
		}
	};
	const auto CheckFight = [&](FName Family, const FString& Where)
	{
		TArray<int32> Levels = WorldRules.LevelByDanger;
		Levels.AddUnique(1);
		for (const int32 Level : Levels)
		{
			if (!Family.IsNone() && !Content.FindScenario(FName(*FString::Printf(TEXT("%s_l%d"), *Family.ToString(), Level))))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: fight '%s' has no level %d scenario"), *Where, *Family.ToString(), Level));
			}
		}
	};

	if (Bands.Num() == 0)
	{
		OutErrors.Add(TEXT("npcs.json: needs 'attitudeBands'"));
	}
	if (!FindArchetype(FallbackArchetype))
	{
		OutErrors.Add(FString::Printf(TEXT("npcs.json: fallbackArchetype '%s' isn't an archetype"), *FallbackArchetype.ToString()));
	}
	for (const FSimNpcArchetype& Def : Archetypes)
	{
		const FString Where = FString::Printf(TEXT("npcs.json: archetype '%s'"), *Def.Id.ToString());
		for (const TPair<FName, FIntPoint>& Trait : Def.Personality)
		{
			CheckAxis(Trait.Key, Where);
		}
		CheckFight(Def.Fight, Where);
	}
	for (const FSimNamedNpcDef& Def : Named)
	{
		const FString Where = FString::Printf(TEXT("npcs.json: NPC '%s'"), *Def.Id.ToString());
		if (!FindArchetype(Def.Archetype))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown archetype '%s'"), *Where, *Def.Archetype.ToString()));
		}
		for (const TPair<FName, int32>& Trait : Def.Personality)
		{
			CheckAxis(Trait.Key, Where);
		}
		if (Def.Kinds.Num() == 0)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: placement needs 'kinds'"), *Where));
		}
		for (const FName Kind : Def.Kinds)
		{
			if (!WorldRules.FindKind(Kind))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown zone kind '%s'"), *Where, *Kind.ToString()));
			}
		}
		if (!Def.Dialogue.IsNone() && !FindTree(Def.Dialogue))
		{
			OutErrors.Add(FString::Printf(TEXT("%s: unknown dialogue '%s'"), *Where, *Def.Dialogue.ToString()));
		}
		CheckFight(Def.Fight, Where);
	}
	for (const FSimNpcVerbDef& Verb : Verbs)
	{
		const FString Where = FString::Printf(TEXT("interactions.json: verb '%s'"), *Verb.Id.ToString());
		CheckBand(Verb.MinAttitude, Where);
		CheckCheck(Verb.Check, Where);
		CheckEffects(Verb.Success, Where);
		CheckEffects(Verb.Failure, Where);
		if (!Verb.Check.IsSet() && Verb.Failure.Num() > 0)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: failure effects need a check"), *Where));
		}
	}
	for (const FSimDialogueTree& Tree : Trees)
	{
		if (!Tree.FindNode(Tree.Start))
		{
			OutErrors.Add(FString::Printf(TEXT("dialogue.json: tree '%s' starts at unknown node '%s'"), *Tree.Id.ToString(), *Tree.Start.ToString()));
		}
		for (const FSimDialogueNode& Node : Tree.Nodes)
		{
			const FString Where = FString::Printf(TEXT("dialogue.json: %s.%s"), *Tree.Id.ToString(), *Node.Id.ToString());
			if (Node.Options.Num() == 0)
			{
				OutErrors.Add(FString::Printf(TEXT("%s: a node needs at least one option"), *Where));
			}
			for (const FSimDialogueOption& Option : Node.Options)
			{
				CheckBand(Option.Conditions.MinAttitude, Where);
				CheckBand(Option.Conditions.MaxAttitude, Where);
				for (const FName Background : Option.Conditions.Backgrounds)
				{
					if (!FindBackground(Background))
					{
						OutErrors.Add(FString::Printf(TEXT("%s: option '%s' needs unknown background '%s'"), *Where, *Option.Text, *Background.ToString()));
					}
				}
				CheckCheck(Option.Check, Where);
				CheckEffects(Option.Effects, Where);
				CheckEffects(Option.Success, Where);
				CheckEffects(Option.Failure, Where);
				for (const FName Target : { Option.Next, Option.FailNext })
				{
					if (!NpcIsEnd(Target) && !Tree.FindNode(Target))
					{
						OutErrors.Add(FString::Printf(TEXT("%s: option '%s' leads to unknown node '%s'"), *Where, *Option.Text, *Target.ToString()));
					}
				}
				if (!Option.Check.IsSet() && (Option.Success.Num() > 0 || Option.Failure.Num() > 0 || !Option.FailNext.IsNone()))
				{
					OutErrors.Add(FString::Printf(TEXT("%s: option '%s' has check results but no check"), *Where, *Option.Text));
				}
			}
		}
	}
	for (const FSimHeroBackground& Background : Backgrounds)
	{
		const FString Where = FString::Printf(TEXT("npcs.json: background '%s'"), *Background.Id.ToString());
		for (const FName Class : Background.Classes)
		{
			if (!Content.FindClass(Class))
			{
				OutErrors.Add(FString::Printf(TEXT("%s: unknown class '%s'"), *Where, *Class.ToString()));
			}
		}
		if (Background.Tags.Num() == 0)
		{
			OutErrors.Add(FString::Printf(TEXT("%s: needs at least one hook tag"), *Where));
		}
	}
	return OutErrors.Num() == StartErrors;
}

namespace SimNpc
{
	const TCHAR* ToString(ESimNpcEffectKind Kind)
	{
		const int32 Index = static_cast<int32>(Kind);
		return Index >= 0 && Index < static_cast<int32>(ESimNpcEffectKind::Count) ? NpcEffectNames[Index] : TEXT("?");
	}

	namespace
	{
		void RollPersonality(const FSimNpcRules& Rules, const FSimNpcArchetype* Archetype, const TMap<FName, int32>* Pinned, FSimNpc& Npc, FSimRng& Rng)
		{
			for (const FSimNpcAxis& Axis : Rules.Axes)
			{
				// Every axis rolls, pinned or not, so pinning one trait never shifts the others.
				const FIntPoint* Range = Archetype ? Archetype->Personality.Find(Axis.Id) : nullptr;
				const int32 Rolled = Range ? Rng.RangeInclusive(Range->X, Range->Y) : Rng.RangeInclusive(-1, 1);
				const int32* Fixed = Pinned ? Pinned->Find(Axis.Id) : nullptr;
				Npc.Personality.Add(Axis.Id, FMath::Clamp(Fixed ? *Fixed : Rolled, -3, 3));
			}
		}

		void FromArchetype(const FSimNpcArchetype* Archetype, FSimNpc& Npc, FSimRng& Rng)
		{
			if (!Archetype)
			{
				return;
			}
			Npc.Archetype = Archetype->Id;
			Npc.Coin = Rng.RangeInclusive(Archetype->CoinMin, Archetype->CoinMax);
			Npc.Rumours = Archetype->Rumours;
			Npc.bKnowsSecrets = Archetype->bKnowsSecrets;
			Npc.Services = Archetype->Services;
			Npc.RoomPrice = Archetype->RoomPrice;
			Npc.HealPrice = Archetype->HealPrice;
			Npc.Fight = Archetype->Fight;
			Npc.Tags = Archetype->Tags;
		}
	}

	FSimNpc Make(const FSimNpcRules& Rules, const FString& Name, const FString& Role, FName Disposition, FSimRng& Rng)
	{
		FSimNpc Npc;
		Npc.Name = Name;
		Npc.Role = Role;
		const FSimNpcArchetype* Archetype = Rules.ArchetypeForRole(Role);
		FromArchetype(Archetype, Npc, Rng);
		RollPersonality(Rules, Archetype, nullptr, Npc, Rng);
		const int32* Start = Rules.DispositionAttitude.Find(Disposition);
		Npc.Attitude = FMath::Clamp((Start ? *Start : 0) + Rng.RangeInclusive(-10, 10), -100, 100);
		return Npc;
	}

	FSimNpc MakeNamed(const FSimNpcRules& Rules, const FSimNamedNpcDef& Def, FSimRng& Rng)
	{
		FSimNpc Npc;
		Npc.Id = Def.Id;
		Npc.Name = Def.Name;
		Npc.Role = Def.Role;
		Npc.bNamed = true;
		const FSimNpcArchetype* Archetype = Rules.FindArchetype(Def.Archetype);
		FromArchetype(Archetype, Npc, Rng);
		RollPersonality(Rules, Archetype, &Def.Personality, Npc, Rng);
		Npc.Attitude = FMath::Clamp(Def.Attitude, -100, 100);
		Npc.Dialogue = Def.Dialogue;
		Npc.bKnowsSecrets = Def.KnowsSecrets < 0 ? Npc.bKnowsSecrets : Def.KnowsSecrets > 0;
		Npc.Fight = Def.Fight.IsNone() ? Npc.Fight : Def.Fight;
		Npc.bGuardsSecret = Def.bGuardsSecret;
		Npc.ExposedFlag = Def.ExposedFlag;
		Npc.HomeLocation = Def.Location;
		for (const FName Tag : Def.Tags)
		{
			Npc.Tags.AddUnique(Tag);
		}
		return Npc;
	}

	int32 CheckDC(const FSimNpcRules& Rules, const FSimNpc& Npc, const FSimNpcCheck& Check, bool bAttitudeCounts)
	{
		int32 DC = Check.DC;
		for (const TPair<FName, int32>& Weight : Check.Traits)
		{
			DC += Weight.Value * Npc.Trait(Weight.Key);
		}
		if (bAttitudeCounts && Rules.Bands.Num() > 0)
		{
			DC += Rules.Bands[Rules.BandIndexFor(Npc.Attitude)].DC;
		}
		for (const TPair<FName, int32>& Penalty : Check.Memory)
		{
			DC += Npc.Remembers(Penalty.Key) ? Penalty.Value : 0;
		}
		return FMath::Clamp(DC, 5, 30);
	}

	bool AtLeast(const FSimNpcRules& Rules, int32 Attitude, FName Band)
	{
		const int32 Index = Rules.BandIndex(Band);
		return Band.IsNone() || Index == INDEX_NONE || Rules.BandIndexFor(Attitude) >= Index;
	}

	bool ConditionsHold(const FSimNpcRules& Rules, const FSimNpc& Npc, const FSimNpcConditions& Conditions, const TArray<FName>& StoryFlags,
		const FSimStory* Story, const TArray<FName>* PartyBackgrounds)
	{
		if (Conditions.Backgrounds.Num() > 0
			&& (!PartyBackgrounds || !Conditions.Backgrounds.ContainsByPredicate([PartyBackgrounds](FName Each) { return PartyBackgrounds->Contains(Each); })))
		{
			return false;
		}
		if (!Story && (Conditions.Quests.Num() > 0 || Conditions.Steps.Num() > 0 || Conditions.Clues.Num() > 0 || Conditions.ClockMin.Num() > 0
			|| Conditions.ReputationMin.Num() > 0 || Conditions.Revealed.Num() > 0 || Conditions.HookMin.Num() > 0))
		{
			return false;
		}
		for (const TPair<FName, int32>& Pair : Conditions.ClockMin)
		{
			if (Story->ClockFilled(Pair.Key) < Pair.Value)
			{
				return false;
			}
		}
		for (const TPair<FName, int32>& Pair : Conditions.ReputationMin)
		{
			if (Story->ReputationWith(Pair.Key) < Pair.Value)
			{
				return false;
			}
		}
		for (const FName Clock : Conditions.Revealed)
		{
			if (!Story->IsRevealed(Clock))
			{
				return false;
			}
		}
		for (const TPair<FName, int32>& Pair : Conditions.HookMin)
		{
			if (Story->HookStage(Pair.Key) < Pair.Value)
			{
				return false;
			}
		}
		for (const TPair<FName, ESimQuestStatus>& Pair : Conditions.Quests)
		{
			if (Story->StatusOf(Pair.Key) != Pair.Value)
			{
				return false;
			}
		}
		for (const TPair<FName, FName>& Pair : Conditions.Steps)
		{
			if (Story->StepOf(Pair.Key) != Pair.Value)
			{
				return false;
			}
		}
		for (const TPair<FName, int32>& Pair : Conditions.Clues)
		{
			if (Story->CluesFor(Pair.Key) < Pair.Value)
			{
				return false;
			}
		}
		if (!AtLeast(Rules, Npc.Attitude, Conditions.MinAttitude))
		{
			return false;
		}
		if (!Conditions.MaxAttitude.IsNone() && Rules.BandIndex(Conditions.MaxAttitude) != INDEX_NONE
			&& Rules.BandIndexFor(Npc.Attitude) > Rules.BandIndex(Conditions.MaxAttitude))
		{
			return false;
		}
		for (const FName Flag : Conditions.Flags)
		{
			if (!StoryFlags.Contains(Flag))
			{
				return false;
			}
		}
		for (const FName Flag : Conditions.NotFlags)
		{
			if (StoryFlags.Contains(Flag))
			{
				return false;
			}
		}
		for (const FName What : Conditions.Memory)
		{
			if (!Npc.Remembers(What))
			{
				return false;
			}
		}
		for (const FName What : Conditions.NotMemory)
		{
			if (Npc.Remembers(What))
			{
				return false;
			}
		}
		return true;
	}

	int32 VerbCost(const FSimNpc& Npc, const FSimNpcVerbDef& Verb)
	{
		if (Verb.Service == FName(TEXT("room")))
		{
			return Verb.Cost + Npc.RoomPrice;
		}
		if (Verb.Service == FName(TEXT("healing")))
		{
			return Verb.Cost + Npc.HealPrice;
		}
		return Verb.Cost;
	}

	FString VerbBlocked(const FSimNpcRules& Rules, const FSimNpc& Npc, const FSimNpcVerbDef& Verb, int32 Day, int32 PartyCoin)
	{
		if (!Verb.Service.IsNone() && !Npc.Services.Contains(Verb.Service))
		{
			return TEXT("They don't offer that");
		}
		if (!AtLeast(Rules, Npc.Attitude, Verb.MinAttitude))
		{
			return FString::Printf(TEXT("They need to be at least %s"), *Verb.MinAttitude.ToString());
		}
		if (Verb.Limit == ESimVerbLimit::Once && Npc.VerbsUsed.Contains(Verb.Id))
		{
			return TEXT("Already done");
		}
		if (Verb.Limit == ESimVerbLimit::Daily)
		{
			const int32* Last = Npc.VerbDay.Find(Verb.Id);
			if (Last && *Last == Day)
			{
				return TEXT("Already tried today");
			}
		}
		if (VerbCost(Npc, Verb) > PartyCoin)
		{
			return FString::Printf(TEXT("Costs %d silver"), VerbCost(Npc, Verb));
		}
		return FString();
	}

	TArray<int32> AvailableOptions(const FSimNpcRules& Rules, const FSimNpc& Npc, const FSimDialogueNode& Node, const TArray<FName>& StoryFlags,
		const FSimStory* Story, const TArray<FName>* PartyBackgrounds)
	{
		TArray<int32> Out;
		for (int32 Index = 0; Index < Node.Options.Num(); ++Index)
		{
			const FSimDialogueOption& Option = Node.Options[Index];
			if (Option.bOnce && Npc.OptionsUsed.Contains(FString::Printf(TEXT("%s:%d"), *Node.Id.ToString(), Index)))
			{
				continue;
			}
			if (ConditionsHold(Rules, Npc, Option.Conditions, StoryFlags, Story, PartyBackgrounds))
			{
				Out.Add(Index);
			}
		}
		return Out;
	}

	bool IsEnd(FName Node)
	{
		return NpcIsEnd(Node);
	}

	FString DescribePersonality(const FSimNpcRules& Rules, const FSimNpc& Npc)
	{
		return DescribeTraits(Rules, Npc.Personality, TEXT("nothing out of the ordinary"));
	}

	FString DescribeTraits(const FSimNpcRules& Rules, const TMap<FName, int32>& Traits, const FString& Empty)
	{
		FString Out;
		for (const FSimNpcAxis& Axis : Rules.Axes)
		{
			const int32* Found = Traits.Find(Axis.Id);
			const int32 Value = Found ? *Found : 0;
			if (FMath::Abs(Value) >= 2)
			{
				Out += (Out.IsEmpty() ? TEXT("") : TEXT(", ")) + (Value > 0 ? Axis.High : Axis.Low);
			}
		}
		return Out.IsEmpty() ? Empty : Out;
	}

	TMap<FName, int32> RollPersonality(const FSimNpcRules& Rules, FSimRng& Rng)
	{
		TMap<FName, int32> Traits;
		for (const FSimNpcAxis& Axis : Rules.Axes)
		{
			const int32 Sum = Rng.RangeInclusive(-3, 3) + Rng.RangeInclusive(-3, 3);
			// Halved toward zero: -3..3, with 0 the most likely and 3 either way about 1 in 16.
			Traits.Add(Axis.Id, Sum / 2);
		}
		return Traits;
	}

	void RollHeroPersonalities(const FSimNpcRules& Rules, FSimPartyState& Party)
	{
		for (FSimHeroState& Hero : Party.Heroes)
		{
			if (Hero.Personality.Num() > 0)
			{
				continue;
			}
			// Stream 7000 + the template's hash: the hero's own roll, whoever else is in the party.
			FSimRng Rng(Party.Seed, HeroPersonalityStream + FCrc::StrCrc32(*Hero.TemplateId.ToString().ToLower()));
			Hero.Personality = RollPersonality(Rules, Rng);
		}
	}

	bool SetHeroTrait(const FSimNpcRules& Rules, FSimHeroState& Hero, FName Axis, int32 Value)
	{
		if (!Rules.FindAxis(Axis))
		{
			return false;
		}
		Hero.Personality.Add(Axis, FMath::Clamp(Value, -3, 3));
		return true;
	}

	FName RollBackground(const FSimNpcRules& Rules, FName Class, FSimRng& Rng)
	{
		int32 Total = 0;
		TArray<int32> Weights;
		for (const FSimHeroBackground& Background : Rules.Backgrounds)
		{
			const int32 Weight = Background.Weight * (!Class.IsNone() && Background.Classes.Contains(Class) ? 3 : 1);
			Weights.Add(Weight);
			Total += Weight;
		}
		if (Total <= 0)
		{
			return NAME_None;
		}
		int32 Roll = Rng.RangeInclusive(0, Total - 1);
		for (int32 Index = 0; Index < Weights.Num(); ++Index)
		{
			if (Roll < Weights[Index])
			{
				return Rules.Backgrounds[Index].Id;
			}
			Roll -= Weights[Index];
		}
		return Rules.Backgrounds.Last().Id;
	}

	void RollHeroBackgrounds(const FSimNpcRules& Rules, FSimPartyState& Party, const FSimContent* Content)
	{
		for (FSimHeroState& Hero : Party.Heroes)
		{
			if (!Hero.Background.IsNone())
			{
				continue;
			}
			const FSimUnitTemplate* Template = Content ? Content->FindUnit(Hero.TemplateId) : nullptr;
			FSimRng Rng(Party.Seed, HeroBackgroundStream + FCrc::StrCrc32(*Hero.TemplateId.ToString().ToLower()));
			Hero.Background = RollBackground(Rules, Template ? Template->Class : NAME_None, Rng);
		}
	}

	bool SetHeroBackground(const FSimNpcRules& Rules, FSimHeroState& Hero, FName Background)
	{
		if (!Rules.FindBackground(Background))
		{
			return false;
		}
		Hero.Background = Background;
		return true;
	}

	TArray<FName> PartyBackgrounds(const FSimPartyState& Party)
	{
		TArray<FName> Out;
		for (const FSimHeroState& Hero : Party.Heroes)
		{
			if (Hero.IsAlive() && !Hero.Background.IsNone())
			{
				Out.AddUnique(Hero.Background);
			}
		}
		return Out;
	}

	TArray<FName> PartyBackgroundTags(const FSimNpcRules& Rules, const FSimPartyState& Party)
	{
		TArray<FName> Out;
		for (const FName Id : PartyBackgrounds(Party))
		{
			if (const FSimHeroBackground* Background = Rules.FindBackground(Id))
			{
				for (const FName Tag : Background->Tags)
				{
					Out.AddUnique(Tag);
				}
			}
		}
		return Out;
	}

	TArray<FSimHookHero> HookHeroes(const FSimNpcRules& Rules, const FSimPartyState& Party)
	{
		TArray<FSimHookHero> Out;
		for (const FSimHeroState& Hero : Party.Heroes)
		{
			if (!Hero.IsAlive())
			{
				continue;
			}
			FSimHookHero& Each = Out.AddDefaulted_GetRef();
			Each.Hero = Hero.TemplateId;
			Each.Name = Hero.Name;
			Each.Background = Hero.Background;
			if (const FSimHeroBackground* Background = Rules.FindBackground(Hero.Background))
			{
				Each.Tags = Background->Tags;
			}
		}
		return Out;
	}

	FString BackgroundName(const FSimNpcRules& Rules, FName Background)
	{
		const FSimHeroBackground* Found = Rules.FindBackground(Background);
		return Found ? Found->Name : (Background.IsNone() ? FString() : Background.ToString());
	}
}
