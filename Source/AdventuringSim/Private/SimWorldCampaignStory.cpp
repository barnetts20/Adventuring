// Adventuring - headless rules core.
//
// FSimWorldCampaign's story layer (SimStory): quest actions, clues, objectives, rewards and history events. The hooks
// that call it sit in SimWorldCampaign.cpp, at the points that already log.

#include "SimWorldCampaign.h"

namespace
{
	/** Chained step changes one update may make (a step whose objectives are already met moves straight on). */
	constexpr int32 StoryMaxChain = 16;
	constexpr uint64 StoryRoleStream = 6000;
	/** Faction turns: the daily clock rolls. */
	constexpr uint64 StoryTurnStream = 6100;
	/** Danger tiers a zone can have after portents. */
	constexpr int32 StoryMaxDanger = 10;
}

void FSimWorldCampaign::LogLines(const TArray<FString>& Lines)
{
	for (const FString& Line : Lines)
	{
		AddLog(Line);
	}
}

void FSimWorldCampaign::AddStoryEvent(ESimStoryEventType Type, const FString& Text, FName Quest, int32 Npc, int32 Value, const TArray<FString>& Heroes)
{
	FSimStoryEvent& Event = Story.Events.AddDefaulted_GetRef();
	Event.Day = Clock.Day;
	Event.Hour = Clock.Hour;
	Event.Zone = Zone;
	Event.Type = Type;
	Event.Heroes = Heroes;
	Event.Npc = Npc;
	Event.Quest = Quest;
	Event.Value = Value;
	Event.Text = Text;
	++Revision;
}

int32 FSimWorldCampaign::RoleNpc(FName Quest, FName Role) const
{
	const FSimQuestDef* Def = StoryRules.FindQuest(Quest);
	const FSimQuestRole* RoleDef = Def ? Def->FindRole(Role) : nullptr;
	const FSimQuestState* State = Story.FindQuest(Quest);
	const int32* Bound = State ? State->Bindings.Find(Role) : nullptr;
	return RoleDef && RoleDef->Kind == ESimRoleKind::Npc && Bound && Npcs.IsValidIndex(*Bound) ? *Bound : INDEX_NONE;
}

int32 FSimWorldCampaign::RoleZone(FName Quest, FName Role) const
{
	const FSimQuestDef* Def = StoryRules.FindQuest(Quest);
	const FSimQuestRole* RoleDef = Def ? Def->FindRole(Role) : nullptr;
	const FSimQuestState* State = Story.FindQuest(Quest);
	const int32* Bound = State ? State->Bindings.Find(Role) : nullptr;
	if (!RoleDef || !Bound)
	{
		return INDEX_NONE;
	}
	if (RoleDef->Kind == ESimRoleKind::Npc)
	{
		return Npcs.IsValidIndex(*Bound) ? Npcs[*Bound].Zone : INDEX_NONE;
	}
	return World.Zones.IsValidIndex(*Bound) ? *Bound : INDEX_NONE;
}

FString FSimWorldCampaign::QuestText(FName Quest, const FString& Text) const
{
	FString Out = Text;
	const FSimQuestDef* Def = StoryRules.FindQuest(Quest);
	if (!Def || !Out.Contains(TEXT("{")))
	{
		return Out;
	}
	Out.ReplaceInline(TEXT("{title}"), *Def->Title);
	for (const FSimQuestRole& Role : Def->Roles)
	{
		const FString Slot = FString::Printf(TEXT("{%s}"), *Role.Id.ToString());
		if (!Out.Contains(Slot))
		{
			continue;
		}
		const int32 Npc = RoleNpc(Quest, Role.Id);
		const int32 ZoneIndex = RoleZone(Quest, Role.Id);
		if (Npc != INDEX_NONE)
		{
			Out.ReplaceInline(*Slot, *Npcs[Npc].Name);
		}
		else if (ZoneIndex != INDEX_NONE)
		{
			Out.ReplaceInline(*Slot, *World.Zones[ZoneIndex].Name);
		}
	}
	return Out;
}

bool FSimWorldCampaign::BindRoles(const FSimQuestDef& Def, FSimQuestState& State, FString& OutError)
{
	if (State.Bindings.Num() > 0)
	{
		return true;
	}
	return BindRoleList(Def.Roles, Def.Id, State.Bindings, OutError);
}

bool FSimWorldCampaign::BindRoleList(const TArray<FSimQuestRole>& Roles, FName Owner, TMap<FName, int32>& OutBound, FString& OutError) const
{
	const auto FindRole = [&Roles](FName Id) { return Roles.FindByPredicate([Id](const FSimQuestRole& Role) { return Role.Id == Id; }); };
	TMap<FName, int32> Bound;
	// NPCs and zone kinds first; then zones of other roles.
	for (const FSimQuestRole& Role : Roles)
	{
		if (Role.Kind == ESimRoleKind::Npc)
		{
			const int32 Index = Npcs.IndexOfByPredicate([&Role](const FSimNpc& Npc) { return Npc.bNamed && Npc.Id == Role.Npc; });
			if (Index == INDEX_NONE || !World.Zones.IsValidIndex(Npcs[Index].Zone))
			{
				OutError = FString::Printf(TEXT("%s isn't in this world"), *Role.Npc.ToString());
				return false;
			}
			Bound.Add(Role.Id, Index);
		}
		else if (World.Zones.IsValidIndex(Role.Zone) && !World.Zones[Role.Zone].bSecret)
		{
			// Cast by the generator on this world.
			Bound.Add(Role.Id, Role.Zone);
		}
		else if (Role.ZoneKinds.Num() > 0)
		{
			TArray<int32> Candidates;
			for (int32 Index = 0; Index < World.Zones.Num(); ++Index)
			{
				if (!World.Zones[Index].bSecret && Role.ZoneKinds.Contains(World.Zones[Index].Kind))
				{
					Candidates.Add(Index);
				}
			}
			if (Candidates.Num() == 0)
			{
				OutError = FString::Printf(TEXT("no zone fits role '%s'"), *Role.Id.ToString());
				return false;
			}
			// From the campaign's seed and the owner and role, so the same campaign always picks the same zone.
			FSimRng Rng(CampaignSeed, StoryRoleStream + GetTypeHash(Owner) + 31 * GetTypeHash(Role.Id));
			Bound.Add(Role.Id, Candidates[Rng.RangeInclusive(0, Candidates.Num() - 1)]);
		}
	}
	for (int32 Pass = 0; Pass < Roles.Num(); ++Pass)
	{
		for (const FSimQuestRole& Role : Roles)
		{
			const int32* Other = Role.ZoneOf.IsNone() || Bound.Contains(Role.Id) ? nullptr : Bound.Find(Role.ZoneOf);
			const FSimQuestRole* OtherDef = Other ? FindRole(Role.ZoneOf) : nullptr;
			if (Other && OtherDef)
			{
				Bound.Add(Role.Id, OtherDef->Kind == ESimRoleKind::Npc ? Npcs[*Other].Zone : *Other);
			}
		}
	}
	for (const FSimQuestRole& Role : Roles)
	{
		if (!Bound.Contains(Role.Id))
		{
			OutError = FString::Printf(TEXT("role '%s' can't be bound"), *Role.Id.ToString());
			return false;
		}
	}
	OutBound = Bound;
	return true;
}

