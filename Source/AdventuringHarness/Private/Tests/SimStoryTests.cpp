// Adventuring - automation tests for the story layer, step 1: quests, clues, rewards, the campaign history and the journal.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimArea.h"
#include "SimCampaign.h"
#include "SimChecks.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimFightRunner.h"
#include "SimNpc.h"
#include "SimState.h"
#include "SimStory.h"
#include "SimWorld.h"
#include "SimWorldCampaign.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	const FName StoryQuest(TEXT("missing_folk"));
	const FName StoryConclusion(TEXT("priest_behind_it"));

	struct FStoryTestData
	{
		FSimContent Content;
		FSimUtilityContent Utility;
		FSimWorldRules WorldRules;
		FSimAreaRules AreaRules;
		FSimNpcRules NpcRules;
		FSimStoryRules StoryRules;
		FSimCampaignRules PartyRules;
		FSimPartyState Party;
		TArray<FSimHeroSheet> Sheets;
	};

	bool StoryTestLoad(FAutomationTestBase& Test, FStoryTestData& Out)
	{
		TArray<FString> Errors;
		const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
		FSimContentLoader::LoadFromDirectory(Dir, Out.Content, Errors);
		FSimUtilityContent::LoadFromDirectory(Dir, Out.Utility, Errors);
		FSimWorldRules::LoadFromDirectory(Dir, Out.WorldRules, Errors);
		FSimAreaRules::LoadFromDirectory(Dir, Out.AreaRules, Errors);
		FSimNpcRules::LoadFromDirectory(Dir, Out.NpcRules, Errors);
		FSimStoryRules::LoadFromDirectory(Dir, Out.StoryRules, Errors);
		if (Errors.Num() == 0)
		{
			Out.NpcRules.Validate(Out.Utility, Out.WorldRules, Out.Content, Errors);
			TArray<FString> Warnings;
			Out.StoryRules.Validate(Out.NpcRules, Out.WorldRules, Errors, Warnings);
			for (const FString& Warning : Warnings)
			{
				Test.AddError(TEXT("quests.json warning: ") + Warning);
			}
		}
		const TArray<FName> Lineup = { FName(TEXT("guardian_warrior")), FName(TEXT("mender_cleric")), FName(TEXT("assassin_rogue")), FName(TEXT("evoker_magus")) };
		SimCampaign::CreateParty(Out.Content, Lineup, 1, 1, 0, Out.PartyRules, Out.Party, Errors);
		SimChecks::GiveUtilityDecks(Out.Content, Out.Utility, Out.Party, Out.PartyRules);
		SimChecks::BuildSheets(Out.Content, Out.Utility, Out.Party, 1, Out.Sheets, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return Errors.Num() == 0;
	}

	bool StoryTestStart(FSimWorldCampaign& Campaign, FStoryTestData& Data, uint64 Seed)
	{
		TArray<FString> Errors;
		Campaign.StoryRules = Data.StoryRules;
		if (!Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Seed, Errors))
		{
			return false;
		}
		Campaign.SetSenses(SimArea::Senses(Data.Utility, Data.Sheets, Data.Party));
		return true;
	}

	/** Plays out travel and wins every fight until the party stands in an area. */
	void StoryTestSettle(FSimWorldCampaign& Campaign, FStoryTestData& Data)
	{
		for (int32 Guard = 0; Guard < 200; ++Guard)
		{
			if (Campaign.Phase == ESimCampaignPhase::Travelling)
			{
				Campaign.CommitTravel(Data.Party, Data.PartyRules);
			}
			else if (Campaign.Phase == ESimCampaignPhase::FightPending)
			{
				FName Scenario;
				Campaign.TakePendingFight(Scenario);
				Campaign.FightFinished(true, false);
			}
			else
			{
				return;
			}
		}
	}

	bool StoryTestTravel(FSimWorldCampaign& Campaign, FStoryTestData& Data, int32 Target)
	{
		if (Campaign.Zone == Target && Campaign.Phase == ESimCampaignPhase::InArea)
		{
			return true;
		}
		FString Message;
		Campaign.RevealAll();
		Campaign.LeaveArea(Message);
		if (!Campaign.SetOut(Target, Message))
		{
			return false;
		}
		StoryTestSettle(Campaign, Data);
		return Campaign.Zone == Target && Campaign.Phase == ESimCampaignPhase::InArea;
	}

	int32 StoryTestNpc(const FSimWorldCampaign& Campaign, const TCHAR* Id)
	{
		const FName Name(Id);
		return Campaign.Npcs.IndexOfByPredicate([Name](const FSimNpc& Npc) { return Npc.Id == Name; });
	}

	/** Goes to an NPC and starts a talk. */
	bool StoryTestTalkTo(FSimWorldCampaign& Campaign, FStoryTestData& Data, int32 NpcIndex)
	{
		FString Message;
		if (NpcIndex == INDEX_NONE || !StoryTestTravel(Campaign, Data, Campaign.Npcs[NpcIndex].Zone))
		{
			return false;
		}
		Campaign.GoTo(Campaign.Npcs[NpcIndex].Location, Message);
		StoryTestSettle(Campaign, Data);
		return Campaign.Talk(NpcIndex, Message);
	}

	/** Picks the talk option whose text starts with Prefix. False if it isn't offered now. */
	bool StoryTestChoose(FSimWorldCampaign& Campaign, FStoryTestData& Data, const TCHAR* Prefix)
	{
		const FSimDialogueNode* Node = Campaign.TalkNodeDef();
		if (!Node)
		{
			return false;
		}
		for (const int32 Index : Campaign.TalkOptions())
		{
			if (Node->Options[Index].Text.StartsWith(Prefix))
			{
				FString Message;
				return Campaign.ChooseOption(Index, Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message);
			}
		}
		return false;
	}

	bool StoryTestOffers(const FSimWorldCampaign& Campaign, const TCHAR* Prefix)
	{
		const FSimDialogueNode* Node = Campaign.TalkNodeDef();
		if (!Node)
		{
			return false;
		}
		for (const int32 Index : Campaign.TalkOptions())
		{
			if (Node->Options[Index].Text.StartsWith(Prefix))
			{
				return true;
			}
		}
		return false;
	}

	int32 StoryTestEvents(const FSimWorldCampaign& Campaign, ESimStoryEventType Type)
	{
		int32 Count = 0;
		for (const FSimStoryEvent& Event : Campaign.Story.Events)
		{
			Count += Event.Type == Type ? 1 : 0;
		}
		return Count;
	}

	/** A seed where both of the quest's NPCs are placed. */
	uint64 StoryTestSeed(FStoryTestData& Data)
	{
		for (uint64 Seed = 1; Seed <= 40; ++Seed)
		{
			FSimWorldCampaign Campaign;
			if (StoryTestStart(Campaign, Data, Seed) && StoryTestNpc(Campaign, TEXT("captain_hollis")) != INDEX_NONE
				&& StoryTestNpc(Campaign, TEXT("brother_aldric")) != INDEX_NONE)
			{
				return Seed;
			}
		}
		return 0;
	}

	/**
	 * The missing-folk quest by talk: Hollis offers and starts it; Aldric's parish talk and a careful search of his chapel
	 * give two clues, which moves the quest to its report step.
	 */
	bool StoryTestInvestigate(FAutomationTestBase& Test, FSimWorldCampaign& Campaign, FStoryTestData& Data)
	{
		const int32 Hollis = StoryTestNpc(Campaign, TEXT("captain_hollis"));
		const int32 Aldric = StoryTestNpc(Campaign, TEXT("brother_aldric"));
		if (!Test.TestTrue(TEXT("talk to Hollis"), StoryTestTalkTo(Campaign, Data, Hollis))) { return false; }
		Test.TestTrue(TEXT("ask for work"), StoryTestChoose(Campaign, Data, TEXT("We're looking for honest work")));
		Test.TestEqual(TEXT("offered"), Campaign.Story.StatusOf(StoryQuest), ESimQuestStatus::Offered);
		Test.TestTrue(TEXT("take the job"), StoryTestChoose(Campaign, Data, TEXT("We'll look into it")));
		Test.TestEqual(TEXT("active"), Campaign.Story.StatusOf(StoryQuest), ESimQuestStatus::Active);
		Test.TestEqual(TEXT("first step"), Campaign.Story.StepOf(StoryQuest), FName(TEXT("investigate")));
		Test.TestTrue(TEXT("the old flag still set"), Campaign.StoryFlags.Contains(FName(TEXT("quest_missing_folk"))));
		Test.TestEqual(TEXT("giver bound"), Campaign.RoleNpc(StoryQuest, FName(TEXT("giver"))), Hollis);
		Test.TestEqual(TEXT("culprit bound"), Campaign.RoleNpc(StoryQuest, FName(TEXT("culprit"))), Aldric);
		Test.TestEqual(TEXT("place is his zone"), Campaign.RoleZone(StoryQuest, FName(TEXT("place"))), Campaign.Npcs[Aldric].Zone);
		const FSimQuestState* State = Campaign.Story.FindQuest(StoryQuest);
		Test.TestTrue(TEXT("deadline set"), State && State->DeadlineDay == State->DayStarted + 12);

		// Slots filled from the bindings.
		const FString Text = Campaign.QuestText(StoryQuest, TEXT("{giver} / {culprit} / {place} / {title}"));
		Test.TestEqual(TEXT("slots filled"), Text, FString::Printf(TEXT("%s / %s / %s / The Missing Folk"), *Campaign.Npcs[Hollis].Name,
			*Campaign.Npcs[Aldric].Name, *Campaign.World.Zones[Campaign.Npcs[Aldric].Zone].Name));

		FSimJournal Journal = SimStory::BuildJournal(Campaign);
		if (Test.TestEqual(TEXT("one active quest"), Journal.Active.Num(), 1))
		{
			const FSimJournalQuest& Entry = Journal.Active[0];
			Test.TestTrue(TEXT("step text filled"), Entry.StepText.Contains(Campaign.World.Zones[Campaign.Npcs[Aldric].Zone].Name) && !Entry.StepText.Contains(TEXT("{")));
			Test.TestTrue(TEXT("two objectives, clues 0 of 2"), Entry.Objectives.Num() == 2 && Entry.Objectives[0].Have == 0 && Entry.Objectives[0].Need == 2);
			Test.TestEqual(TEXT("nothing known yet"), Entry.Known.Num(), 0);
		}

		// Aldric: the parish talk gives the well clue.
		Campaign.EndTalk();
		if (!Test.TestTrue(TEXT("talk to Aldric"), StoryTestTalkTo(Campaign, Data, Aldric))) { return false; }
		Test.TestFalse(TEXT("no bargain before the report step"), StoryTestOffers(Campaign, TEXT("We've seen your ledger")));
		Test.TestTrue(TEXT("ask about the parish"), StoryTestChoose(Campaign, Data, TEXT("Tell us about this parish")));
		Test.TestTrue(TEXT("back"), StoryTestChoose(Campaign, Data, TEXT("Something else")));
		Test.TestTrue(TEXT("well clue"), Campaign.Story.HasClue(FName(TEXT("old_well"))));
		Test.TestEqual(TEXT("one clue"), Campaign.Story.CluesFor(StoryConclusion), 1);
		Test.TestEqual(TEXT("still investigating"), Campaign.Story.StepOf(StoryQuest), FName(TEXT("investigate")));
		Campaign.EndTalk();

		// A careful search of his chapel finds the ledger: two clues, and the quest moves on.
		FString Message;
		Test.TestEqual(TEXT("at his place"), Campaign.Location, Campaign.Npcs[Aldric].Location);
		Test.TestTrue(TEXT("search"), Campaign.SetSearchMode(true, Message));
		Test.TestTrue(TEXT("ledger found"), Campaign.Story.HasClue(FName(TEXT("chapel_ledger"))));
		Test.TestTrue(TEXT("the search says so"), Message.Contains(TEXT("ledger")));
		Campaign.SetSearchMode(false, Message);
		Test.TestEqual(TEXT("two clues"), Campaign.Story.CluesFor(StoryConclusion), 2);
		Test.TestEqual(TEXT("report step"), Campaign.Story.StepOf(StoryQuest), FName(TEXT("report")));
		Journal = SimStory::BuildJournal(Campaign);
		if (Test.TestEqual(TEXT("still one active quest"), Journal.Active.Num(), 1))
		{
			const FSimJournalQuest& Entry = Journal.Active[0];
			Test.TestEqual(TEXT("report has no objectives"), Entry.Objectives.Num(), 0);
			Test.TestEqual(TEXT("two clues and the conclusion known"), Entry.Known.Num(), 3);
			Test.TestTrue(TEXT("the conclusion is named"), Entry.Known.Last().Contains(Campaign.Npcs[Aldric].Name));
		}
		return true;
	}

	/** Everything a run of the quest left, for comparing two runs. */
	FString StoryTestDigest(const FSimWorldCampaign& Campaign)
	{
		FString Out = FString::Printf(TEXT("coin %d day %d status %s outcome %s;"), Campaign.Coin, Campaign.Clock.Day,
			SimStory::ToString(Campaign.Story.StatusOf(StoryQuest)), *(Campaign.Story.FindQuest(StoryQuest) ? Campaign.Story.FindQuest(StoryQuest)->Outcome : FName()).ToString());
		for (const FSimStoryEvent& Event : Campaign.Story.Events)
		{
			Out += FString::Printf(TEXT("%d %s %s|"), Event.Day, SimStory::ToString(Event.Type), *Event.Text);
		}
		return Out;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimStoryLoadTest, "Adventuring.Sim.Story.Load", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimStoryLoadTest::RunTest(const FString& Parameters)
{
	FStoryTestData Data;
	if (!StoryTestLoad(*this, Data)) { return false; }
	const FSimQuestDef* Quest = Data.StoryRules.FindQuest(StoryQuest);
	if (!TestNotNull(TEXT("missing folk"), Quest)) { return false; }
	TestEqual(TEXT("three roles"), Quest->Roles.Num(), 3);
	TestEqual(TEXT("two steps"), Quest->Steps.Num(), 2);
	TestEqual(TEXT("three outcomes"), Quest->Outcomes.Num(), 3);
	const FSimQuestConclusion* Conclusion = Quest->FindConclusion(StoryConclusion);
	TestTrue(TEXT("four clues (Three Clue Rule)"), Conclusion && Conclusion->Clues.Num() == 4);
	TestEqual(TEXT("clue to quest"), Data.StoryRules.QuestOfClue(FName(TEXT("chapel_ledger"))), Quest);
	TestEqual(TEXT("rank"), Quest->Rank, ESimQuestRank::Dangerous);

	// The Three Clue Rule: a warning when written by hand, an error when generated.
	const FString Thin = TEXT("{\"quests\":[{\"id\":\"q\",\"title\":\"Q\",%s\"roles\":{\"who\":{\"npc\":\"captain_hollis\"}},")
		TEXT("\"steps\":[{\"id\":\"s\",\"text\":\"t\",\"objectives\":[{\"learn\":\"c\",\"count\":2}],\"next\":\"ok\"}],")
		TEXT("\"conclusions\":[{\"id\":\"c\",\"text\":\"C\",\"clues\":[{\"id\":\"c1\",\"text\":\"one\",\"flag\":\"f1\"},{\"id\":\"c2\",\"text\":\"two\",\"rumor\":\"who\"}]}],")
		TEXT("\"outcomes\":[{\"id\":\"ok\",\"text\":\"Done\"}]}]}");
	for (int32 Generated = 0; Generated < 2; ++Generated)
	{
		FSimStoryRules Rules;
		TArray<FString> Errors;
		TArray<FString> Warnings;
		const FString Json = Thin.Replace(TEXT("%s"), Generated ? TEXT("\"generated\":true,") : TEXT(""));
		TestTrue(TEXT("thin quest loads"), FSimStoryRules::LoadFromString(Json, Rules, Errors));
		Rules.Validate(Data.NpcRules, Data.WorldRules, Errors, Warnings);
		const auto ThreeClue = [](const FString& Line) { return Line.Contains(TEXT("Three Clue Rule")); };
		TestEqual(TEXT("hand-written: a warning"), Warnings.ContainsByPredicate(ThreeClue), Generated == 0);
		TestEqual(TEXT("generated: an error"), Errors.ContainsByPredicate(ThreeClue), Generated == 1);
	}

	// Broken quests are caught.
	{
		FSimStoryRules Rules;
		TArray<FString> Errors;
		TArray<FString> Warnings;
		FSimStoryRules::LoadFromString(TEXT("{\"quests\":[{\"id\":\"b\",\"title\":\"B\",\"kind\":\"saga\",")
			TEXT("\"roles\":{\"who\":{\"npc\":\"nobody\"},\"where\":{\"zoneKinds\":[\"moon\"]},\"there\":{\"zoneOf\":\"ghost\"}},")
			TEXT("\"steps\":[{\"id\":\"s\",\"text\":\"t\",\"objectives\":[{\"talk\":\"where\"}],\"next\":\"nowhere\"}],")
			TEXT("\"conclusions\":[{\"id\":\"c\",\"text\":\"C\",\"clues\":[{\"id\":\"lost\",\"text\":\"no carrier\"}]}],")
			TEXT("\"outcomes\":[{\"id\":\"ok\",\"text\":\"Done\",\"reward\":{\"pick\":3}}]}]}"), Rules, Errors);
		Rules.Validate(Data.NpcRules, Data.WorldRules, Errors, Warnings);
		const auto Has = [&Errors](const TCHAR* What) { return Errors.ContainsByPredicate([What](const FString& E) { return E.Contains(What); }); };
		TestTrue(TEXT("unknown kind"), Has(TEXT("saga")));
		TestTrue(TEXT("unknown NPC"), Has(TEXT("nobody")));
		TestTrue(TEXT("unknown zone kind"), Has(TEXT("moon")));
		TestTrue(TEXT("unknown zoneOf role"), Has(TEXT("ghost")));
		TestTrue(TEXT("talk needs an NPC role"), Has(TEXT("'talk' needs an NPC role")));
		TestTrue(TEXT("bad next"), Has(TEXT("nowhere")));
		TestTrue(TEXT("clue without a carrier"), Has(TEXT("nothing gives this clue")));
		TestTrue(TEXT("pick without a band"), Has(TEXT("needs a band")));
	}

	// Dialogue: the new effects and conditions parse; clocks and the rest wait for steps 2 and 3; references are checked.
	{
		FSimNpcRules Npc;
		TArray<FString> Errors;
		FSimNpcRules::LoadFromStrings(TEXT("{\"axes\":[],\"attitudeBands\":[{\"id\":\"neutral\",\"min\":-100}],\"archetypes\":[{\"id\":\"x\"}],\"fallbackArchetype\":\"x\"}"),
			TEXT("{\"verbs\":[]}"),
			TEXT("{\"trees\":[{\"id\":\"t\",\"start\":\"a\",\"nodes\":[{\"id\":\"a\",\"line\":\"Hi\",\"options\":[")
			TEXT("{\"text\":\"1\",\"conditions\":{\"quest\":{\"missing_folk\":\"active\"},\"step\":{\"missing_folk\":\"report\"},\"clues\":{\"priest_behind_it\":2}},")
			TEXT("\"effects\":[{\"quest\":\"missing_folk\",\"do\":\"end:exposed\"},{\"clue\":\"old_well\"},{\"reward\":{\"coin\":5,\"pick\":3,\"band\":\"rare\"}}],\"next\":\"end\"},")
			TEXT("{\"text\":\"2\",\"conditions\":{\"clock\":{\"doom\":3}},\"next\":\"end\"},")
			TEXT("{\"text\":\"3\",\"effects\":[{\"quest\":\"missing_folk\",\"do\":\"dance\"}],\"next\":\"end\"},")
			TEXT("{\"text\":\"4\",\"effects\":[{\"quest\":\"ghost_quest\",\"do\":\"start\"},{\"quest\":\"missing_folk\",\"do\":\"step:nope\"},{\"clue\":\"nope\"}],\"next\":\"end\"}")
			TEXT("]}]}]}"),
			Npc, Errors);
		const auto Has = [&Errors](const TCHAR* What) { return Errors.ContainsByPredicate([What](const FString& E) { return E.Contains(What); }); };
		TestTrue(TEXT("unknown quest action"), Has(TEXT("dance")));
		const FSimDialogueOption& First = Npc.Trees[0].Nodes[0].Options[0];
		TestEqual(TEXT("quest condition"), First.Conditions.Quests.FindRef(StoryQuest), ESimQuestStatus::Active);
		TestEqual(TEXT("step condition"), First.Conditions.Steps.FindRef(StoryQuest), FName(TEXT("report")));
		TestEqual(TEXT("clues condition"), First.Conditions.Clues.FindRef(StoryConclusion), 2);
		TestTrue(TEXT("three effects"), First.Effects.Num() == 3 && First.Effects[0].Kind == ESimNpcEffectKind::Quest
			&& First.Effects[0].Arg == FName(TEXT("end:exposed")) && First.Effects[2].Reward.Pick == 3);
		Errors.Reset();
		TArray<FString> Warnings;
		Data.StoryRules.Validate(Npc, Data.WorldRules, Errors, Warnings);
		TestTrue(TEXT("unknown quest named"), Has(TEXT("ghost_quest")));
		TestTrue(TEXT("unknown step named"), Has(TEXT("nope")));
		TestTrue(TEXT("unknown clue named"), Has(TEXT("unknown clue 'nope'")));
		TestTrue(TEXT("clock conditions parse and are checked"), Has(TEXT("unknown clock 'doom'")));

		// Conditions against the story state.
		FSimStory Story;
		FSimQuestState& State = Story.Quests.AddDefaulted_GetRef();
		State.Quest = StoryQuest;
		State.Status = ESimQuestStatus::Active;
		State.Step = FName(TEXT("report"));
		Story.ConclusionClues.Add(StoryConclusion, 1);
		FSimNpc Someone;
		TestFalse(TEXT("no story: quest conditions fail"), SimNpc::ConditionsHold(Npc, Someone, First.Conditions, TArray<FName>()));
		TestFalse(TEXT("one clue isn't two"), SimNpc::ConditionsHold(Npc, Someone, First.Conditions, TArray<FName>(), &Story));
		Story.ConclusionClues.Add(StoryConclusion, 2);
		TestTrue(TEXT("all hold"), SimNpc::ConditionsHold(Npc, Someone, First.Conditions, TArray<FName>(), &Story));
		State.Step = FName(TEXT("investigate"));
		TestFalse(TEXT("wrong step"), SimNpc::ConditionsHold(Npc, Someone, First.Conditions, TArray<FName>(), &Story));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimStoryQuestTest, "Adventuring.Sim.Story.MissingFolk", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimStoryQuestTest::RunTest(const FString& Parameters)
{
	FStoryTestData Data;
	if (!StoryTestLoad(*this, Data)) { return false; }
	const uint64 Seed = StoryTestSeed(Data);
	if (!TestTrue(TEXT("a world with Hollis and Aldric"), Seed != 0)) { return false; }

	FSimWorldCampaign Campaign;
	if (!TestTrue(TEXT("starts"), StoryTestStart(Campaign, Data, Seed))) { return false; }
	if (!StoryTestInvestigate(*this, Campaign, Data)) { return false; }
	const int32 Hollis = StoryTestNpc(Campaign, TEXT("captain_hollis"));
	const int32 Aldric = StoryTestNpc(Campaign, TEXT("brother_aldric"));

	// Ending one: take the proof to Hollis.
	FSimWorldCampaign Exposed = Campaign;
	{
		if (TestTrue(TEXT("talk to Hollis again"), StoryTestTalkTo(Exposed, Data, Hollis)))
		{
			TestTrue(TEXT("about the missing folk"), StoryTestChoose(Exposed, Data, TEXT("About the missing folk")));
			const int32 CoinThere = Exposed.Coin;
			TestTrue(TEXT("name the priest"), StoryTestChoose(Exposed, Data, TEXT("The chapel's priest")));
			TestEqual(TEXT("done"), Exposed.Story.StatusOf(StoryQuest), ESimQuestStatus::Done);
			TestEqual(TEXT("exposed"), Exposed.Story.FindQuest(StoryQuest)->Outcome, FName(TEXT("exposed")));
			TestEqual(TEXT("50 silver at once"), Exposed.Coin, CoinThere + 50);
			TestTrue(TEXT("a pick of 3 uncommon queued"), Exposed.Story.Rewards.Num() == 1 && Exposed.Story.Rewards[0].Reward.Pick == 3
				&& Exposed.Story.Rewards[0].Reward.Band == FName(TEXT("uncommon")) && Exposed.Story.Rewards[0].Reward.Coin == 0);
			TestTrue(TEXT("outcome flags"), Exposed.StoryFlags.Contains(FName(TEXT("cult_exposed"))) && Exposed.StoryFlags.Contains(FName(TEXT("quest_missing_folk_done"))));
			const FSimJournal Journal = SimStory::BuildJournal(Exposed);
			TestTrue(TEXT("journal: finished"), Journal.Active.Num() == 0 && Journal.Finished.Num() == 1
				&& Journal.Finished[0].OutcomeText.Contains(Exposed.Npcs[Hollis].Name));
			TestEqual(TEXT("ended event"), StoryTestEvents(Exposed, ESimStoryEventType::QuestEnded), 1);
			TestEqual(TEXT("reward event"), StoryTestEvents(Exposed, ESimStoryEventType::RewardGained), 1);
		}
	}

	// Ending two: let Aldric buy your silence.
	FSimWorldCampaign Sided = Campaign;
	{
		if (TestTrue(TEXT("talk to Aldric again"), StoryTestTalkTo(Sided, Data, Aldric)))
		{
			const int32 Coin = Sided.Coin;
			TestTrue(TEXT("bargain offered"), StoryTestOffers(Sided, TEXT("We've seen your ledger")));
			TestTrue(TEXT("take the bargain"), StoryTestChoose(Sided, Data, TEXT("We've seen your ledger")));
			TestEqual(TEXT("done, his way"), Sided.Story.FindQuest(StoryQuest)->Outcome, FName(TEXT("sided_with_cult")));
			TestEqual(TEXT("80 silver"), Sided.Coin, Coin + 80);
			TestEqual(TEXT("nothing queued"), Sided.Story.Rewards.Num(), 0);
			TestTrue(TEXT("cult protected"), Sided.StoryFlags.Contains(FName(TEXT("cult_protected"))));
		}
		Sided.EndTalk();
		if (TestTrue(TEXT("Hollis after"), StoryTestTalkTo(Sided, Data, Hollis)))
		{
			StoryTestChoose(Sided, Data, TEXT("About the missing folk"));
			TestFalse(TEXT("no report once the quest is over"), StoryTestOffers(Sided, TEXT("The chapel's priest")));
		}
	}

	// Same seed, same choices: the same story.
	FSimWorldCampaign Again;
	StoryTestStart(Again, Data, Seed);
	StoryTestInvestigate(*this, Again, Data);
	TestEqual(TEXT("same seed and choices, same history"), StoryTestDigest(Again), StoryTestDigest(Campaign));

	// History along the way: NPCs met, zones entered, clues, quest changes.
	TestTrue(TEXT("met Hollis and Aldric"), StoryTestEvents(Campaign, ESimStoryEventType::NpcMet) >= 2);
	TestTrue(TEXT("zones entered"), StoryTestEvents(Campaign, ESimStoryEventType::ZoneEntered) >= 1);
	TestEqual(TEXT("offered once"), StoryTestEvents(Campaign, ESimStoryEventType::QuestOffered), 1);
	TestEqual(TEXT("started once"), StoryTestEvents(Campaign, ESimStoryEventType::QuestStarted), 1);
	TestEqual(TEXT("one step change"), StoryTestEvents(Campaign, ESimStoryEventType::QuestStep), 1);
	TestEqual(TEXT("two clues"), StoryTestEvents(Campaign, ESimStoryEventType::ClueFound), 2);
	AddInfo(FString::Printf(TEXT("Seed %llu: %d history events, %d log lines"), Seed, Campaign.Story.Events.Num(), Campaign.Log.Num()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimStoryCluesTest, "Adventuring.Sim.Story.Clues", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimStoryCluesTest::RunTest(const FString& Parameters)
{
	FStoryTestData Data;
	if (!StoryTestLoad(*this, Data)) { return false; }
	const uint64 Seed = StoryTestSeed(Data);
	if (!TestTrue(TEXT("a world with Hollis and Aldric"), Seed != 0)) { return false; }
	FSimWorldCampaign Campaign;
	StoryTestStart(Campaign, Data, Seed);
	TArray<FString> Lines;

	// A clue found before the quest is still known; a flag set before it starts counts once it does.
	TestTrue(TEXT("clue before the quest"), Campaign.FindClue(FName(TEXT("aldric_nervous")), Lines));
	TestFalse(TEXT("a clue is found once"), Campaign.FindClue(FName(TEXT("aldric_nervous")), Lines));
	TestFalse(TEXT("unknown clue"), Campaign.FindClue(FName(TEXT("no_such_clue")), Lines));
	Campaign.SetStoryFlag(FName(TEXT("found_cult")));
	TestFalse(TEXT("flag clue waits for the quest"), Campaign.Story.HasClue(FName(TEXT("cult_below"))));
	TestFalse(TEXT("steps need an active quest"), Campaign.QuestAction(StoryQuest, FName(TEXT("step:report")), Lines));
	TestTrue(TEXT("start"), Campaign.QuestAction(StoryQuest, FName(TEXT("start")), Lines));
	TestTrue(TEXT("flag clue found at the start"), Campaign.Story.HasClue(FName(TEXT("cult_below"))));
	TestEqual(TEXT("two clues"), Campaign.Story.CluesFor(StoryConclusion), 2);
	TestEqual(TEXT("straight to the report"), Campaign.Story.StepOf(StoryQuest), FName(TEXT("report")));
	TestFalse(TEXT("can't start twice"), Campaign.QuestAction(StoryQuest, FName(TEXT("start")), Lines));
	TestTrue(TEXT("the lines say so"), Lines.ContainsByPredicate([](const FString& Line) { return Line.StartsWith(TEXT("New quest")); }));

	// Steps can be set by effects, and an "any" step moves on from either objective.
	TestTrue(TEXT("back to investigate"), Campaign.QuestAction(StoryQuest, FName(TEXT("step:investigate")), Lines));
	TestEqual(TEXT("and on again at once: the flag is still set"), Campaign.Story.StepOf(StoryQuest), FName(TEXT("report")));

	// Abandoning ends it.
	TestTrue(TEXT("abandon"), Campaign.QuestAction(StoryQuest, FName(TEXT("abandon")), Lines));
	TestEqual(TEXT("abandoned"), Campaign.Story.StatusOf(StoryQuest), ESimQuestStatus::Abandoned);
	TestFalse(TEXT("over is over"), Campaign.QuestAction(StoryQuest, FName(TEXT("end:exposed")), Lines));
	const FSimJournal Journal = SimStory::BuildJournal(Campaign);
	TestTrue(TEXT("journal: given up"), Journal.Finished.Num() == 1 && Journal.Finished[0].Status == ESimQuestStatus::Abandoned);

	// Rumours in the place's zone carry the well clue.
	FSimWorldCampaign Rumours;
	StoryTestStart(Rumours, Data, Seed);
	Rumours.QuestAction(StoryQuest, FName(TEXT("start")), Lines);
	const int32 Aldric = StoryTestNpc(Rumours, TEXT("brother_aldric"));
	int32 Teller = INDEX_NONE;
	if (TestTrue(TEXT("to Aldric's zone"), StoryTestTravel(Rumours, Data, Rumours.Npcs[Aldric].Zone)))
	{
		const FSimNpcVerbDef* Ask = Data.NpcRules.Verbs.FindByPredicate([](const FSimNpcVerbDef& Verb)
		{
			return Verb.Success.ContainsByPredicate([](const FSimNpcEffect& Effect) { return Effect.Kind == ESimNpcEffectKind::Rumor; }) && !Verb.Check.IsSet() && Verb.Cost == 0;
		});
		const FSimArea* Area = Rumours.CurrentArea();
		for (int32 Place = 0; Area && Ask && Place < Area->Locations.Num() && !Rumours.Story.HasClue(FName(TEXT("old_well"))); ++Place)
		{
			FString Message;
			Rumours.GoTo(Place, Message);
			StoryTestSettle(Rumours, Data);
			for (const int32 Npc : Rumours.NpcsHere())
			{
				if (Rumours.VerbBlocked(Npc, Ask->Id).IsEmpty() && Rumours.Interact(Npc, Ask->Id, Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message)
					&& Rumours.Story.HasClue(FName(TEXT("old_well"))))
				{
					Teller = Npc;
					break;
				}
			}
		}
		if (Ask)
		{
			TestTrue(TEXT("someone in the zone passes on the well clue"), Teller != INDEX_NONE && Rumours.Npcs[Teller].Zone == Rumours.Npcs[Aldric].Zone);
		}
		else
		{
			AddWarning(TEXT("No free rumour verb in interactions.json: rumour clues untested"));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimStoryDeadlineTest, "Adventuring.Sim.Story.Deadline", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimStoryDeadlineTest::RunTest(const FString& Parameters)
{
	FStoryTestData Data;
	if (!StoryTestLoad(*this, Data)) { return false; }
	const uint64 Seed = StoryTestSeed(Data);
	FSimWorldCampaign Campaign;
	if (!TestTrue(TEXT("starts"), Seed != 0 && StoryTestStart(Campaign, Data, Seed))) { return false; }
	TArray<FString> Lines;
	Campaign.QuestAction(StoryQuest, FName(TEXT("start")), Lines);
	const int32 Deadline = Campaign.Story.FindQuest(StoryQuest)->DeadlineDay;
	TestEqual(TEXT("12 days"), Deadline, Campaign.Clock.Day + 12);
	int32 Rests = 0;
	while (Campaign.Clock.Day <= Deadline && Rests < 40)
	{
		StoryTestSettle(Campaign, Data);
		FString Message;
		TestEqual(TEXT("open until the deadline passes"), Campaign.Story.StatusOf(StoryQuest), ESimQuestStatus::Active);
		Campaign.LongRest(Data.Party, Data.PartyRules, Message);
		++Rests;
	}
	StoryTestSettle(Campaign, Data);
	TestEqual(TEXT("failed"), Campaign.Story.StatusOf(StoryQuest), ESimQuestStatus::Failed);
	TestEqual(TEXT("too late"), Campaign.Story.FindQuest(StoryQuest)->Outcome, FName(TEXT("too_late")));
	TestEqual(TEXT("failure in the history"), StoryTestEvents(Campaign, ESimStoryEventType::QuestFailed), 1);
	TestTrue(TEXT("rests in the history"), StoryTestEvents(Campaign, ESimStoryEventType::LongRest) >= 12);
	const FSimJournal Journal = SimStory::BuildJournal(Campaign);
	TestTrue(TEXT("journal: failed, with its text"), Journal.Finished.Num() == 1 && Journal.Finished[0].OutcomeText.Contains(TEXT("too long")));
	TestFalse(TEXT("rests aren't on the timeline"), Journal.Timeline.ContainsByPredicate([](const FSimStoryEvent& Event) { return Event.Type == ESimStoryEventType::LongRest; }));
	TestTrue(TEXT("the failure is"), Journal.Timeline.ContainsByPredicate([](const FSimStoryEvent& Event) { return Event.Type == ESimStoryEventType::QuestFailed; }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimStoryRewardTest, "Adventuring.Sim.Story.Rewards", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimStoryRewardTest::RunTest(const FString& Parameters)
{
	FStoryTestData Data;
	if (!StoryTestLoad(*this, Data)) { return false; }
	FSimWorldCampaign Campaign;
	if (!TestTrue(TEXT("starts"), StoryTestStart(Campaign, Data, 3))) { return false; }
	TestEqual(TEXT("gates"), SimStory::BandLevel(FName(TEXT("uncommon"))) * 100 + SimStory::BandLevel(FName(TEXT("rare"))) * 10
		+ SimStory::BandLevel(FName(TEXT("legendary"))), 2 * 100 + 5 * 10 + 11);
	TArray<FString> Lines;
	const int32 Coin = Campaign.Coin;
	FSimRewardSpec Legendary;
	Legendary.Coin = 10;
	Legendary.Pick = 3;
	Legendary.Band = FName(TEXT("legendary"));
	FSimRewardSpec Uncommon;
	Uncommon.Pick = 3;
	Uncommon.Band = FName(TEXT("uncommon"));
	FSimRewardSpec RarePack;
	RarePack.Packs = 1;
	RarePack.Band = FName(TEXT("rare"));
	FSimRewardSpec Gear;
	Gear.Gear = FName(TEXT("longsword"));
	FSimRewardSpec Silver;
	Silver.Coin = 7;
	Campaign.GrantReward(Legendary, NAME_None, TEXT("a"), Lines);
	Campaign.GrantReward(Uncommon, NAME_None, TEXT("b"), Lines);
	Campaign.GrantReward(RarePack, NAME_None, TEXT("c"), Lines);
	Campaign.GrantReward(Gear, NAME_None, TEXT("d"), Lines);
	Campaign.GrantReward(Silver, NAME_None, TEXT("e"), Lines);
	TestEqual(TEXT("coin at once"), Campaign.Coin, Coin + 17);
	TestEqual(TEXT("four grants queued (coin isn't one)"), Campaign.Story.Rewards.Num(), 4);
	TestEqual(TEXT("level 1: the gear only"), Campaign.Story.TakeRewards(1).Num(), 1);
	TestEqual(TEXT("level 2: the uncommon pick"), Campaign.Story.TakeRewards(2).Num(), 1);
	TestEqual(TEXT("level 4: nothing new"), Campaign.Story.TakeRewards(4).Num(), 0);
	TestEqual(TEXT("level 5: the rare pack"), Campaign.Story.TakeRewards(5).Num(), 1);
	TestEqual(TEXT("a Legendary waits"), Campaign.Story.Rewards.Num(), 1);
	const TArray<FSimRewardGrant> Late = Campaign.Story.TakeRewards(11);
	TestTrue(TEXT("level 11: the legendary pick"), Late.Num() == 1 && Late[0].Reward.Band == FName(TEXT("legendary")) && Late[0].Reward.Coin == 0);
	TestEqual(TEXT("reward events"), StoryTestEvents(Campaign, ESimStoryEventType::RewardGained), 5);
	TestEqual(TEXT("described"), Uncommon.Describe(), FString(TEXT("a pick of 3 uncommon cards")));
	const FSimRewardSpec Rank = SimStory::RankReward(ESimQuestRank::Epic);
	TestTrue(TEXT("an epic vow pays a Legendary pick"), Rank.Band == FName(TEXT("legendary")) && Rank.Pick == 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimStoryHistoryTest, "Adventuring.Sim.Story.History", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimStoryHistoryTest::RunTest(const FString& Parameters)
{
	FStoryTestData Data;
	if (!StoryTestLoad(*this, Data)) { return false; }

	// The fight summary: who went down, who nearly did, who dropped the most.
	FSimState End;
	const auto AddUnit = [&End](const TCHAR* Name, ESimTeam Team, int32 HP, int32 MaxHP)
	{
		FSimUnit& Unit = End.Units.AddDefaulted_GetRef();
		Unit.Name = Name;
		Unit.Team = Team;
		Unit.HP = HP;
		Unit.Stats.MaxHP = MaxHP;
	};
	AddUnit(TEXT("Bran"), ESimTeam::Party, 0, 40);
	AddUnit(TEXT("Ysolde"), ESimTeam::Party, 6, 30);
	AddUnit(TEXT("Corin"), ESimTeam::Party, 25, 30);
	AddUnit(TEXT("Goblin"), ESimTeam::Enemy, 0, 10);
	FSimFightResult Result;
	Result.Winner = ESimTeam::Party;
	Result.PartyAlive = 2;
	FSimUnitFightStats& Corin = Result.UnitStats.AddDefaulted_GetRef();
	Corin.Name = TEXT("Corin");
	Corin.Team = ESimTeam::Party;
	Corin.Downs = 3;
	FSimFightSummary Summary = SimStory::SummarizeFight(Result, End);
	TestEqual(TEXT("downed"), Summary.Downed, TArray<FString>{ TEXT("Bran") });
	TestEqual(TEXT("near death"), Summary.NearDeath, TArray<FString>{ TEXT("Ysolde") });
	TestTrue(TEXT("top hero"), Summary.TopHero == TEXT("Corin") && Summary.TopDowns == 3);
	TestFalse(TEXT("won, not fled"), Summary.bFled);

	// Into a campaign: fights won with a summary, fled, a boss; travel and rests.
	FSimWorldCampaign Campaign;
	if (!TestTrue(TEXT("starts"), StoryTestStart(Campaign, Data, 5))) { return false; }
	TestTrue(TEXT("the start zone is entered"), StoryTestEvents(Campaign, ESimStoryEventType::ZoneEntered) >= 1);
	int32 Fights = 0;
	for (int32 Zone = 0; Zone < Campaign.World.Zones.Num() && Fights < 3; ++Zone)
	{
		if (Zone == Campaign.Zone || Campaign.World.Zones[Zone].bSecret)
		{
			continue;
		}
		FString Message;
		Campaign.RevealAll();
		Campaign.LeaveArea(Message);
		if (!Campaign.SetOut(Zone, Message))
		{
			continue;
		}
		for (int32 Guard = 0; Guard < 200 && Campaign.Phase != ESimCampaignPhase::InArea && Campaign.Phase != ESimCampaignPhase::Over; ++Guard)
		{
			if (Campaign.Phase == ESimCampaignPhase::Travelling)
			{
				Campaign.CommitTravel(Data.Party, Data.PartyRules);
			}
			else if (Campaign.Phase == ESimCampaignPhase::FightPending)
			{
				FName Scenario;
				Campaign.TakePendingFight(Scenario);
				// First fight: won with the summary; second: fled; third and on: won as a boss.
				FSimFightSummary Fight = Summary;
				Fight.bBoss = Fights >= 2;
				Campaign.FightFinished(Fights != 1, false, Fights == 1 ? nullptr : &Fight);
				++Fights;
			}
		}
	}
	FString Message;
	StoryTestSettle(Campaign, Data);
	Campaign.LongRest(Data.Party, Data.PartyRules, Message);
	StoryTestSettle(Campaign, Data);
	AddInfo(FString::Printf(TEXT("%d fights on the road; %d history events"), Fights, Campaign.Story.Events.Num()));
	TestTrue(TEXT("zones entered on the way"), StoryTestEvents(Campaign, ESimStoryEventType::ZoneEntered) >= 2);
	TestTrue(TEXT("a rest"), StoryTestEvents(Campaign, ESimStoryEventType::LongRest) >= 1);
	if (Fights >= 1)
	{
		TestTrue(TEXT("a fight won"), StoryTestEvents(Campaign, ESimStoryEventType::FightWon) >= 1);
		TestTrue(TEXT("Bran went down"), Campaign.Story.Events.ContainsByPredicate([](const FSimStoryEvent& Event)
		{
			return Event.Type == ESimStoryEventType::HeroDowned && Event.Heroes.Contains(TEXT("Bran"));
		}));
		TestTrue(TEXT("Ysolde nearly died"), StoryTestEvents(Campaign, ESimStoryEventType::HeroNearDeath) >= 1);
		const FSimStoryEvent* Won = Campaign.Story.Events.FindByPredicate([](const FSimStoryEvent& Event) { return Event.Type == ESimStoryEventType::FightWon; });
		TestTrue(TEXT("the win names its scenario and top hero"), Won && !Won->Unit.IsNone() && Won->Heroes.Contains(TEXT("Corin")) && Won->Value == 3);
	}
	if (Fights >= 2)
	{
		TestTrue(TEXT("a fight fled"), StoryTestEvents(Campaign, ESimStoryEventType::FightFled) >= 1);
	}
	if (Fights >= 3)
	{
		TestTrue(TEXT("a boss"), StoryTestEvents(Campaign, ESimStoryEventType::BossDefeated) >= 1);
	}
	else
	{
		AddWarning(FString::Printf(TEXT("Only %d road fights on seed 5: boss events untested"), Fights));
	}

	// Events are stamped in order; the timeline leaves the routine out.
	bool bOrdered = true;
	for (int32 Index = 1; Index < Campaign.Story.Events.Num(); ++Index)
	{
		bOrdered = bOrdered && Campaign.Story.Events[Index].Day >= Campaign.Story.Events[Index - 1].Day;
	}
	TestTrue(TEXT("days in order"), bOrdered);
	const FSimJournal Journal = SimStory::BuildJournal(Campaign);
	TestFalse(TEXT("no wins or rests on the timeline"), Journal.Timeline.ContainsByPredicate([](const FSimStoryEvent& Event)
	{
		return Event.Type == ESimStoryEventType::FightWon || Event.Type == ESimStoryEventType::LongRest;
	}));
	TestTrue(TEXT("zones on the timeline"), Journal.Timeline.ContainsByPredicate([](const FSimStoryEvent& Event) { return Event.Type == ESimStoryEventType::ZoneEntered; }));
	return true;
}

// ---- Story step 2: factions, reputation, threat clocks, hooks ----

namespace
{
	const FName WellClock(TEXT("the_well_hungers"));
	const FName Garrison(TEXT("garrison"));
	const FName WellCult(TEXT("well_cult"));

	/** The content's clock with its dice taken out (no daily turns), and optionally made primary or given other ticks. */
	FSimStoryRules StoryTestFronts(const FStoryTestData& Data, bool bPrimary, int32 OnFlee, int32 Daily, FName ScoutRole)
	{
		FSimStoryRules Rules = Data.StoryRules;
		for (FSimClockDef& Clock : Rules.Clocks)
		{
			Clock.DailyPercent = Daily;
			Clock.TickOnFlee = OnFlee;
			Clock.bPrimary = bPrimary;
			Clock.bDoomEndsCampaign = bPrimary;
			Clock.RevealScoutRole = ScoutRole;
		}
		return Rules;
	}

	bool StoryTestStartWith(FSimWorldCampaign& Campaign, FStoryTestData& Data, const FSimStoryRules& Rules, uint64 Seed)
	{
		TArray<FString> Errors;
		Campaign.StoryRules = Rules;
		if (!Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Seed, Errors))
		{
			return false;
		}
		Campaign.SetSenses(SimArea::Senses(Data.Utility, Data.Sheets, Data.Party));
		return true;
	}

	void StoryTestRest(FSimWorldCampaign& Campaign, FStoryTestData& Data, int32 Rests)
	{
		for (int32 Rest = 0; Rest < Rests; ++Rest)
		{
			StoryTestSettle(Campaign, Data);
			FString Message;
			Campaign.LongRest(Data.Party, Data.PartyRules, Message);
			StoryTestSettle(Campaign, Data);
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimStoryFrontsLoadTest, "Adventuring.Sim.Story.Fronts.Load", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimStoryFrontsLoadTest::RunTest(const FString& Parameters)
{
	FStoryTestData Data;
	if (!StoryTestLoad(*this, Data)) { return false; }
	TestEqual(TEXT("two factions"), Data.StoryRules.Factions.Num(), 2);
	const FSimClockDef* Clock = Data.StoryRules.FindClock(WellClock);
	if (!TestNotNull(TEXT("the well clock"), Clock)) { return false; }
	TestTrue(TEXT("6 segments, 2 portents, a doom"), Clock->Segments == 6 && Clock->Portents.Num() == 2 && !Clock->DoomText.IsEmpty());
	TestTrue(TEXT("hidden, revealed by clues and rumour"), !Clock->bPrimary && !Clock->bStartRevealed && Clock->RevealClues.Num() == 2 && Clock->RevealRumorRole == FName(TEXT("place")));
	const FSimQuestOutcome* Exposed = Data.StoryRules.FindQuest(StoryQuest)->FindOutcome(FName(TEXT("exposed")));
	TestTrue(TEXT("exposing ends the clock and moves reputation"), Exposed && Exposed->Clocks.FindRef(WellClock) == -6 && Exposed->Reputation.FindRef(Garrison) == 20);

	// Bands.
	TestEqual(TEXT("-100 hated"), SimStory::ReputationBand(-100), FName(TEXT("hated")));
	TestEqual(TEXT("-20 disliked"), SimStory::ReputationBand(-20), FName(TEXT("disliked")));
	TestEqual(TEXT("0 neutral"), SimStory::ReputationBand(0), FName(TEXT("neutral")));
	TestEqual(TEXT("20 liked"), SimStory::ReputationBand(20), FName(TEXT("liked")));
	TestEqual(TEXT("60 honoured"), SimStory::ReputationBand(60), FName(TEXT("honoured")));

	// Broken fronts are caught.
	{
		FSimStoryRules Rules = Data.StoryRules;
		Rules.Factions.Reset();
		Rules.Clocks.Reset();
		TArray<FString> Errors;
		TArray<FString> Warnings;
		FSimStoryRules::LoadFrontsFromStrings(
			TEXT("{\"factions\":[{\"id\":\"a\",\"name\":\"A\",\"rivals\":[\"zed\"],\"members\":{\"npcs\":[\"nobody\"]}},{\"id\":\"garrison\",\"name\":\"G\"},{\"id\":\"well_cult\",\"name\":\"W\"}]}"),
			TEXT("{\"clocks\":[")
			TEXT("{\"id\":\"c1\",\"name\":\"One\",\"faction\":\"ghosts\",\"segments\":4,\"roles\":{\"p\":{\"zoneKinds\":[\"town\"]}},")
			TEXT("\"portents\":[{\"at\":4,\"text\":\"late\",\"changes\":[{\"danger\":1,\"role\":\"q\"}]}],\"doom\":{\"text\":\"D\",\"endsCampaign\":true}},")
			TEXT("{\"id\":\"c2\",\"name\":\"Two\",\"primary\":true,\"startRevealed\":true,\"segments\":4,\"doom\":{\"text\":\"D\"}},")
			TEXT("{\"id\":\"the_well_hungers\",\"name\":\"Three\",\"primary\":true,\"segments\":4,\"doom\":{\"text\":\"D\",\"changes\":[{\"teleport\":1}]}}")
			TEXT("]}"),
			Rules, Errors);
		TestTrue(TEXT("startRevealed reads from the data"), Rules.FindClock(FName(TEXT("c2"))) && Rules.FindClock(FName(TEXT("c2")))->bStartRevealed
			&& Rules.FindClock(FName(TEXT("c1"))) && !Rules.FindClock(FName(TEXT("c1")))->bStartRevealed);
		TestTrue(TEXT("unknown change kind refused at load"), Errors.ContainsByPredicate([](const FString& E) { return E.Contains(TEXT("world change")); }));
		Errors.Reset();
		Rules.Validate(Data.NpcRules, Data.WorldRules, Errors, Warnings);
		const auto Has = [&Errors](const TCHAR* What) { return Errors.ContainsByPredicate([What](const FString& E) { return E.Contains(What); }); };
		TestTrue(TEXT("unknown rival"), Has(TEXT("zed")));
		TestTrue(TEXT("unknown member"), Has(TEXT("nobody")));
		TestTrue(TEXT("unknown faction"), Has(TEXT("ghosts")));
		TestTrue(TEXT("only the primary doom ends the campaign"), Has(TEXT("only the primary")));
		TestTrue(TEXT("an ending doom needs warning"), Has(TEXT("at least 2 portents")));
		TestTrue(TEXT("portent at the doom"), Has(TEXT("rising segments")));
		TestTrue(TEXT("unknown change role"), Has(TEXT("unknown role 'q'")));
		TestTrue(TEXT("one primary"), Has(TEXT("only one clock can be primary")));
	}

	// The step 2 effects and conditions parse.
	{
		FSimNpcRules Npc;
		TArray<FString> Errors;
		FSimNpcRules::LoadFromStrings(TEXT("{\"axes\":[],\"attitudeBands\":[{\"id\":\"neutral\",\"min\":-100}],\"archetypes\":[{\"id\":\"x\"}],\"fallbackArchetype\":\"x\"}"),
			TEXT("{\"verbs\":[]}"),
			TEXT("{\"trees\":[{\"id\":\"t\",\"start\":\"a\",\"nodes\":[{\"id\":\"a\",\"line\":\"Hi\",\"options\":[")
			TEXT("{\"text\":\"1\",\"conditions\":{\"clock\":{\"the_well_hungers\":2},\"reputation\":{\"garrison\":\"liked\",\"well_cult\":-30},\"reveal\":[\"the_well_hungers\"],\"hook\":{\"cult_debt\":1}},")
			TEXT("\"effects\":[{\"clock\":{\"the_well_hungers\":-1}},{\"reputation\":{\"garrison\":10}},{\"reveal\":\"the_well_hungers\"},{\"hook\":\"cult_debt\"}],\"next\":\"end\"}")
			TEXT("]}]}]}"),
			Npc, Errors);
		TestEqual(TEXT("the good tree loads clean"), Errors.Num(), 0);
		{
			FSimNpcRules Broken;
			TArray<FString> BrokenErrors;
			FSimNpcRules::LoadFromStrings(TEXT("{\"axes\":[],\"attitudeBands\":[{\"id\":\"neutral\",\"min\":-100}],\"archetypes\":[{\"id\":\"x\"}],\"fallbackArchetype\":\"x\"}"),
				TEXT("{\"verbs\":[]}"),
				TEXT("{\"trees\":[{\"id\":\"t\",\"start\":\"a\",\"nodes\":[{\"id\":\"a\",\"line\":\"Hi\",\"options\":[")
				TEXT("{\"text\":\"2\",\"conditions\":{\"reputation\":{\"garrison\":\"adored\"}},\"effects\":[{\"clock\":{\"a\":1,\"b\":2}}],\"next\":\"end\"}")
				TEXT("]}]}]}"),
				Broken, BrokenErrors);
			const auto Has = [&BrokenErrors](const TCHAR* What) { return BrokenErrors.ContainsByPredicate([What](const FString& E) { return E.Contains(What); }); };
			TestTrue(TEXT("unknown band"), Has(TEXT("reputation condition 'garrison'")));
			TestTrue(TEXT("a clock effect names one clock"), Has(TEXT("'clock' takes")));
		}
		if (!TestTrue(TEXT("the option is there"), Npc.Trees.Num() == 1 && Npc.Trees[0].Nodes.Num() == 1 && Npc.Trees[0].Nodes[0].Options.Num() == 1)) { return false; }
		const FSimDialogueOption& First = Npc.Trees[0].Nodes[0].Options[0];
		TestEqual(TEXT("clock condition"), First.Conditions.ClockMin.FindRef(WellClock), 2);
		TestEqual(TEXT("band floor"), First.Conditions.ReputationMin.FindRef(Garrison), 20);
		TestEqual(TEXT("number floor"), First.Conditions.ReputationMin.FindRef(WellCult), -30);
		TestTrue(TEXT("reveal and hook conditions"), First.Conditions.Revealed.Contains(WellClock) && First.Conditions.HookMin.FindRef(FName(TEXT("cult_debt"))) == 1);
		TestTrue(TEXT("four effects"), First.Effects.Num() == 4 && First.Effects[0].Kind == ESimNpcEffectKind::Clock && First.Effects[0].Amount == -1
			&& First.Effects[1].Kind == ESimNpcEffectKind::Reputation && First.Effects[1].Amount == 10 && First.Effects[2].Kind == ESimNpcEffectKind::Reveal
			&& First.Effects[3].Kind == ESimNpcEffectKind::Hook && First.Effects[3].Amount == 1);

		FSimStory Story;
		FSimNpc Someone;
		TestFalse(TEXT("nothing holds yet"), SimNpc::ConditionsHold(Npc, Someone, First.Conditions, TArray<FName>(), &Story));
		FSimClockState& State = Story.Clocks.AddDefaulted_GetRef();
		State.Clock = WellClock;
		State.Filled = 2;
		State.bRevealed = true;
		Story.Reputation.Add(Garrison, 20);
		Story.Reputation.Add(WellCult, -30);
		Story.Hooks.Add(FName(TEXT("cult_debt")), 1);
		TestTrue(TEXT("all hold"), SimNpc::ConditionsHold(Npc, Someone, First.Conditions, TArray<FName>(), &Story));
		Story.Reputation.Add(Garrison, 19);
		TestFalse(TEXT("19 isn't liked"), SimNpc::ConditionsHold(Npc, Someone, First.Conditions, TArray<FName>(), &Story));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimStoryReputationTest, "Adventuring.Sim.Story.Fronts.Reputation", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimStoryReputationTest::RunTest(const FString& Parameters)
{
	FStoryTestData Data;
	if (!StoryTestLoad(*this, Data)) { return false; }
	const uint64 Seed = StoryTestSeed(Data);
	FSimWorldCampaign Campaign;
	if (!TestTrue(TEXT("starts"), Seed != 0 && StoryTestStart(Campaign, Data, Seed))) { return false; }
	const int32 Hollis = StoryTestNpc(Campaign, TEXT("captain_hollis"));
	const int32 Aldric = StoryTestNpc(Campaign, TEXT("brother_aldric"));
	TestEqual(TEXT("garrison starts at 0"), Campaign.Story.ReputationWith(Garrison), 0);
	TestEqual(TEXT("the cult at -10"), Campaign.Story.ReputationWith(WellCult), -10);
	TestTrue(TEXT("members"), Campaign.IsFactionMember(Garrison, Campaign.Npcs[Hollis]) && Campaign.IsFactionMember(WellCult, Campaign.Npcs[Aldric])
		&& !Campaign.IsFactionMember(Garrison, Campaign.Npcs[Aldric]));

	const int32 HollisBefore = Campaign.Npcs[Hollis].Attitude;
	const int32 AldricBefore = Campaign.Npcs[Aldric].Attitude;
	TArray<FString> Lines;
	Campaign.ChangeReputation(Garrison, 30, Lines);
	TestEqual(TEXT("liked by the garrison"), Campaign.Story.ReputationWith(Garrison), 30);
	TestEqual(TEXT("the rival loses half"), Campaign.Story.ReputationWith(WellCult), -25);
	TestEqual(TEXT("members warm by half"), Campaign.Npcs[Hollis].Attitude, FMath::Min(100, HollisBefore + 15));
	TestEqual(TEXT("rival members cool"), Campaign.Npcs[Aldric].Attitude, AldricBefore - 7);
	TestEqual(TEXT("two band changes: garrison to liked, the cult to disliked"), StoryTestEvents(Campaign, ESimStoryEventType::ReputationBand), 2);
	Campaign.ChangeReputation(Garrison, 500, Lines);
	TestEqual(TEXT("capped at 100"), Campaign.Story.ReputationWith(Garrison), 100);

	const FSimJournal Journal = SimStory::BuildJournal(Campaign);
	const FSimJournalFaction* Entry = Journal.Factions.FindByPredicate([](const FSimJournalFaction& Each) { return Each.Id == Garrison; });
	TestTrue(TEXT("journal: honoured by the garrison"), Entry && Entry->Reputation == 100 && Entry->Band == FName(TEXT("honoured")));

	// Quest endings move reputation and the clock: exposing the cult ends its clock.
	FSimWorldCampaign Expose;
	StoryTestStart(Expose, Data, Seed);
	Expose.QuestAction(StoryQuest, FName(TEXT("start")), Lines);
	Expose.QuestAction(StoryQuest, FName(TEXT("end:exposed")), Lines);
	TestEqual(TEXT("garrison +20 then +15 from the cult's loss"), Expose.Story.ReputationWith(Garrison), 35);
	TestEqual(TEXT("cult -10 -10 -30"), Expose.Story.ReputationWith(WellCult), -50);
	TestTrue(TEXT("the well clock is ended"), Expose.Story.FindClock(WellClock) && Expose.Story.FindClock(WellClock)->bStopped);
	StoryTestRest(Expose, Data, 6);
	TestEqual(TEXT("an ended clock stays still"), Expose.Story.ClockFilled(WellClock), 0);

	FSimWorldCampaign Side;
	StoryTestStart(Side, Data, Seed);
	Side.QuestAction(StoryQuest, FName(TEXT("start")), Lines);
	Side.QuestAction(StoryQuest, FName(TEXT("end:sided_with_cult")), Lines);
	TestEqual(TEXT("the cult likes you"), Side.Story.ReputationWith(WellCult), 30);
	TestEqual(TEXT("the garrison doesn't"), Side.Story.ReputationWith(Garrison), -35);
	TestEqual(TEXT("and the well draws nearer"), Side.Story.ClockFilled(WellClock), 1);

	// Hooks.
	Side.AdvanceHook(FName(TEXT("cult_debt")), 1, Lines);
	Side.AdvanceHook(FName(TEXT("cult_debt")), 1, Lines);
	TestEqual(TEXT("hook at stage 2"), Side.Story.HookStage(FName(TEXT("cult_debt"))), 2);
	TestEqual(TEXT("hook events"), StoryTestEvents(Side, ESimStoryEventType::HookAdvanced), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimStoryClockTest, "Adventuring.Sim.Story.Fronts.Clock", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimStoryClockTest::RunTest(const FString& Parameters)
{
	FStoryTestData Data;
	if (!StoryTestLoad(*this, Data)) { return false; }
	const uint64 Seed = StoryTestSeed(Data);
	if (!TestTrue(TEXT("a world with Aldric"), Seed != 0)) { return false; }
	TArray<FString> Lines;

	// Hidden at the start: ticking by rests, warning signs that change the world, revealed by a clue.
	FSimWorldCampaign Campaign;
	StoryTestStartWith(Campaign, Data, StoryTestFronts(Data, false, 0, 0, NAME_None), Seed);
	const int32 Aldric = StoryTestNpc(Campaign, TEXT("brother_aldric"));
	const int32 Place = Campaign.Npcs[Aldric].Zone;
	const int32 BaseDanger = Campaign.World.Zones[Place].Danger;
	TestEqual(TEXT("bound to Aldric's zone"), Campaign.ClockRoleZone(WellClock, FName(TEXT("place"))), Place);
	TestFalse(TEXT("hidden"), Campaign.Story.IsRevealed(WellClock));
	TestEqual(TEXT("not in the journal"), SimStory::BuildJournal(Campaign).Clocks.Num(), 0);
	StoryTestRest(Campaign, Data, 3);
	TestEqual(TEXT("3 rests: 1 segment"), Campaign.Story.ClockFilled(WellClock), 1);
	StoryTestRest(Campaign, Data, 3);
	TestEqual(TEXT("6 rests: 2 segments (one every 3 rests: Sam, 2026-12-05)"), Campaign.Story.ClockFilled(WellClock), 2);
	TestEqual(TEXT("the first portent, seen though the clock is hidden"), StoryTestEvents(Campaign, ESimStoryEventType::Portent), 1);
	TestTrue(TEXT("the omen is in the log"), Campaign.Log.ContainsByPredicate([](const FSimWorldLogEntry& Entry) { return !Entry.bHidden && Entry.Text.StartsWith(TEXT("Omen: ")); }));
	TestTrue(TEXT("rooms closed there"), Campaign.Story.ZoneChanges.ContainsByPredicate([Place](const FSimZoneChange& Change)
	{
		return Change.Zone == Place && Change.Kind == ESimWorldChangeKind::CloseService && Change.Name == FName(TEXT("room"));
	}));
	if (StoryTestTravel(Campaign, Data, Place))
	{
		bool bRooms = false;
		for (const FSimNpc& Npc : Campaign.Npcs)
		{
			bRooms = bRooms || (Npc.Zone == Place && Npc.Services.Contains(FName(TEXT("room"))));
		}
		TestFalse(TEXT("nobody there rents rooms now"), bRooms);
	}
	TestTrue(TEXT("a clue reveals it"), Campaign.FindClue(FName(TEXT("old_well")), Lines) && Campaign.Story.IsRevealed(WellClock));
	FSimJournal Journal = SimStory::BuildJournal(Campaign);
	if (TestEqual(TEXT("in the journal now"), Journal.Clocks.Num(), 1))
	{
		TestTrue(TEXT("its name filled, 2 of 6, the last omen"), Journal.Clocks[0].Name.Contains(Campaign.World.Zones[Place].Name) && Journal.Clocks[0].Filled == 2
			&& Journal.Clocks[0].Segments == 6 && Journal.Clocks[0].LastPortent.Contains(TEXT("bar their doors")));
	}
	TestTrue(TEXT("on to 4"), Campaign.AdvanceClock(WellClock, 2, Lines));
	TestEqual(TEXT("the dead walk: danger up"), Campaign.World.Zones[Place].Danger, BaseDanger + 1);
	TestEqual(TEXT("the shift is recorded"), Campaign.Story.DangerShift(Place), 1);
	TestTrue(TEXT("set back"), Campaign.AdvanceClock(WellClock, -1, Lines));
	TestTrue(TEXT("forward again"), Campaign.AdvanceClock(WellClock, 1, Lines));
	TestEqual(TEXT("each portent fires once"), StoryTestEvents(Campaign, ESimStoryEventType::Portent), 2);
	TestTrue(TEXT("to the doom"), Campaign.AdvanceClock(WellClock, 5, Lines));
	TestTrue(TEXT("doom"), Campaign.Story.FindClock(WellClock)->bDoom && Campaign.StoryFlags.Contains(FName(TEXT("well_opened"))));
	TestEqual(TEXT("doom: danger up again"), Campaign.World.Zones[Place].Danger, BaseDanger + 2);
	TestNotEqual(TEXT("a side front's doom doesn't end the campaign"), Campaign.Phase, ESimCampaignPhase::Over);
	TestFalse(TEXT("a doomed clock is done"), Campaign.AdvanceClock(WellClock, -1, Lines));

	// The primary clock: hidden by default like the rest, and its doom ends the campaign.
	FSimWorldCampaign Primary;
	StoryTestStartWith(Primary, Data, StoryTestFronts(Data, true, 0, 0, NAME_None), Seed);
	TestTrue(TEXT("primary: hidden at the start too"), !Primary.Story.IsRevealed(WellClock) && SimStory::BuildJournal(Primary).Clocks.Num() == 0);

	// 'startRevealed' shows a clock from the start.
	{
		FSimStoryRules Rules = StoryTestFronts(Data, false, 0, 0, NAME_None);
		Rules.Clocks[0].bStartRevealed = true;
		FSimWorldCampaign Shown;
		StoryTestStartWith(Shown, Data, Rules, Seed);
		TestTrue(TEXT("startRevealed: shown from the start"), Shown.Story.IsRevealed(WellClock) && SimStory::BuildJournal(Shown).Clocks.Num() == 1);
	}
	Primary.AdvanceClock(WellClock, 6, Lines);
	TestEqual(TEXT("the primary doom ends the campaign"), Primary.Phase, ESimCampaignPhase::Over);

	// A daily turn can tick a clock (here 100%).
	FSimWorldCampaign Daily;
	StoryTestStartWith(Daily, Data, StoryTestFronts(Data, false, 0, 100, NAME_None), Seed);
	const int32 Day = Daily.Clock.Day;
	StoryTestRest(Daily, Data, 1);
	TestTrue(TEXT("a rest (no rest tick yet) and a new day at 100%: 1 segment"), Daily.Clock.Day > Day && Daily.Story.ClockFilled(WellClock) == 1);

	// Running from a fight ticks a clock that gains on flight.
	FSimWorldCampaign Flee;
	StoryTestStartWith(Flee, Data, StoryTestFronts(Data, false, 2, 0, NAME_None), Seed);
	const int32 Home = Flee.Zone;
	int32 Away = Flee.ClockRoleZone(WellClock, FName(TEXT("place")));
	Away = Away != Home ? Away : (Home + 1) % Flee.World.Zones.Num();
	bool bFled = false;
	for (int32 Trip = 0; Trip < 30 && !bFled; ++Trip)
	{
		FString Message;
		Flee.RevealAll();
		Flee.LeaveArea(Message);
		if (!Flee.SetOut(Flee.Zone == Home ? Away : Home, Message))
		{
			break;
		}
		for (int32 Guard = 0; Guard < 200; ++Guard)
		{
			if (Flee.Phase == ESimCampaignPhase::Travelling)
			{
				Flee.CommitTravel(Data.Party, Data.PartyRules);
			}
			else if (Flee.Phase == ESimCampaignPhase::FightPending)
			{
				const int32 Before = Flee.Story.ClockFilled(WellClock);
				FName Scenario;
				Flee.TakePendingFight(Scenario);
				Flee.FightFinished(bFled, false);
				if (!bFled)
				{
					TestEqual(TEXT("running ticks it 2"), Flee.Story.ClockFilled(WellClock), FMath::Min(6, Before + 2));
					bFled = true;
				}
			}
			else
			{
				break;
			}
		}
	}
	TestTrue(TEXT("a fight came to run from"), bFled);

	FSimWorldCampaign Scout;
	StoryTestStartWith(Scout, Data, StoryTestFronts(Data, false, 0, 0, FName(TEXT("place"))), Seed);
	TestTrue(TEXT("hidden before scouting (unless the party starts there)"), !Scout.Story.IsRevealed(WellClock) || Scout.Zone == Scout.ClockRoleZone(WellClock, FName(TEXT("place"))));
	if (StoryTestTravel(Scout, Data, Scout.ClockRoleZone(WellClock, FName(TEXT("place")))))
	{
		TestTrue(TEXT("scouting its zone reveals it"), Scout.Story.IsRevealed(WellClock));
	}

	// Same seed, same choices, same faction turns.
	FSimWorldCampaign A;
	FSimWorldCampaign B;
	StoryTestStart(A, Data, Seed);
	StoryTestStart(B, Data, Seed);
	StoryTestRest(A, Data, 10);
	StoryTestRest(B, Data, 10);
	TestEqual(TEXT("same clock after the same rests"), A.Story.ClockFilled(WellClock), B.Story.ClockFilled(WellClock));
	TestEqual(TEXT("same history"), StoryTestDigest(A), StoryTestDigest(B));
	AddInfo(FString::Printf(TEXT("Content clock after 10 rests: %d of 6"), A.Story.ClockFilled(WellClock)));
	return true;
}

#endif
