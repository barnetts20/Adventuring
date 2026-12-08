// Adventuring - automation tests for the journal screen's text (narrative foundations step 6).

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimArea.h"
#include "SimCampaign.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimJournalView.h"
#include "SimNpc.h"
#include "SimSaga.h"
#include "SimSave.h"
#include "SimStory.h"
#include "SimWorld.h"
#include "SimWorldCampaign.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool JournalHas(const TArray<FSimJournalLine>& Lines, const FString& Text, ESimJournalStyle* OutStyle = nullptr)
	{
		for (const FSimJournalLine& Line : Lines)
		{
			if (Line.Text.Contains(Text))
			{
				if (OutStyle)
				{
					*OutStyle = Line.Style;
				}
				return true;
			}
		}
		return false;
	}

	int32 JournalIndexOf(const TArray<FSimJournalLine>& Lines, const FString& Text)
	{
		return Lines.IndexOfByPredicate([&Text](const FSimJournalLine& Line) { return Line.Text.Contains(Text); });
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimJournalViewTest, "Adventuring.Sim.Journal.View", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimJournalViewTest::RunTest(const FString& Parameters)
{
	TArray<FString> Errors;
	const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
	FSimContent Content;
	FSimWorldRules WorldRules;
	FSimAreaRules AreaRules;
	FSimNpcRules NpcRules;
	FSimStoryRules StoryRules;
	FSimContentLoader::LoadFromDirectory(Dir, Content, Errors);
	FSimWorldRules::LoadFromDirectory(Dir, WorldRules, Errors);
	FSimAreaRules::LoadFromDirectory(Dir, AreaRules, Errors);
	FSimNpcRules::LoadFromDirectory(Dir, NpcRules, Errors);
	FSimStoryRules::LoadFromDirectory(Dir, StoryRules, Errors);
	FSimCampaignRules PartyRules;
	FSimPartyState Party;
	SimCampaign::CreateParty(Content, { FName(TEXT("guardian_warrior")), FName(TEXT("mender_cleric")) }, 1, 5, 0, PartyRules, Party, Errors);
	SimNpc::RollHeroPersonalities(NpcRules, Party);
	SimNpc::RollHeroBackgrounds(NpcRules, Party, &Content);
	FSimWorldCampaign Campaign;
	Campaign.StoryRules = StoryRules;
	Campaign.Start(WorldRules, AreaRules, NpcRules, 5, Errors);
	for (const FString& Error : Errors)
	{
		AddError(Error);
	}
	if (Errors.Num() > 0) { return false; }

	TestEqual(TEXT("a tab's name"), FString(SimJournalView::TabName(ESimJournalTab::Threats)), FString(TEXT("Threats")));
	TestEqual(TEXT("a clock bar"), SimJournalView::ClockBar(3, 6), FString(TEXT("[###---]")));
	TestEqual(TEXT("a clock bar never overflows"), SimJournalView::ClockBar(9, 4), FString(TEXT("[####]")));

	// Every page says something, even on day one.
	for (int32 Tab = 0; Tab < static_cast<int32>(ESimJournalTab::Count); ++Tab)
	{
		const TArray<FSimJournalLine> Lines = SimJournalView::Lines(static_cast<ESimJournalTab>(Tab), Campaign, &Party, nullptr);
		TestTrue(FString::Printf(TEXT("%s: a header and something under it"), SimJournalView::TabName(static_cast<ESimJournalTab>(Tab))),
			Lines.Num() >= 2 && Lines[0].Style == ESimJournalStyle::Header);
	}
	TestTrue(TEXT("no profile: the first tale"), JournalHas(SimJournalView::Lines(ESimJournalTab::Legacy, Campaign, &Party, nullptr), TEXT("first tale")));

	// Quests: an active quest with its step, objectives and what is known.
	TArray<FString> Lines;
	const FName Quest(TEXT("missing_folk"));
	TestTrue(TEXT("offered"), Campaign.QuestAction(Quest, TEXT("offer"), Lines));
	TestTrue(TEXT("started"), Campaign.QuestAction(Quest, TEXT("start"), Lines));
	TestTrue(TEXT("a clue"), Campaign.FindClue(TEXT("old_well"), Lines));
	const FSimJournal Journal = SimStory::BuildJournal(Campaign);
	if (!TestEqual(TEXT("one open quest"), Journal.Active.Num(), 1)) { return false; }
	const TArray<FSimJournalLine> Quests = SimJournalView::Lines(ESimJournalTab::Quests, Campaign, &Party, nullptr);
	TestTrue(TEXT("its title"), JournalHas(Quests, Journal.Active[0].Title));
	TestTrue(TEXT("its step"), Journal.Active[0].StepText.IsEmpty() || JournalHas(Quests, Journal.Active[0].StepText));
	TestTrue(TEXT("an open objective"), Quests.ContainsByPredicate([](const FSimJournalLine& Line) { return Line.Text.StartsWith(TEXT("[ ]")) && Line.Indent == 2; }));
	TestTrue(TEXT("what we know"), JournalHas(Quests, TEXT("What we know")) && Journal.Active[0].Known.Num() > 0 && JournalHas(Quests, Journal.Active[0].Known[0]));

	// Threats: a known clock as a bar, factions with their standing.
	for (const FSimClockState& Clock : Campaign.Story.Clocks)
	{
		Campaign.RevealClock(Clock.Clock, Lines);
		Campaign.AdvanceClock(Clock.Clock, 1, Lines);
	}
	const TArray<FSimJournalLine> Threats = SimJournalView::Lines(ESimJournalTab::Threats, Campaign, &Party, nullptr);
	TestTrue(TEXT("a clock bar on the page"), Campaign.Story.Clocks.Num() == 0 || JournalHas(Threats, TEXT("[#")));
	TestTrue(TEXT("standing"), JournalHas(Threats, TEXT("Standing")));
	const FSimJournal Later = SimStory::BuildJournal(Campaign);
	TestTrue(TEXT("each faction"), Later.Factions.Num() == 0 || JournalHas(Threats, Later.Factions[0].Name));

	// History: newest first, under its day.
	Campaign.AddStoryEvent(ESimStoryEventType::SecretFound, TEXT("A loose stone behind the altar"));
	const TArray<FSimJournalLine> History = SimJournalView::Lines(ESimJournalTab::History, Campaign, &Party, nullptr);
	const int32 Newest = JournalIndexOf(History, TEXT("A loose stone"));
	const int32 Older = JournalIndexOf(History, Journal.Active[0].Title);
	TestTrue(TEXT("the newest event first"), Newest > 0 && (Older == INDEX_NONE || Newest < Older));
	TestTrue(TEXT("under its day"), JournalHas(History, FString::Printf(TEXT("Day %d"), Campaign.Clock.Day)));
	TestEqual(TEXT("events sit under the day"), Newest >= 0 ? History[Newest].Indent : -1, 1);

	// A generated story's frame on the Quests page; none without one.
	FSimSagaBible Bible;
	Bible.Premise = TEXT("The river towns are drowning in debt to a smiling stranger.");
	Bible.Vow = TEXT("Break the stranger's hold.");
	const TArray<FSimJournalLine> Framed = SimJournalView::Lines(ESimJournalTab::Quests, Campaign, &Party, nullptr, &Bible);
	TestTrue(TEXT("the premise"), JournalHas(Framed, Bible.Premise) && JournalHas(Framed, TEXT("The tale")));
	ESimJournalStyle VowStyle = ESimJournalStyle::Body;
	TestTrue(TEXT("the vow, in gold"), JournalHas(Framed, TEXT("Our vow: Break"), &VowStyle) && VowStyle == ESimJournalStyle::Gold);
	TestFalse(TEXT("no frame for a hand-written story"), JournalHas(Quests, TEXT("The tale")));

	// The ending: the epilogue and its choice lead the Quests page; closed hooks are kept on the History page.
	Campaign.Story.Ending = ESimCampaignEnding::Victory;
	Campaign.Story.EndingDay = Campaign.Clock.Day;
	Campaign.Story.Epilogue = TEXT("The stranger's ledgers burn in the square.");
	Campaign.Story.bEpiloguePending = true;
	Campaign.Story.HookEpilogues.Add(TEXT("Nobody went back for the soldier's old banner."));
	const TArray<FSimJournalLine> Ended = SimJournalView::Lines(ESimJournalTab::Quests, Campaign, &Party, nullptr);
	TestTrue(TEXT("the vow kept, first"), Ended.Num() > 0 && Ended[0].Text.StartsWith(TEXT("The vow is kept")));
	TestTrue(TEXT("the epilogue"), JournalHas(Ended, Campaign.Story.Epilogue));
	TestTrue(TEXT("the choice it waits on"), JournalHas(Ended, TEXT("play on, or close it")));
	TestTrue(TEXT("threads left behind"), JournalHas(SimJournalView::Lines(ESimJournalTab::History, Campaign, &Party, nullptr), TEXT("old banner")));
	Campaign.Story.Ending = ESimCampaignEnding::None;
	Campaign.Story.bEpiloguePending = false;

	// Party: each hero with their background, their traits and the fallen marked.
	Party.Heroes[1].bDead = true;
	const TArray<FSimJournalLine> Company = SimJournalView::Lines(ESimJournalTab::Party, Campaign, &Party, nullptr);
	const FSimHeroBackground* Background = NpcRules.FindBackground(Party.Heroes[0].Background);
	TestTrue(TEXT("a hero and their background"), Background && JournalHas(Company, FString::Printf(TEXT("%s, %s"), *Party.Heroes[0].Name, *Background->Name.ToLower())));
	TestTrue(TEXT("the fallen"), JournalHas(Company, TEXT("Fallen.")));
	TestTrue(TEXT("no party yet"), JournalHas(SimJournalView::Lines(ESimJournalTab::Party, Campaign, nullptr, nullptr), TEXT("No party")));

	// Legacy: earlier campaigns (not this one's mid-run record), kept companies and heirlooms.
	FSimProfile Profile;
	Profile.SetRecord(SimSave::MakeRecord(Campaign, &Party, 1)); // this campaign, ongoing: left out
	FSimCampaignRecord Old = SimSave::MakeRecord(Campaign, &Party, 3);
	Old.Id = TEXT("0000000000000001");
	Old.Outcome = ESimCampaignOutcome::Won;
	Old.Days = 31;
	Old.Deeds.Add(TEXT("Day 30: Drove the cult from the well"));
	Profile.SetRecord(Old);
	Profile.SetParty(SimSave::MakeSavedParty(Old, Party, 3, TMap<FName, TArray<FName>>()));
	FSimLegacyItem& Item = Profile.Legacy.AddDefaulted_GetRef();
	Item.ItemId = TEXT("longsword");
	Item.Name = TEXT("Hollis's Blade");
	Item.Bearer = Party.Heroes[0].Name;
	const TArray<FSimJournalLine> Legacy = SimJournalView::Lines(ESimJournalTab::Legacy, Campaign, &Party, &Profile);
	ESimJournalStyle WonStyle = ESimJournalStyle::Body;
	TestTrue(TEXT("the won campaign"), JournalHas(Legacy, TEXT("Won after 31 days"), &WonStyle) && WonStyle == ESimJournalStyle::Good);
	TestTrue(TEXT("its deeds"), JournalHas(Legacy, TEXT("Drove the cult")));
	TestFalse(TEXT("not this campaign's own record"), JournalHas(Legacy, TEXT("Ongoing")));
	TestTrue(TEXT("the kept company"), JournalHas(Legacy, TEXT("Kept companies")) && JournalHas(Legacy, Party.Heroes[0].Name));
	TestTrue(TEXT("the heirloom"), JournalHas(Legacy, TEXT("Hollis's Blade")));
	return true;
}

#endif