bool FSimWorldCampaign::QuestAction(FName Quest, FName Do, TArray<FString>& OutLines)
{
	const FSimQuestDef* Def = StoryRules.FindQuest(Quest);
	if (!Def)
	{
		AddLog(FString::Printf(TEXT("Error: unknown quest '%s'"), *Quest.ToString()), true);
		return false;
	}
	FSimQuestState* Found = Story.FindQuest(Quest);
	if (!Found)
	{
		Found = &Story.Quests.AddDefaulted_GetRef();
		Found->Quest = Quest;
	}
	FSimQuestState& State = *Found;
	const FString Action = Do.ToString();
	bool bChanged = false;
	if (Action == TEXT("offer") || Action == TEXT("start"))
	{
		const bool bStart = Action == TEXT("start");
		if (State.Status != ESimQuestStatus::None && !(bStart && State.Status == ESimQuestStatus::Offered))
		{
			return false;
		}
		FString Error;
		if (!BindRoles(*Def, State, Error))
		{
			AddLog(FString::Printf(TEXT("Error: quest '%s' can't start: %s"), *Quest.ToString(), *Error), true);
			return false;
		}
		if (State.Status == ESimQuestStatus::None)
		{
			State.DayOffered = Clock.Day;
		}
		if (!bStart)
		{
			State.Status = ESimQuestStatus::Offered;
			OutLines.Add(FString::Printf(TEXT("Quest offered: %s"), *QuestText(Quest, Def->Title)));
			AddStoryEvent(ESimStoryEventType::QuestOffered, QuestText(Quest, Def->Title), Quest, RoleNpc(Quest, FName(TEXT("giver"))));
			return true;
		}
		State.Status = ESimQuestStatus::Active;
		State.DayStarted = Clock.Day;
		State.DeadlineDay = Def->DeadlineDays > 0 ? Clock.Day + Def->DeadlineDays : 0;
		OutLines.Add(FString::Printf(TEXT("New quest: %s"), *QuestText(Quest, Def->Title)));
		AddStoryEvent(ESimStoryEventType::QuestStarted, QuestText(Quest, Def->Title), Quest, RoleNpc(Quest, FName(TEXT("giver"))));
		if (Def->Steps.Num() > 0)
		{
			EnterStep(*Def, State, Def->Steps[0].Id, OutLines);
		}
		// Flags set before the quest began still count as clues.
		for (const FName Flag : TArray<FName>(StoryFlags))
		{
			StoryOnFlag(Flag, OutLines);
		}
		bChanged = true;
	}
	else if (Action.StartsWith(TEXT("step:")))
	{
		const FName StepId(*Action.Mid(5));
		if (State.Status != ESimQuestStatus::Active || State.Step == StepId || !Def->FindStep(StepId))
		{
			return false;
		}
		EnterStep(*Def, State, StepId, OutLines);
		bChanged = true;
	}
	else if (Action.StartsWith(TEXT("end:")))
	{
		const FSimQuestOutcome* Outcome = Def->FindOutcome(FName(*Action.Mid(4)));
		if (!State.IsOpen() || !Outcome)
		{
			return false;
		}
		EndQuest(*Def, State, Outcome->Id, Outcome->bFailed ? ESimQuestStatus::Failed : ESimQuestStatus::Done, OutLines);
		bChanged = true;
	}
	else if (Action == TEXT("fail") || Action == TEXT("abandon"))
	{
		if (!State.IsOpen())
		{
			return false;
		}
		EndQuest(*Def, State, NAME_None, Action == TEXT("fail") ? ESimQuestStatus::Failed : ESimQuestStatus::Abandoned, OutLines);
		bChanged = true;
	}
	if (bChanged)
	{
		UpdateQuests();
	}
	return bChanged;
}

void FSimWorldCampaign::EnterStep(const FSimQuestDef& Def, FSimQuestState& State, FName StepId, TArray<FString>& OutLines)
{
	const FSimQuestStep* Step = Def.FindStep(StepId);
	if (!Step)
	{
		return;
	}
	const bool bFirst = State.Step.IsNone();
	State.Step = StepId;
	State.Progress.Init(0, Step->Objectives.Num());
	OutLines.Add(FString::Printf(TEXT("Journal: %s"), *QuestText(Def.Id, Step->Text)));
	if (!bFirst)
	{
		AddStoryEvent(ESimStoryEventType::QuestStep, QuestText(Def.Id, Step->Text), Def.Id);
	}
	for (const FName Flag : Step->Flags)
	{
		SetStoryFlag(Flag);
	}
	++Revision;
}

void FSimWorldCampaign::EndQuest(const FSimQuestDef& Def, FSimQuestState& State, FName OutcomeId, ESimQuestStatus Status, TArray<FString>& OutLines)
{
	State.Status = Status;
	State.Outcome = OutcomeId;
	State.DayEnded = Clock.Day;
	const FSimQuestOutcome* Outcome = Def.FindOutcome(OutcomeId);
	const FString Title = QuestText(Def.Id, Def.Title);
	const FString Text = Outcome ? QuestText(Def.Id, Outcome->Text) : FString();
	const TCHAR* Verb = Status == ESimQuestStatus::Done ? TEXT("Quest done") : (Status == ESimQuestStatus::Failed ? TEXT("Quest failed") : TEXT("Quest abandoned"));
	OutLines.Add(Text.IsEmpty() ? FString::Printf(TEXT("%s: %s"), Verb, *Title) : FString::Printf(TEXT("%s: %s. %s"), Verb, *Title, *Text));
	AddStoryEvent(Status == ESimQuestStatus::Done ? ESimStoryEventType::QuestEnded : ESimStoryEventType::QuestFailed,
		Text.IsEmpty() ? Title : FString::Printf(TEXT("%s: %s"), *Title, *Text), Def.Id);
	if (Outcome)
	{
		for (const FName Flag : Outcome->Flags)
		{
			SetStoryFlag(Flag);
		}
		FSimRewardSpec Reward = Outcome->Reward;
		if (Reward.bRank)
		{
			const FSimRewardSpec Rank = SimStory::RankReward(Def.Rank);
			Reward.Coin += Rank.Coin;
			if (!Reward.HasItems())
			{
				Reward.Pick = Rank.Pick;
				Reward.Packs = Rank.Packs;
				Reward.Band = Rank.Band;
			}
			Reward.bRank = false;
		}
		if (!Reward.IsEmpty())
		{
			GrantReward(Reward, Def.Id, Title, OutLines);
		}
		for (const TPair<FName, int32>& Pair : Outcome->Reputation)
		{
			ChangeReputation(Pair.Key, Pair.Value, OutLines);
		}
		for (const TPair<FName, int32>& Pair : Outcome->Clocks)
		{
			AdvanceClock(Pair.Key, Pair.Value, OutLines);
		}
	}
	++Revision;
}

void FSimWorldCampaign::GrantReward(const FSimRewardSpec& Reward, FName Quest, const FString& Why, TArray<FString>& OutLines)
{
	if (Reward.Coin != 0)
	{
		Coin = FMath::Max(0, Coin + Reward.Coin);
	}
	if (Reward.HasItems())
	{
		FSimRewardGrant& Grant = Story.Rewards.AddDefaulted_GetRef();
		Grant.Reward = Reward;
		Grant.Reward.Coin = 0;
		Grant.Quest = Quest;
		Grant.Why = Why;
		Grant.Day = Clock.Day;
	}
	OutLines.Add(FString::Printf(TEXT("Reward: %s"), *Reward.Describe()));
	AddStoryEvent(ESimStoryEventType::RewardGained, Reward.Describe(), Quest, INDEX_NONE, Reward.Coin);
}

bool FSimWorldCampaign::FindClue(FName Clue, TArray<FString>& OutLines)
{
	const FSimQuestDef* Def = StoryRules.QuestOfClue(Clue);
	const FSimQuestClue* ClueDef = Def ? Def->FindClue(Clue) : nullptr;
	if (!ClueDef || Story.HasClue(Clue))
	{
		return false;
	}
	Story.Clues.Add(Clue);
	Story.ConclusionClues.FindOrAdd(ClueDef->Conclusion)++;
	const FString Text = QuestText(Def->Id, ClueDef->Text);
	OutLines.Add(FString::Printf(TEXT("Clue: %s"), *Text));
	AddStoryEvent(ESimStoryEventType::ClueFound, Text, Def->Id, INDEX_NONE, Story.CluesFor(ClueDef->Conclusion));
	StoryRevealCheck(Clue, NAME_None, INDEX_NONE, INDEX_NONE, OutLines);
	UpdateQuests();
	return true;
}

void FSimWorldCampaign::SetStoryFlag(FName Flag)
{
	if (Flag.IsNone() || StoryFlags.Contains(Flag))
	{
		return;
	}
	StoryFlags.Add(Flag);
	AddLog(FString::Printf(TEXT("Story flag: %s"), *Flag.ToString()), true);
	TArray<FString> Lines;
	StoryOnFlag(Flag, Lines);
	StoryRevealCheck(NAME_None, Flag, INDEX_NONE, INDEX_NONE, Lines);
	LogLines(Lines);
	UpdateQuests();
}

void FSimWorldCampaign::StoryOnFlag(FName Flag, TArray<FString>& OutLines)
{
	for (const FSimQuestDef& Def : StoryRules.Quests)
	{
		if (!Story.FindQuest(Def.Id) || !Story.FindQuest(Def.Id)->IsOpen())
		{
			continue;
		}
		for (const FSimQuestConclusion& Conclusion : Def.Conclusions)
		{
			for (const FSimQuestClue& Clue : Conclusion.Clues)
			{
				if (Clue.Flag == Flag)
				{
					FindClue(Clue.Id, OutLines);
				}
			}
		}
	}
}

void FSimWorldCampaign::StoryOnSearch(TArray<FString>& OutLines)
{
	const FSimArea* Area = CurrentArea();
	for (const FSimQuestDef& Def : StoryRules.Quests)
	{
		const FSimQuestState* State = Story.FindQuest(Def.Id);
		if (!State || !State->IsOpen() || !Area)
		{
			continue;
		}
		for (const FSimQuestConclusion& Conclusion : Def.Conclusions)
		{
			for (const FSimQuestClue& Clue : Conclusion.Clues)
			{
				if (Clue.SearchRole.IsNone() || RoleZone(Def.Id, Clue.SearchRole) != Zone)
				{
					continue;
				}
				const int32 Npc = RoleNpc(Def.Id, Clue.SearchRole);
				const int32 Place = !Clue.SearchAt.IsNone() ? Area->Find(Clue.SearchAt) : (Npc != INDEX_NONE ? Npcs[Npc].Location : INDEX_NONE);
				if (Place == Location)
				{
					FindClue(Clue.Id, OutLines);
				}
			}
		}
	}
}

void FSimWorldCampaign::StoryOnRumor(const FSimNpc& Npc, TArray<FString>& OutLines)
{
	StoryRevealCheck(NAME_None, NAME_None, Npc.Zone, INDEX_NONE, OutLines);
	for (const FSimQuestDef& Def : StoryRules.Quests)
	{
		const FSimQuestState* State = Story.FindQuest(Def.Id);
		if (!State || !State->IsOpen())
		{
			continue;
		}
		for (const FSimQuestConclusion& Conclusion : Def.Conclusions)
		{
			for (const FSimQuestClue& Clue : Conclusion.Clues)
			{
				// One clue per rumour told.
				if (!Clue.RumorRole.IsNone() && !Story.HasClue(Clue.Id) && RoleZone(Def.Id, Clue.RumorRole) == Npc.Zone && FindClue(Clue.Id, OutLines))
				{
					return;
				}
			}
		}
	}
}

void FSimWorldCampaign::StoryNotify(ESimObjectiveKind Kind, int32 Target)
{
	if (Kind == ESimObjectiveKind::Reach)
	{
		// Scouting: reaching a clock's zone shows what is brewing there.
		TArray<FString> Lines;
		StoryRevealCheck(NAME_None, NAME_None, INDEX_NONE, Target, Lines);
		LogLines(Lines);
	}
	bool bAny = false;
	for (FSimQuestState& State : Story.Quests)
	{
		const FSimQuestDef* Def = StoryRules.FindQuest(State.Quest);
		const FSimQuestStep* Step = Def && State.Status == ESimQuestStatus::Active ? Def->FindStep(State.Step) : nullptr;
		if (!Step)
		{
			continue;
		}
		for (int32 Index = 0; Index < Step->Objectives.Num() && Index < State.Progress.Num(); ++Index)
		{
			const FSimQuestObjective& Goal = Step->Objectives[Index];
			if (Goal.Kind != Kind)
			{
				continue;
			}
			const int32 Bound = Kind == ESimObjectiveKind::Reach ? RoleZone(State.Quest, Goal.Target) : RoleNpc(State.Quest, Goal.Target);
			if (Bound != INDEX_NONE && Bound == Target)
			{
				State.Progress[Index]++;
				bAny = true;
			}
		}
	}
	if (bAny)
	{
		UpdateQuests();
	}
}

void FSimWorldCampaign::StoryNotifyWin(FName Scenario)
{
	const FString Name = Scenario.ToString();
	bool bAny = false;
	for (FSimQuestState& State : Story.Quests)
	{
		const FSimQuestDef* Def = StoryRules.FindQuest(State.Quest);
		const FSimQuestStep* Step = Def && State.Status == ESimQuestStatus::Active ? Def->FindStep(State.Step) : nullptr;
		if (!Step)
		{
			continue;
		}
		for (int32 Index = 0; Index < Step->Objectives.Num() && Index < State.Progress.Num(); ++Index)
		{
			const FSimQuestObjective& Goal = Step->Objectives[Index];
			const FString Family = Goal.Target.ToString();
			if (Goal.Kind == ESimObjectiveKind::Win && (Name == Family || Name.StartsWith(Family + TEXT("_l"))))
			{
				State.Progress[Index]++;
				bAny = true;
			}
		}
	}
	if (bAny)
	{
		UpdateQuests();
	}
}

bool FSimWorldCampaign::ObjectiveProgress(const FSimQuestState& State, int32 Index, int32& OutHave, int32& OutNeed) const
{
	OutHave = 0;
	OutNeed = 1;
	const FSimQuestDef* Def = StoryRules.FindQuest(State.Quest);
	const FSimQuestStep* Step = Def ? Def->FindStep(State.Step) : nullptr;
	if (!Step || !Step->Objectives.IsValidIndex(Index))
	{
		return false;
	}
	const FSimQuestObjective& Goal = Step->Objectives[Index];
	const int32 Counted = State.Progress.IsValidIndex(Index) ? State.Progress[Index] : 0;
	OutNeed = Goal.Count;
	switch (Goal.Kind)
	{
	case ESimObjectiveKind::Flag:
		OutNeed = 1;
		OutHave = StoryFlags.Contains(Goal.Target) ? 1 : 0;
		break;
	case ESimObjectiveKind::Talk:
	case ESimObjectiveKind::Win:
	case ESimObjectiveKind::Defeat:
		OutHave = Counted;
		break;
	case ESimObjectiveKind::Reach:
		// Getting there, or being there already.
		OutNeed = 1;
		OutHave = Counted > 0 || (Zone != INDEX_NONE && Zone == RoleZone(State.Quest, Goal.Target) && Phase != ESimCampaignPhase::OnMap
			&& Phase != ESimCampaignPhase::Travelling) ? 1 : 0;
		break;
	case ESimObjectiveKind::Clear:
	{
		OutNeed = 1;
		const FSimZoneState* ZoneState = ZoneStates.Find(RoleZone(State.Quest, Goal.Target));
		OutHave = ZoneState && ZoneState->bDungeonDone ? 1 : 0;
		break;
	}
	case ESimObjectiveKind::Learn:
		OutHave = Story.CluesFor(Goal.Target);
		break;
	case ESimObjectiveKind::Coin:
		OutHave = Coin;
		break;
	default:
		break;
	}
	OutHave = FMath::Min(OutHave, OutNeed);
	return OutHave >= OutNeed;
}

FString FSimWorldCampaign::ObjectiveText(FName Quest, const FSimQuestObjective& Goal) const
{
	if (!Goal.Text.IsEmpty())
	{
		return QuestText(Quest, Goal.Text);
	}
	const FString Role = FString::Printf(TEXT("{%s}"), *Goal.Target.ToString());
	switch (Goal.Kind)
	{
	case ESimObjectiveKind::Talk: return QuestText(Quest, TEXT("Talk to ") + Role);
	case ESimObjectiveKind::Reach: return QuestText(Quest, TEXT("Go to ") + Role);
	case ESimObjectiveKind::Clear: return QuestText(Quest, TEXT("Clear the dungeon in ") + Role);
	case ESimObjectiveKind::Defeat: return QuestText(Quest, TEXT("Defeat ") + Role);
	case ESimObjectiveKind::Win: return FString::Printf(TEXT("Win against %s"), *Goal.Target.ToString().Replace(TEXT("_"), TEXT(" ")));
	case ESimObjectiveKind::Coin: return FString::Printf(TEXT("Hand over %d silver"), Goal.Count);
	case ESimObjectiveKind::Learn:
	{
		const FSimQuestDef* Def = StoryRules.FindQuest(Quest);
		const FSimQuestConclusion* Conclusion = Def ? Def->FindConclusion(Goal.Target) : nullptr;
		return FString::Printf(TEXT("Find clues (%d)"), Goal.Count) + (Conclusion ? FString::Printf(TEXT(": %s?"), *QuestText(Quest, Conclusion->Text)) : FString());
	}
	default: return Goal.Target.ToString().Replace(TEXT("_"), TEXT(" "));
	}
}

void FSimWorldCampaign::UpdateQuests()
{
	if (bUpdatingQuests || !StoryRules.IsLoaded())
	{
		return;
	}
	TGuardValue<bool> Guard(bUpdatingQuests, true);
	TArray<FString> Lines;
	for (int32 Chain = 0; Chain < StoryMaxChain; ++Chain)
	{
		bool bMoved = false;
		for (int32 QuestIndex = 0; QuestIndex < Story.Quests.Num(); ++QuestIndex)
		{
			FSimQuestState& State = Story.Quests[QuestIndex];
			const FSimQuestDef* Def = StoryRules.FindQuest(State.Quest);
			if (!Def || State.Status != ESimQuestStatus::Active)
			{
				continue;
			}
			if (State.DeadlineDay > 0 && Clock.Day > State.DeadlineDay)
			{
				const FSimQuestOutcome* Late = Def->FindOutcome(Def->DeadlineOutcome);
				EndQuest(*Def, State, Late ? Late->Id : NAME_None, ESimQuestStatus::Failed, Lines);
				bMoved = true;
				continue;
			}
			const FSimQuestStep* Step = Def->FindStep(State.Step);
			if (!Step || Step->Next.IsNone() || Step->Objectives.Num() == 0)
			{
				continue;
			}
			int32 Met = 0;
			for (int32 Index = 0; Index < Step->Objectives.Num(); ++Index)
			{
				int32 Have = 0;
				int32 Need = 0;
				Met += ObjectiveProgress(State, Index, Have, Need) ? 1 : 0;
			}
			if (Step->bAny ? Met == 0 : Met < Step->Objectives.Num())
			{
				continue;
			}
			// Done: silver handed over, then on to the next step or the ending.
			for (const FSimQuestObjective& Goal : Step->Objectives)
			{
				if (Goal.Kind == ESimObjectiveKind::Coin && Coin >= Goal.Count)
				{
					Coin -= Goal.Count;
					Lines.Add(FString::Printf(TEXT("Handed over %d silver"), Goal.Count));
				}
			}
			if (Def->FindStep(Step->Next))
			{
				EnterStep(*Def, State, Step->Next, Lines);
			}
			else if (const FSimQuestOutcome* Outcome = Def->FindOutcome(Step->Next))
			{
				EndQuest(*Def, State, Outcome->Id, Outcome->bFailed ? ESimQuestStatus::Failed : ESimQuestStatus::Done, Lines);
			}
			bMoved = true;
		}
		if (!bMoved)
		{
			break;
		}
	}
	LogLines(Lines);
}

// ---- Step 2: factions, threat clocks, hooks ----

namespace
{
	/** A role's bound index and kind among a role list, or INDEX_NONE. */
	int32 StoryBound(const TArray<FSimQuestRole>& Roles, const TMap<FName, int32>& Bound, FName Role, ESimRoleKind& OutKind)
	{
		const FSimQuestRole* Def = Roles.FindByPredicate([Role](const FSimQuestRole& Each) { return Each.Id == Role; });
		const int32* Index = Bound.Find(Role);
		OutKind = Def ? Def->Kind : ESimRoleKind::Zone;
		return Def && Index ? *Index : INDEX_NONE;
	}
}

int32 FSimWorldCampaign::ClockRoleNpc(FName ClockId, FName Role) const
{
	const FSimClockDef* Def = StoryRules.FindClock(ClockId);
	const FSimClockState* State = Story.FindClock(ClockId);
	ESimRoleKind Kind = ESimRoleKind::Zone;
	const int32 Index = Def && State ? StoryBound(Def->Roles, State->Bindings, Role, Kind) : INDEX_NONE;
	return Kind == ESimRoleKind::Npc && Npcs.IsValidIndex(Index) ? Index : INDEX_NONE;
}

int32 FSimWorldCampaign::ClockRoleZone(FName ClockId, FName Role) const
{
	const FSimClockDef* Def = StoryRules.FindClock(ClockId);
	const FSimClockState* State = Story.FindClock(ClockId);
	ESimRoleKind Kind = ESimRoleKind::Zone;
	const int32 Index = Def && State ? StoryBound(Def->Roles, State->Bindings, Role, Kind) : INDEX_NONE;
	if (Kind == ESimRoleKind::Npc)
	{
		return Npcs.IsValidIndex(Index) ? Npcs[Index].Zone : INDEX_NONE;
	}
	return World.Zones.IsValidIndex(Index) ? Index : INDEX_NONE;
}

FString FSimWorldCampaign::ClockText(FName ClockId, const FString& Text) const
{
	FString Out = Text;
	const FSimClockDef* Def = StoryRules.FindClock(ClockId);
	if (!Def || !Out.Contains(TEXT("{")))
	{
		return Out;
	}
	for (const FSimQuestRole& Role : Def->Roles)
	{
		const FString Slot = FString::Printf(TEXT("{%s}"), *Role.Id.ToString());
		const int32 Npc = ClockRoleNpc(ClockId, Role.Id);
		const int32 ZoneIndex = ClockRoleZone(ClockId, Role.Id);
		if (Npc != INDEX_NONE)
		{
			Out.ReplaceInline(*Slot, *Npcs[Npc].Name);
		}
		else if (ZoneIndex != INDEX_NONE)
		{
			Out.ReplaceInline(*Slot, *World.Zones[ZoneIndex].Name);
		}
	}
	return Out;
}

bool FSimWorldCampaign::IsFactionMember(FName Faction, const FSimNpc& Npc) const
{
	const FSimFactionDef* Def = StoryRules.FindFaction(Faction);
	if (!Def)
	{
		return false;
	}
	if (Npc.bNamed && Def->MemberNpcs.Contains(Npc.Id))
	{
		return true;
	}
	return Def->MemberTags.ContainsByPredicate([&Npc](FName Tag) { return Npc.Tags.Contains(Tag); });
}

void FSimWorldCampaign::StartStory()
{
	Story.Rng.Seed(CampaignSeed, StoryTurnStream);
	for (const FSimHeroHookDef& Def : StoryRules.HeroHooks)
	{
		Story.HookOwners.Add({ Def.Quest, Def.Hero, Def.HeroName, false });
	}
	for (const FSimFactionDef& Def : StoryRules.Factions)
	{
		Story.Reputation.Add(Def.Id, FMath::Clamp(Def.Start, -100, 100));
	}
	for (const FSimClockDef& Def : StoryRules.Clocks)
	{
		FSimClockState& State = Story.Clocks.AddDefaulted_GetRef();
		State.Clock = Def.Id;
		FString Error;
		if (!BindRoleList(Def.Roles, Def.Id, State.Bindings, Error))
		{
			// A clock whose people or places this world lacks stays still (and hidden).
			AddLog(FString::Printf(TEXT("Clock %s sleeps: %s"), *Def.Id.ToString(), *Error), true);
			State.bStopped = true;
			continue;
		}
		if (Def.bStartRevealed)
		{
			TArray<FString> Lines;
			RevealClock(Def.Id, Lines);
			LogLines(Lines);
		}
	}
}

bool FSimWorldCampaign::RevealClock(FName ClockId, TArray<FString>& OutLines)
{
	const FSimClockDef* Def = StoryRules.FindClock(ClockId);
	FSimClockState* State = Story.FindClock(ClockId);
	if (!Def || !State || State->bRevealed || State->Bindings.Num() < Def->Roles.Num())
	{
		return false;
	}
	State->bRevealed = true;
	const FString Name = ClockText(ClockId, Def->Name);
	OutLines.Add(FString::Printf(TEXT("A threat comes to light: %s (%d of %d)"), *Name, State->Filled, Def->Segments));
	AddStoryEvent(ESimStoryEventType::ClockRevealed, Name, NAME_None, INDEX_NONE, State->Filled);
	return true;
}

bool FSimWorldCampaign::AdvanceClock(FName ClockId, int32 Amount, TArray<FString>& OutLines)
{
	const FSimClockDef* Def = StoryRules.FindClock(ClockId);
	FSimClockState* State = Story.FindClock(ClockId);
	if (!Def || !State || Amount == 0 || State->bDoom || State->bStopped || State->Bindings.Num() < Def->Roles.Num())
	{
		return false;
	}
	const FString Name = ClockText(ClockId, Def->Name);
	if (Amount <= -Def->Segments)
	{
		State->bStopped = true;
		State->Filled = 0;
		OutLines.Add(FString::Printf(TEXT("%s is ended"), *Name));
		AddStoryEvent(ESimStoryEventType::ClockAdvanced, FString::Printf(TEXT("%s is ended"), *Name), NAME_None, INDEX_NONE, 0);
		if (Def->bPrimary)
		{
			FulfilVow(*Def, OutLines);
		}
		++Revision;
		return true;
	}
	const int32 Before = State->Filled;
	State->Filled = FMath::Clamp(State->Filled + Amount, 0, Def->Segments);
	if (State->Filled == Before)
	{
		return false;
	}
	if (State->bRevealed)
	{
		OutLines.Add(FString::Printf(TEXT("%s %s: %d of %d"), *Name, Amount > 0 ? TEXT("draws nearer") : TEXT("is set back"), State->Filled, Def->Segments));
		AddStoryEvent(ESimStoryEventType::ClockAdvanced, Name, NAME_None, INDEX_NONE, State->Filled);
	}
	else
	{
		AddLog(FString::Printf(TEXT("Hidden clock %s: %d of %d"), *ClockId.ToString(), State->Filled, Def->Segments), true);
	}
	// Warning signs as it passes them (each once), then the doom.
	for (int32 Index = 0; Index < Def->Portents.Num(); ++Index)
	{
		const FSimPortentDef& Portent = Def->Portents[Index];
		if (Portent.At <= State->Filled && !State->PortentsFired.Contains(Index))
		{
			State->PortentsFired.Add(Index);
			const FString Text = ClockText(ClockId, Portent.Text);
			OutLines.Add(TEXT("Omen: ") + Text);
			AddStoryEvent(ESimStoryEventType::Portent, Text, NAME_None, INDEX_NONE, State->Filled);
			ApplyWorldChanges(*Def, Portent.Changes, OutLines);
		}
	}
	if (State->Filled >= Def->Segments)
	{
		State->bDoom = true;
		const FString Text = ClockText(ClockId, Def->DoomText);
		OutLines.Add(TEXT("Doom: ") + Text);
		AddStoryEvent(ESimStoryEventType::Doom, Text);
		State->bRevealed = true;
		ApplyWorldChanges(*Def, Def->DoomChanges, OutLines);
		if (Def->bPrimary && Story.Ending == ESimCampaignEnding::None)
		{
			Story.Ending = ESimCampaignEnding::Doom;
			Story.EndingDay = Clock.Day;
		}
		if (Def->bPrimary && Def->bDoomEndsCampaign)
		{
			Phase = ESimCampaignPhase::Over;
			OutLines.Add(TEXT("The campaign is over"));
		}
	}
	++Revision;
	return true;
}

bool FSimWorldCampaign::FulfilVow(const FSimClockDef& Def, TArray<FString>& OutLines)
{
	if (Story.Ending != ESimCampaignEnding::None)
	{
		return false;
	}
	Story.Ending = ESimCampaignEnding::Victory;
	Story.EndingDay = Clock.Day;
	Story.Epilogue = Def.EpilogueText.IsEmpty() ? FString::Printf(TEXT("%s is no more. The vow is kept, and the land remembers who kept it."), *ClockText(Def.Id, Def.Name))
		: ClockText(Def.Id, Def.EpilogueText);
	for (const FString& Line : Story.HookEpilogues)
	{
		// Personal stories that closed without their heroes are part of how it ended.
		Story.Epilogue += TEXT(" ") + Line;
	}
	Story.bEpiloguePending = true;
	OutLines.Add(TEXT("Epilogue: ") + Story.Epilogue);
	AddStoryEvent(ESimStoryEventType::Epilogue, Story.Epilogue);
	++Revision;
	return true;
}

bool FSimWorldCampaign::ContinueAfterEpilogue(int32 PartyLevel, FString& OutMessage)
{
	if (!Story.bEpiloguePending)
	{
		OutMessage = TEXT("No epilogue is waiting");
		return false;
	}
	if (PartyLevel >= ContinueBelowLevel)
	{
		OutMessage = FString::Printf(TEXT("At level %d the tale is told: the campaign ends here"), PartyLevel);
		return false;
	}
	Story.bEpiloguePending = false;
	Story.bContinued = true;
	OutMessage = TEXT("The road goes on");
	AddStoryEvent(ESimStoryEventType::CampaignContinued, OutMessage, NAME_None, INDEX_NONE, PartyLevel);
	AddLog(OutMessage, false);
	++Revision;
	return true;
}

bool FSimWorldCampaign::EndAfterEpilogue(FString& OutMessage)
{
	if (!Story.bEpiloguePending)
	{
		OutMessage = TEXT("No epilogue is waiting");
		return false;
	}
	Story.bEpiloguePending = false;
	Phase = ESimCampaignPhase::Over;
	OutMessage = TEXT("The campaign is over");
	AddLog(OutMessage, false);
	++Revision;
	return true;
}

void FSimWorldCampaign::ApplyWorldChanges(const FSimClockDef& Def, const TArray<FSimWorldChange>& Changes, TArray<FString>& OutLines)
{
	for (const FSimWorldChange& Change : Changes)
	{
		if (Change.Kind == ESimWorldChangeKind::Flag)
		{
			SetStoryFlag(Change.Name);
			continue;
		}
		const int32 ZoneIndex = ClockRoleZone(Def.Id, Change.Role);
		const int32 OneNpc = ClockRoleNpc(Def.Id, Change.Role);
		if (!World.Zones.IsValidIndex(ZoneIndex))
		{
			continue;
		}
		FSimZoneChange Record;
		Record.Zone = ZoneIndex;
		Record.Kind = Change.Kind;
		Record.Name = Change.Name;
		Record.Amount = Change.Amount;
		switch (Change.Kind)
		{
		case ESimWorldChangeKind::Danger:
		{
			int32& Danger = World.Zones[ZoneIndex].Danger;
			const int32 Before = Danger;
			Danger = FMath::Clamp(Danger + Change.Amount, 1, StoryMaxDanger);
			Record.Amount = Danger - Before;
			AddLog(FString::Printf(TEXT("%s grows %s (danger %d)"), *World.Zones[ZoneIndex].Name, Record.Amount >= 0 ? TEXT("more dangerous") : TEXT("safer"), Danger), true);
			break;
		}
		case ESimWorldChangeKind::Attitude:
			if (OneNpc != INDEX_NONE)
			{
				// One person changes: not a lasting change for the zone.
				Npcs[OneNpc].Attitude = FMath::Clamp(Npcs[OneNpc].Attitude + Change.Amount, -100, 100);
				continue;
			}
			for (FSimNpc& Npc : Npcs)
			{
				Npc.Attitude = Npc.Zone == ZoneIndex ? FMath::Clamp(Npc.Attitude + Change.Amount, -100, 100) : Npc.Attitude;
			}
			break;
		case ESimWorldChangeKind::CloseService:
			for (FSimNpc& Npc : Npcs)
			{
				if (Npc.Zone == ZoneIndex)
				{
					Npc.Services.Remove(Change.Name);
				}
			}
			break;
		case ESimWorldChangeKind::Prices:
			for (FSimNpc& Npc : Npcs)
			{
				if (Npc.Zone == ZoneIndex)
				{
					Npc.RoomPrice = FMath::Max(0, Npc.RoomPrice * (100 + Change.Amount) / 100);
					Npc.HealPrice = FMath::Max(0, Npc.HealPrice * (100 + Change.Amount) / 100);
				}
			}
			break;
		default:
			continue;
		}
		Story.ZoneChanges.Add(Record);
	}
	++Revision;
}

void FSimWorldCampaign::StoryOnPopulate(int32 ZoneIndex, int32 First)
{
	for (const FSimZoneChange& Change : Story.ZoneChanges)
	{
		if (Change.Zone != ZoneIndex)
		{
			continue;
		}
		for (int32 Index = FMath::Max(0, First); Index < Npcs.Num(); ++Index)
		{
			FSimNpc& Npc = Npcs[Index];
			if (Npc.Zone != ZoneIndex)
			{
				continue;
			}
			switch (Change.Kind)
			{
			case ESimWorldChangeKind::Attitude: Npc.Attitude = FMath::Clamp(Npc.Attitude + Change.Amount, -100, 100); break;
			case ESimWorldChangeKind::CloseService: Npc.Services.Remove(Change.Name); break;
			case ESimWorldChangeKind::Prices:
				Npc.RoomPrice = FMath::Max(0, Npc.RoomPrice * (100 + Change.Amount) / 100);
				Npc.HealPrice = FMath::Max(0, Npc.HealPrice * (100 + Change.Amount) / 100);
				break;
			default: break;
			}
		}
	}
}

void FSimWorldCampaign::ChangeReputation(FName Faction, int32 Amount, TArray<FString>& OutLines)
{
	const FSimFactionDef* Def = StoryRules.FindFaction(Faction);
	if (!Def || Amount == 0)
	{
		return;
	}
	const auto Apply = [this, &OutLines](const FSimFactionDef& Which, int32 Change)
	{
		int32& Value = Story.Reputation.FindOrAdd(Which.Id);
		const FName Before = SimStory::ReputationBand(Value);
		Value = FMath::Clamp(Value + Change, -100, 100);
		const FName After = SimStory::ReputationBand(Value);
		OutLines.Add(FString::Printf(TEXT("%s: %+d reputation (%s)"), *Which.Name, Change, *After.ToString()));
		if (Before != After)
		{
			AddStoryEvent(ESimStoryEventType::ReputationBand, FString::Printf(TEXT("%s now see you as %s"), *Which.Name, *After.ToString()), NAME_None,
				INDEX_NONE, Value);
		}
		// Word gets around: members warm or cool by half as much.
		for (FSimNpc& Npc : Npcs)
		{
			if (IsFactionMember(Which.Id, Npc))
			{
				Npc.Attitude = FMath::Clamp(Npc.Attitude + Change / 2, -100, 100);
			}
		}
	};
	Apply(*Def, Amount);
	for (const FName Rival : Def->Rivals)
	{
		const FSimFactionDef* RivalDef = StoryRules.FindFaction(Rival);
		if (RivalDef && Amount / 2 != 0)
		{
			Apply(*RivalDef, -Amount / 2);
		}
	}
	++Revision;
}

void FSimWorldCampaign::AdvanceHook(FName Hook, int32 Amount, TArray<FString>& OutLines)
{
	if (Hook.IsNone() || Amount == 0)
	{
		return;
	}
	int32& Stage = Story.Hooks.FindOrAdd(Hook);
	Stage = FMath::Max(0, Stage + Amount);
	AddStoryEvent(ESimStoryEventType::HookAdvanced, Hook.ToString(), NAME_None, INDEX_NONE, Stage);
	AddLog(FString::Printf(TEXT("Hook %s: stage %d"), *Hook.ToString(), Stage), true);
}

void FSimWorldCampaign::StoryRevealCheck(FName Clue, FName Flag, int32 RumorZone, int32 ScoutZone, TArray<FString>& OutLines)
{
	for (const FSimClockDef& Def : StoryRules.Clocks)
	{
		const FSimClockState* State = Story.FindClock(Def.Id);
		if (!State || State->bRevealed)
		{
			continue;
		}
		const bool bClue = !Clue.IsNone() && Def.RevealClues.Contains(Clue);
		const bool bFlag = !Flag.IsNone() && Def.RevealFlags.Contains(Flag);
		const bool bRumor = RumorZone != INDEX_NONE && !Def.RevealRumorRole.IsNone() && ClockRoleZone(Def.Id, Def.RevealRumorRole) == RumorZone;
		const bool bScout = ScoutZone != INDEX_NONE && !Def.RevealScoutRole.IsNone() && ClockRoleZone(Def.Id, Def.RevealScoutRole) == ScoutZone;
		if (bClue || bFlag || bRumor || bScout)
		{
			RevealClock(Def.Id, OutLines);
		}
	}
}

void FSimWorldCampaign::StoryNewDay()
{
	TArray<FString> Lines;
	for (const FSimClockDef& Def : StoryRules.Clocks)
	{
		const FSimClockState* State = Story.FindClock(Def.Id);
		// A faction turn: each clock with a daily chance rolls once a day (the roll happens whatever, so one clock never moves another's dice).
		if (State && Def.DailyPercent > 0)
		{
			const int32 Roll = Story.Rng.RangeInclusive(1, 100);
			if (!State->bDoom && !State->bStopped && Roll <= Def.DailyPercent)
			{
				AdvanceClock(Def.Id, 1, Lines);
			}
		}
	}
	LogLines(Lines);
}

void FSimWorldCampaign::StoryOnRest()
{
	TArray<FString> Lines;
	for (const FSimClockDef& Def : StoryRules.Clocks)
	{
		FSimClockState* State = Story.FindClock(Def.Id);
		if (State && !State->bDoom && !State->bStopped && Def.TickEveryRests > 0 && ++State->RestsSinceTick >= Def.TickEveryRests)
		{
			State->RestsSinceTick = 0;
			AdvanceClock(Def.Id, 1, Lines);
		}
	}
	LogLines(Lines);
}

void FSimWorldCampaign::StoryOnFlee()
{
	TArray<FString> Lines;
	for (const FSimClockDef& Def : StoryRules.Clocks)
	{
		if (Def.TickOnFlee > 0)
		{
			AdvanceClock(Def.Id, Def.TickOnFlee, Lines);
		}
	}
	LogLines(Lines);
}

int32 FSimWorldCampaign::UpdateHookHeroes(const TArray<FSimHookHero>& Living, TArray<FString>& OutLines)
{
	int32 Changed = 0;
	const auto IsOpen = [this](FName Quest)
	{
		const FSimQuestState* State = Story.FindQuest(Quest);
		return !State || State->Status == ESimQuestStatus::None || State->IsOpen();
	};
	for (FSimHookOwner& Owner : Story.HookOwners)
	{
		const FSimHeroHookDef* Def = StoryRules.FindHeroHook(Owner.Quest);
		if (Owner.bClosed || !Def || !IsOpen(Owner.Quest) || Living.ContainsByPredicate([&Owner](const FSimHookHero& Hero) { return Hero.Hero == Owner.Hero; }))
		{
			continue;
		}
		// A hero who fits and holds no other open hook: one whose background is the hook's first, then any that fit.
		const FSimHookHero* Heir = nullptr;
		for (int32 Pass = 0; Pass < 2 && !Heir; ++Pass)
		{
			for (const FSimHookHero& Hero : Living)
			{
				const bool bBusy = Story.HookOwners.ContainsByPredicate([this, &Hero, &IsOpen](const FSimHookOwner& Other)
				{
					return !Other.bClosed && Other.Hero == Hero.Hero && IsOpen(Other.Quest);
				});
				const bool bFits = Pass == 0 ? (!Hero.Background.IsNone() && Def->Backgrounds.Contains(Hero.Background)) : Def->Fits(Hero);
				if (!bBusy && bFits)
				{
					Heir = &Hero;
					break;
				}
			}
		}
		++Changed;
		++Revision;
		if (Heir)
		{
			const FString Line = Def->Pass.Replace(TEXT("{heir}"), *Heir->Name);
			Owner.Hero = Heir->Hero;
			Owner.Name = Heir->Name;
			OutLines.Add(Line);
			AddStoryEvent(ESimStoryEventType::HookAdvanced, Line, Owner.Quest);
			AddLog(Line, false);
			continue;
		}
		Owner.bClosed = true;
		Story.HookEpilogues.Add(Def->Epilogue);
		OutLines.Add(Def->Epilogue);
		AddStoryEvent(ESimStoryEventType::HookAdvanced, Def->Epilogue, Owner.Quest, INDEX_NONE, -1);
		if (const FSimQuestDef* Quest = StoryRules.FindQuest(Owner.Quest))
		{
			FSimQuestState* State = Story.FindQuest(Owner.Quest);
			if (!State)
			{
				State = &Story.Quests.AddDefaulted_GetRef();
				State->Quest = Owner.Quest;
			}
			EndQuest(*Quest, *State, NAME_None, ESimQuestStatus::Abandoned, OutLines);
		}
	}
	return Changed;
}
