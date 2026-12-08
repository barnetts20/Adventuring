// Adventuring - automation tests for the campaign generator (story step 4): the trope library, the bible, the golden
// test against the hand-written Missing Folk content, validity over many seeds, clock pacing and saves.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimArea.h"
#include "SimCampaign.h"
#include "SimChecks.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimNpc.h"
#include "SimSaga.h"
#include "SimSave.h"
#include "SimStory.h"
#include "SimWorld.h"
#include "SimWorldCampaign.h"
#include "SimZoneLayout.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	const FName SagaWolf(TEXT("wolf_in_the_fold"));
	const FName SagaWellClock(TEXT("the_well_hungers"));
	const FName SagaMissingFolk(TEXT("missing_folk"));

	struct FSagaTestData
	{
		FSimContent Content;
		FSimUtilityContent Utility;
		FSimWorldRules WorldRules;
		FSimAreaRules AreaRules;
		FSimNpcRules NpcRules;
		FSimStoryRules StoryRules;
		FSimSagaLibrary Library;
		FSimCampaignRules PartyRules;
		FSimPartyState Party;
		TArray<FSimHeroSheet> Sheets;
	};

	bool SagaTestLoad(FAutomationTestBase& Test, FSagaTestData& Out)
	{
		TArray<FString> Errors;
		const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
		FSimContentLoader::LoadFromDirectory(Dir, Out.Content, Errors);
		FSimUtilityContent::LoadFromDirectory(Dir, Out.Utility, Errors);
		FSimWorldRules::LoadFromDirectory(Dir, Out.WorldRules, Errors);
		FSimAreaRules::LoadFromDirectory(Dir, Out.AreaRules, Errors);
		FSimNpcRules::LoadFromDirectory(Dir, Out.NpcRules, Errors);
		FSimStoryRules::LoadFromDirectory(Dir, Out.StoryRules, Errors);
		FSimSagaLibrary::LoadFromDirectory(Dir, Out.Library, Errors);
		if (Errors.Num() == 0)
		{
			Out.Library.Validate(Out.NpcRules, Out.WorldRules, Errors);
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

	/** Starts a campaign on a bible's applied rules. */
	bool SagaTestStart(FAutomationTestBase& Test, FSagaTestData& Data, const FSimSagaBible& Bible, FSimWorldCampaign& Campaign, FSimNpcRules& OutNpcRules)
	{
		FSimStoryRules Story;
		SimSaga::Apply(Bible, Data.NpcRules, OutNpcRules, Story);
		Campaign.StoryRules = Story;
		TArray<FString> Errors;
		const bool bStarted = Campaign.Start(Data.WorldRules, Data.AreaRules, OutNpcRules, Bible.Seed, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		if (bStarted)
		{
			Campaign.SetSenses(SimArea::Senses(Data.Utility, Data.Sheets, Data.Party));
		}
		return bStarted;
	}

	void SagaTestSettle(FSimWorldCampaign& Campaign, FSagaTestData& Data)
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

	bool SagaTestTalkTo(FSimWorldCampaign& Campaign, FSagaTestData& Data, FName NpcId)
	{
		const int32 Npc = Campaign.Npcs.IndexOfByPredicate([NpcId](const FSimNpc& Each) { return Each.Id == NpcId; });
		if (Npc == INDEX_NONE)
		{
			return false;
		}
		FString Message;
		if (Campaign.Zone != Campaign.Npcs[Npc].Zone || Campaign.Phase != ESimCampaignPhase::InArea)
		{
			Campaign.RevealAll();
			Campaign.LeaveArea(Message);
			if (!Campaign.SetOut(Campaign.Npcs[Npc].Zone, Message))
			{
				return false;
			}
			SagaTestSettle(Campaign, Data);
		}
		Campaign.GoTo(Campaign.Npcs[Npc].Location, Message);
		SagaTestSettle(Campaign, Data);
		return Campaign.Talk(Npc, Message);
	}

	bool SagaTestChoose(FSimWorldCampaign& Campaign, FSagaTestData& Data, const FString& Prefix)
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

	/** Prints where two texts first differ. */
	void SagaTestDiff(FAutomationTestBase& Test, const FString& Want, const FString& Got)
	{
		TArray<FString> A;
		TArray<FString> B;
		Want.ParseIntoArrayLines(A);
		Got.ParseIntoArrayLines(B);
		for (int32 Line = 0; Line < FMath::Max(A.Num(), B.Num()); ++Line)
		{
			const FString X = A.IsValidIndex(Line) ? A[Line] : TEXT("<none>");
			const FString Y = B.IsValidIndex(Line) ? B[Line] : TEXT("<none>");
			if (X != Y)
			{
				Test.AddError(FString::Printf(TEXT("line %d\n  hand-written: %s\n  generated:    %s"), Line + 1, *X, *Y));
				return;
			}
		}
	}

	/** A seed whose world can place both hand-written NPCs, generated with the golden options. */
	bool SagaTestGolden(FSagaTestData& Data, bool bAuthored, FSimSagaBible& Out)
	{
		FSimSagaOptions Options;
		Options.Tropes = { SagaWolf };
		Options.bOnlyForced = true;
		Options.bCastAuthored = bAuthored;
		Options.bTemplatePacing = true;
		Options.bNoVariation = true;
		Options.bNoSubversion = true;
		for (uint64 Seed = 1; Seed <= 40; ++Seed)
		{
			TArray<FString> Errors;
			if (SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, Seed, Options, Out, Errors) && (!bAuthored || Out.AuthoredNpcs.Num() == 2))
			{
				return true;
			}
		}
		return false;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSagaLoadTest, "Adventuring.Sim.Saga.Load", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSagaLoadTest::RunTest(const FString& Parameters)
{
	FSagaTestData Data;
	if (!SagaTestLoad(*this, Data)) { return false; }
	TestEqual(TEXT("the 8 story shapes of the research report"), Data.Library.Spines.Num(), 8);
	TestTrue(TEXT("10 or more tropes"), Data.Library.Tropes.Num() - Data.Library.NumSituations() - Data.Library.NumHooks() >= 10);
	for (const FSimTropeDef& Trope : Data.Library.Tropes)
	{
		TestTrue(FString::Printf(TEXT("%s has a quest, roles, a pitch"), *Trope.Id.ToString()), Trope.bHasQuest && Trope.Roles.Num() > 0 && !Trope.Pitch.IsEmpty());
		// Every trope can lead a campaign; situations never do.
		TestTrue(FString::Printf(TEXT("%s: a trope leads, a situation doesn't"), *Trope.Id.ToString()),
			Trope.bSituation || Trope.bHook ? (!Trope.bHasClock && !Trope.IsFront()) : (Trope.IsFront() && Trope.Spines.Num() > 0));
	}
	for (const FSimSpineDef& Spine : Data.Library.Spines)
	{
		TestTrue(FString::Printf(TEXT("%s has an epilogue"), *Spine.Id.ToString()), !Spine.Epilogue.IsEmpty());
	}
	const FSimTropeDef* Wolf = Data.Library.FindTrope(SagaWolf);
	if (TestNotNull(TEXT("wolf in the fold"), Wolf))
	{
		TestTrue(TEXT("its clock and quest are the hand-written ones' shapes"), Wolf->Clock.Id == SagaWellClock && Wolf->Quest.Id == SagaMissingFolk
			&& Wolf->ClockRoles.Num() == 2 && Wolf->QuestRoles.Num() == 3 && Wolf->Quest.Conclusions.Num() == 1 && Wolf->Quest.Conclusions[0].Clues.Num() == 4);
		TestTrue(TEXT("its factions name roles"), Wolf->FactionMemberRoles.FindRef(FName(TEXT("garrison"))).Contains(FName(TEXT("giver"))));
		TestTrue(TEXT("variations and a twist"), Wolf->Variations.Num() == 2 && Wolf->Subversions.Num() == 1 && Wolf->Subversions[0].Outcomes.Num() == 1);
		TestEqual(TEXT("the culprit's honesty range"), Wolf->FindRole(FName(TEXT("culprit")))->Personality.FindRef(FName(TEXT("honesty"))), FIntPoint(-3, -1));
	}

	// A broken library is caught.
	FSimSagaLibrary Broken;
	TArray<FString> Errors;
	FSimSagaLibrary::LoadFromString(TEXT("{\"npcNames\":[\"A\"],\"spines\":[{\"id\":\"s\",\"premise\":\"no pitch\",\"vow\":\"v\",\"primaryClock\":{\"segments\":2}}],")
		TEXT("\"tropes\":[{\"id\":\"t\",\"uses\":[\"front\",\"dance\"],\"pitch\":\"p\",\"villain\":\"nobody\",\"spines\":[\"ghost\"],\"incompatibleWith\":[\"phantom\"],")
		TEXT("\"roles\":{\"who\":{\"kind\":\"npc\",\"archetypes\":[\"wizard\"],\"zoneKinds\":[\"moon\"]},\"where\":{\"kind\":\"zone\"}},")
		TEXT("\"quest\":{\"id\":\"q\",\"title\":\"Q\",\"roles\":[\"who\"],\"steps\":[{\"id\":\"s1\",\"text\":\"t\"}],\"outcomes\":[{\"id\":\"o\",\"text\":\"O\"}]},")
		TEXT("\"dialogue\":{\"giver\":\"where\"},\"resolutions\":[{\"outcome\":\"o\",\"via\":\"fight\"},{\"outcome\":\"x\",\"via\":\"teleport\"}]}]}"), Broken, Errors);
	Broken.Validate(Data.NpcRules, Data.WorldRules, Errors);
	const auto Has = [&Errors](const TCHAR* What) { return Errors.ContainsByPredicate([What](const FString& E) { return E.Contains(What); }); };
	TestTrue(TEXT("unknown use"), Has(TEXT("unknown use 'dance'")));
	TestTrue(TEXT("unknown via"), Has(TEXT("teleport")));
	TestTrue(TEXT("zone role without a way to cast"), Has(TEXT("zone role 'where'")));
	TestTrue(TEXT("premise needs {pitch}"), Has(TEXT("{pitch}")));
	TestTrue(TEXT("too few names"), Has(TEXT("npcNames")));
	TestTrue(TEXT("front without a clock"), Has(TEXT("a front needs a clock")));
	TestTrue(TEXT("unknown villain"), Has(TEXT("villain 'nobody'")));
	TestTrue(TEXT("unknown spine"), Has(TEXT("unknown spine 'ghost'")));
	TestTrue(TEXT("unknown incompatible"), Has(TEXT("phantom")));
	TestTrue(TEXT("unknown archetype"), Has(TEXT("wizard")));
	TestTrue(TEXT("unknown zone kind"), Has(TEXT("moon")));
	TestTrue(TEXT("giver must be an NPC"), Has(TEXT("quest giver 'where'")));
	TestTrue(TEXT("2 ways to end, one not a fight"), Has(TEXT("2 or more ways to end")));
	TestTrue(TEXT("resolution to an unknown outcome"), Has(TEXT("resolution 'x': unknown outcome")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSagaGoldenTest, "Adventuring.Sim.Saga.Golden", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSagaGoldenTest::RunTest(const FString& Parameters)
{
	FSagaTestData Data;
	if (!SagaTestLoad(*this, Data)) { return false; }

	// Wolf in the Fold, cast onto the hand-written Hollis and Aldric, with the trope's own pacing: exactly the hand-written content.
	FSimSagaBible Bible;
	if (!TestTrue(TEXT("a world that places Hollis and Aldric"), SagaTestGolden(Data, true, Bible))) { return false; }
	const FString Want = SimSaga::Digest(Data.StoryRules);
	const FString Got = SimSaga::Digest(Bible.Story);
	if (!TestEqual(TEXT("the generator reproduces quests.json, clocks.json and factions.json"), Got, Want))
	{
		SagaTestDiff(*this, Want, Got);
	}
	TestTrue(TEXT("cast onto the hand-written NPCs"), Bible.AuthoredNpcs.Contains(FName(TEXT("captain_hollis"))) && Bible.AuthoredNpcs.Contains(FName(TEXT("brother_aldric")))
		&& Bible.Npcs.Num() == 0 && Bible.Trees.Num() == 0);
	FSimNpcRules Applied;
	FSimStoryRules Story;
	SimSaga::Apply(Bible, Data.NpcRules, Applied, Story);
	TArray<FString> Errors;
	TestTrue(TEXT("the golden bible passes the checks"), SimSaga::Check(Bible, Data.Library, Applied, Data.WorldRules, Errors)
		&& SimSaga::CheckInWorld(Bible, Data.WorldRules, Data.AreaRules, Applied, Story, Errors));
	for (const FString& Error : Errors)
	{
		AddError(TEXT("golden: ") + Error);
	}
	TestEqual(TEXT("Hollis's and Aldric's own dialogue is kept"), Applied.Trees.Num(), 2);

	// The same trope on NPCs the generator makes: the same quest, clues and outcomes; new people and their skeleton dialogue.
	FSimSagaBible Made;
	if (!TestTrue(TEXT("made NPCs"), SagaTestGolden(Data, false, Made))) { return false; }
	const FSimQuestDef* Quest = Made.Story.FindQuest(SagaMissingFolk);
	const FSimQuestDef* Hand = Data.StoryRules.FindQuest(SagaMissingFolk);
	if (!TestTrue(TEXT("the quest"), Quest && Hand)) { return false; }
	FSimQuestDef Stripped = *Quest;
	FSimQuestDef HandStripped = *Hand;
	Stripped.Roles.Reset();
	HandStripped.Roles.Reset();
	TestEqual(TEXT("same quest apart from who and where"), SimSaga::DigestQuest(Stripped), SimSaga::DigestQuest(HandStripped));
	TestEqual(TEXT("two NPCs made, each with a tree"), Made.Npcs.Num() == 2 && Made.Trees.Num() == 2, true);
	FSimNpcRules MadeRules;
	FSimWorldCampaign Campaign;
	if (!TestTrue(TEXT("starts"), SagaTestStart(*this, Data, Made, Campaign, MadeRules))) { return false; }
	Errors.Reset();
	FSimStoryRules MadeStory;
	SimSaga::Apply(Made, Data.NpcRules, MadeRules, MadeStory);
	TestTrue(TEXT("made-NPC bible passes the checks"), SimSaga::Check(Made, Data.Library, MadeRules, Data.WorldRules, Errors)
		&& SimSaga::CheckInWorld(Made, Data.WorldRules, Data.AreaRules, MadeRules, MadeStory, Errors));
	for (const FString& Error : Errors)
	{
		AddError(TEXT("made: ") + Error);
	}

	// Play it through the skeleton dialogue: offer, a clue by asking, a clue by searching, then the resolution.
	const FName Giver(TEXT("saga_wolf_in_the_fold_giver"));
	const FName Culprit(TEXT("saga_wolf_in_the_fold_culprit"));
	if (!TestTrue(TEXT("talk to the giver"), SagaTestTalkTo(Campaign, Data, Giver))) { return false; }
	TestTrue(TEXT("ask for work"), SagaTestChoose(Campaign, Data, TEXT("Any work going?")));
	TestEqual(TEXT("offered"), Campaign.Story.StatusOf(SagaMissingFolk), ESimQuestStatus::Offered);
	TestTrue(TEXT("take it"), SagaTestChoose(Campaign, Data, TEXT("We'll look into it.")));
	TestEqual(TEXT("active"), Campaign.Story.StatusOf(SagaMissingFolk), ESimQuestStatus::Active);
	Campaign.EndTalk();
	if (!TestTrue(TEXT("talk to the culprit"), SagaTestTalkTo(Campaign, Data, Culprit))) { return false; }
	TestFalse(TEXT("no bargain yet"), SagaTestChoose(Campaign, Data, TEXT("Your silver")));
	TestTrue(TEXT("ask"), SagaTestChoose(Campaign, Data, TEXT("Ask about the folk who went missing.")));
	TestTrue(TEXT("the dialogue clue"), Campaign.Story.HasClue(FName(TEXT("aldric_nervous"))));
	Campaign.EndTalk();
	FString Message;
	TestTrue(TEXT("search the culprit's place"), Campaign.SetSearchMode(true, Message));
	Campaign.SetSearchMode(false, Message);
	TestTrue(TEXT("the ledger"), Campaign.Story.HasClue(FName(TEXT("chapel_ledger"))));
	TestEqual(TEXT("report step"), Campaign.Story.StepOf(SagaMissingFolk), FName(TEXT("report")));
	if (!TestTrue(TEXT("back to the giver"), SagaTestTalkTo(Campaign, Data, Giver))) { return false; }
	TestTrue(TEXT("lay out the proof"), SagaTestChoose(Campaign, Data, TEXT("We have proof.")));
	TestEqual(TEXT("done"), Campaign.Story.StatusOf(SagaMissingFolk), ESimQuestStatus::Done);
	TestTrue(TEXT("the well clock is ended"), Campaign.Story.FindClock(SagaWellClock) && Campaign.Story.FindClock(SagaWellClock)->bStopped);
	TestEqual(TEXT("the garrison likes you"), Campaign.Story.ReputationWith(FName(TEXT("garrison"))), 35);
	AddInfo(FString::Printf(TEXT("golden seed %llu; made-NPC seed %llu: %s the %s, %s the %s"), Bible.Seed, Made.Seed, *Made.Npcs[0].Name, *Made.Npcs[0].Role,
		*Made.Npcs[1].Name, *Made.Npcs[1].Role));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSagaValidityTest, "Adventuring.Sim.Saga.Validity", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSagaValidityTest::RunTest(const FString& Parameters)
{
	FSagaTestData Data;
	if (!SagaTestLoad(*this, Data)) { return false; }
	TMap<FName, int32> Spines;
	TMap<FName, int32> Tropes;
	TMap<FName, int32> Primaries;
	int32 Valid = 0;
	int32 Twists = 0;
	const int32 Runs = 40;
	for (uint64 Seed = 1; Seed <= Runs; ++Seed)
	{
		FSimSagaBible Bible;
		TArray<FString> Errors;
		if (!SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, Seed, FSimSagaOptions(), Bible, Errors))
		{
			AddError(FString::Printf(TEXT("seed %llu: %s"), Seed, *FString::Join(Errors, TEXT("; "))));
			continue;
		}
		FSimNpcRules Applied;
		FSimStoryRules Story;
		SimSaga::Apply(Bible, Data.NpcRules, Applied, Story);
		SimSaga::Check(Bible, Data.Library, Applied, Data.WorldRules, Errors);
		SimSaga::CheckInWorld(Bible, Data.WorldRules, Data.AreaRules, Applied, Story, Errors);
		for (const FString& Error : Errors)
		{
			AddError(FString::Printf(TEXT("seed %llu (%s): %s"), Seed, *Bible.Spine.ToString(), *Error));
		}
		Valid += Errors.Num() == 0 ? 1 : 0;
		Spines.FindOrAdd(Bible.Spine)++;
		Primaries.FindOrAdd(Bible.Primary() ? Bible.Primary()->Trope : NAME_None)++;
		for (const FSimSagaPick& Pick : Bible.Picks)
		{
			Tropes.FindOrAdd(Pick.Trope)++;
			Twists += Pick.Subversion.IsNone() ? 0 : 1;
		}
		TestTrue(FString::Printf(TEXT("seed %llu: a premise, a vow, 2+ fronts, a quest each"), Seed), !Bible.Premise.Contains(TEXT("{")) && !Bible.Vow.IsEmpty()
			&& Bible.Story.Clocks.Num() >= 2 && Bible.Story.Quests.Num() == Bible.Picks.Num());
		const FSimClockDef* Primary = Bible.Story.Clocks.FindByPredicate([](const FSimClockDef& Clock) { return Clock.bPrimary; });
		TestTrue(FString::Printf(TEXT("seed %llu: one primary clock, hidden, its doom can end the run"), Seed), Primary && !Primary->bStartRevealed && Primary->bDoomEndsCampaign);
	}
	TestEqual(TEXT("every bible valid"), Valid, Runs);
	TestEqual(TEXT("every spine used"), Spines.Num(), Data.Library.Spines.Num());
	int32 UsedFronts = 0;
	int32 UsedSituations = 0;
	for (const FSimTropeDef& Trope : Data.Library.Tropes)
	{
		if (!Trope.bHook)
		{
			(Trope.bSituation ? UsedSituations : UsedFronts) += Tropes.Contains(Trope.Id) ? 1 : 0;
		}
	}
	const int32 AllSituations = Data.Library.NumSituations();
	TestTrue(TEXT("80% of the tropes used"), UsedFronts * 10 >= (Data.Library.Tropes.Num() - AllSituations - Data.Library.NumHooks()) * 8);
	TestTrue(TEXT("half the situations used"), UsedSituations * 2 >= AllSituations);
	TestTrue(TEXT("twists happen, but not always"), Twists > 0 && Twists < Runs * 2);
	FString Coverage;
	for (const FSimTropeDef& Trope : Data.Library.Tropes)
	{
		Coverage += FString::Printf(TEXT("%s %d (primary %d), "), *Trope.Id.ToString(), Tropes.FindRef(Trope.Id), Primaries.FindRef(Trope.Id));
	}
	AddInfo(FString::Printf(TEXT("%d seeds: %d valid, %d twists; %s"), Runs, Valid, Twists, *Coverage));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSagaOptionsTest, "Adventuring.Sim.Saga.Options", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSagaOptionsTest::RunTest(const FString& Parameters)
{
	FSagaTestData Data;
	if (!SagaTestLoad(*this, Data)) { return false; }
	TArray<FString> Errors;

	// Determinism: same seed, same bible; other seeds, other bibles.
	FSimSagaBible A;
	FSimSagaBible B;
	FSimSagaBible C;
	SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 7, FSimSagaOptions(), A, Errors);
	SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 7, FSimSagaOptions(), B, Errors);
	SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 8, FSimSagaOptions(), C, Errors);
	TestTrue(TEXT("same seed, same bible"), A.ToJson() == B.ToJson() && A.Fingerprint == B.Fingerprint && SimSaga::Digest(A.Story) == SimSaga::Digest(B.Story));
	TestTrue(TEXT("another seed, another bible"), A.Fingerprint != C.Fingerprint);
	TestTrue(TEXT("the bible as JSON"), A.ToJson().Contains(TEXT("\"premise\"")) && A.ToJson().Contains(A.Spine.ToString()));

	// Forced spine and tone; spine pacing on the primary.
	FSimSagaOptions Hunt;
	Hunt.Spine = FName(TEXT("hunt"));
	Hunt.Grim = 3;
	Hunt.Weird = -3;
	FSimSagaBible Bible;
	if (TestTrue(TEXT("a hunt"), SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 3, Hunt, Bible, Errors)))
	{
		const FSimSpineDef* Spine = Data.Library.FindSpine(Hunt.Spine);
		TestTrue(TEXT("hunt spine, tone as forced"), Bible.Spine == Hunt.Spine && Bible.Grim == 3 && Bible.Weird == -3);
		const FSimClockDef* Primary = Bible.Story.Clocks.FindByPredicate([](const FSimClockDef& Clock) { return Clock.bPrimary; });
		TestTrue(TEXT("primary paced by the spine"), Primary && Primary->Segments == Spine->PrimaryClock.Segments && Primary->TickEveryRests == Spine->PrimaryClock.EveryRests
			&& Primary->TickOnFlee == Spine->PrimaryClock.OnFlee);
		bool bOrdered = Primary != nullptr;
		for (int32 Index = 0; Primary && Index < Primary->Portents.Num(); ++Index)
		{
			bOrdered = bOrdered && Primary->Portents[Index].At < Primary->Segments && (Index == 0 || Primary->Portents[Index].At > Primary->Portents[Index - 1].At);
		}
		TestTrue(TEXT("portents moved onto the longer clock, in order"), bOrdered);
		const FSimTropeDef* PrimaryTrope = Data.Library.FindTrope(Bible.Primary()->Trope);
		TestTrue(TEXT("the primary can lead a hunt"), PrimaryTrope && PrimaryTrope->Spines.Contains(Hunt.Spine));
		const FSimQuestDef* Vow = Bible.Story.FindQuest(PrimaryTrope->Quest.Id);
		TestTrue(TEXT("the primary's quest is the campaign's"), Vow && Vow->Kind == ESimQuestKind::Campaign && Vow->Rank >= ESimQuestRank::Extreme);
	}

	// A forced twist, and none.
	FSimSagaOptions Twist;
	Twist.Tropes = { SagaWolf };
	Twist.Subversion = FName(TEXT("unwilling"));
	if (TestTrue(TEXT("wolf with its twist"), SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 2, Twist, Bible, Errors)))
	{
		const FSimQuestDef* Quest = Bible.Story.FindQuest(SagaMissingFolk);
		TestTrue(TEXT("the twist's outcome and conclusion"), Quest && Quest->FindOutcome(FName(TEXT("freed"))) && Quest->Conclusions[0].Text.Contains(TEXT("holds them")));
		TestTrue(TEXT("the wolf is the primary"), Bible.Primary() && Bible.Primary()->Trope == SagaWolf && Bible.Primary()->Subversion == Twist.Subversion);
		const FSimDialogueTree* Tree = Bible.Trees.FindByPredicate([](const FSimDialogueTree& Each) { return Each.Id == FName(TEXT("saga_wolf_in_the_fold_culprit")); });
		TestTrue(TEXT("the culprit offers the twist's way out"), Tree && Tree->Nodes[0].Options.ContainsByPredicate([](const FSimDialogueOption& Option)
		{
			return Option.Text.StartsWith(TEXT("We know what holds you"));
		}));
	}
	FSimSagaOptions Plain;
	Plain.Spine = FName(TEXT("mystery"));
	Plain.bNoSubversion = true;
	if (TestTrue(TEXT("a mystery without twists"), SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 4, Plain, Bible, Errors)))
	{
		TestFalse(TEXT("no twist"), Bible.Picks.ContainsByPredicate([](const FSimSagaPick& Pick) { return !Pick.Subversion.IsNone(); }));
	}

	// Distance: a bible is 0 from itself, and different bibles are apart.
	const FSimSagaFeatures FA = SimSaga::Features(A, Data.Library);
	const FSimSagaFeatures FC = SimSaga::Features(C, Data.Library);
	TestEqual(TEXT("0 from itself"), SimSaga::Distance(FA, FA), 0.0);
	TestTrue(TEXT("apart from another"), SimSaga::Distance(FA, FC) > 0.0 && SimSaga::Distance(FA, FC) <= 1.0);
	for (const FString& Error : Errors)
	{
		AddError(Error);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSagaPacingTest, "Adventuring.Sim.Saga.Pacing", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSagaPacingTest::RunTest(const FString& Parameters)
{
	FSagaTestData Data;
	if (!SagaTestLoad(*this, Data)) { return false; }
	TArray<FString> Errors;
	int32 Doomed = 0;
	FString Lines;
	for (uint64 Seed = 1; Seed <= 4; ++Seed)
	{
		FSimSagaBible Bible;
		if (!TestTrue(TEXT("generates"), SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, Seed, FSimSagaOptions(), Bible, Errors))) { continue; }
		FSimWorldCampaign Campaign;
		FSimNpcRules Applied;
		if (!SagaTestStart(*this, Data, Bible, Campaign, Applied)) { continue; }
		FSimPartyState Party = Data.Party;
		const FSimSagaPace Pace = SimSaga::Pace(Campaign, Party, Data.PartyRules, ESimSagaPolicy::Idle, 80, Seed);
		for (const FSimSagaClockPace& Clock : Pace.Clocks)
		{
			bool bOrdered = true;
			int32 Last = 0;
			for (const int32 Day : Clock.PortentDays)
			{
				bOrdered = bOrdered && (Day == 0 || Day >= Last);
				Last = Day == 0 ? Last : Day;
			}
			TestTrue(FString::Printf(TEXT("seed %llu %s: portents in order, before the doom"), Seed, *Clock.Clock.ToString()), bOrdered && (Clock.DoomDay == 0 || Clock.DoomDay >= Last));
			Lines += FString::Printf(TEXT("seed %llu %s%s: portents on days %s, doom %d; "), Seed, *Clock.Clock.ToString(), Clock.bPrimary ? TEXT(" (primary)") : TEXT(""),
				*FString::JoinBy(Clock.PortentDays, TEXT("/"), [](int32 Day) { return FString::FromInt(Day); }), Clock.DoomDay);
			Doomed += Clock.bPrimary && Clock.DoomDay > 0 ? 1 : 0;
		}
		TestTrue(FString::Printf(TEXT("seed %llu: an idle party sees the world get worse"), Seed), Pace.DangerAdded > 0 || Pace.bOver);
		TestTrue(FString::Printf(TEXT("seed %llu: the primary doom ends an idle campaign"), Seed), !Pace.Clocks.ContainsByPredicate([](const FSimSagaClockPace& Clock)
		{
			return Clock.bPrimary && Clock.DoomDay > 0;
		}) || Pace.bOver);
	}
	TestTrue(TEXT("an idle party meets the primary doom within 80 days"), Doomed > 0);
	AddInfo(Lines);

	// The hand-written well clock, idle, and wandering.
	for (int32 Policy = 0; Policy < 2; ++Policy)
	{
		FSimWorldCampaign Well;
		Well.StoryRules = Data.StoryRules;
		if (!TestTrue(TEXT("starts"), Well.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, 5, Errors))) { continue; }
		Well.SetSenses(SimArea::Senses(Data.Utility, Data.Sheets, Data.Party));
		FSimPartyState Party = Data.Party;
		const FSimSagaPace Pace = SimSaga::Pace(Well, Party, Data.PartyRules, static_cast<ESimSagaPolicy>(Policy), 40, 5);
		if (Pace.Clocks.Num() == 1)
		{
			AddInfo(FString::Printf(TEXT("the well clock, %s: portents on days %s, doom on day %d (%d rests, %d fights)"), SimSaga::ToString(Pace.Policy),
				*FString::JoinBy(Pace.Clocks[0].PortentDays, TEXT("/"), [](int32 Day) { return FString::FromInt(Day); }), Pace.Clocks[0].DoomDay, Pace.Rests, Pace.Fights));
		}
	}
	for (const FString& Error : Errors)
	{
		AddError(Error);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSagaSaveTest, "Adventuring.Sim.Saga.Save", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSagaSaveTest::RunTest(const FString& Parameters)
{
	FSagaTestData Data;
	if (!SagaTestLoad(*this, Data)) { return false; }
	TArray<FString> Errors;
	FSimSagaBible Bible;
	if (!TestTrue(TEXT("generates"), SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 11, FSimSagaOptions(), Bible, Errors))) { return false; }
	FSimWorldCampaign Campaign;
	FSimNpcRules Applied;
	if (!TestTrue(TEXT("starts"), SagaTestStart(*this, Data, Bible, Campaign, Applied))) { return false; }
	FSimPartyState Party = Data.Party;
	SimSaga::Pace(Campaign, Party, Data.PartyRules, ESimSagaPolicy::Idle, 6, 1);
	TestEqual(TEXT("the campaign knows its bible"), Campaign.StoryRules.SagaSeed, Bible.Seed);

	FString Json;
	FString Error;
	if (!TestTrue(TEXT("saves"), SimSave::WriteCampaign(Campaign, &Party, 1, Json, Error))) { AddError(Error); return false; }
	FSimCampaignSaveInfo Info;
	TestTrue(TEXT("the save says it is generated"), SimSave::PeekCampaign(Json, Info, Errors) && Info.SagaSeed == Bible.Seed && Info.SagaSpine == Bible.Spine);

	// Load: generate the bible again from the save's seed, apply it, load.
	FSimSagaBible Again;
	SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, Info.SagaSeed, FSimSagaOptions(), Again, Errors);
	FSimNpcRules AgainNpcs;
	FSimStoryRules AgainStory;
	SimSaga::Apply(Again, Data.NpcRules, AgainNpcs, AgainStory);
	FSimWorldCampaign Loaded;
	FSimPartyState LoadedParty;
	Loaded.StoryRules = AgainStory;
	const bool bLoaded = SimSave::ReadCampaign(Json, Data.WorldRules, Data.AreaRules, AgainNpcs, FSimBuildingRules(), Loaded, LoadedParty, Info, Errors);
	for (const FString& Each : Errors)
	{
		AddError(Each);
	}
	if (TestTrue(TEXT("loads"), bLoaded))
	{
		FString Resaved;
		SimSave::WriteCampaign(Loaded, &LoadedParty, 1, Resaved, Error);
		TestTrue(TEXT("saves to the same text again"), Resaved == Json);
		bool bSame = Loaded.Story.Clocks.Num() == Campaign.Story.Clocks.Num() && Loaded.Npcs.Num() == Campaign.Npcs.Num();
		for (int32 Index = 0; bSame && Index < Campaign.Story.Clocks.Num(); ++Index)
		{
			bSame = Loaded.Story.Clocks[Index].Filled == Campaign.Story.Clocks[Index].Filled && Loaded.Story.Clocks[Index].Bindings.OrderIndependentCompareEqual(Campaign.Story.Clocks[Index].Bindings);
		}
		TestTrue(TEXT("its clocks and people came back"), bSame);
	}

	// Loading with the wrong story is refused, with a reason.
	Errors.Reset();
	FSimWorldCampaign Wrong;
	Wrong.StoryRules = Data.StoryRules;
	TestFalse(TEXT("hand-written rules can't load a generated campaign"), SimSave::ReadCampaign(Json, Data.WorldRules, Data.AreaRules, Data.NpcRules, FSimBuildingRules(), Wrong,
		LoadedParty, Info, Errors));
	TestTrue(TEXT("and it says to generate the bible"), Errors.ContainsByPredicate([](const FString& Each) { return Each.Contains(TEXT("generate its bible")); }));
	Errors.Reset();
	FSimWorldCampaign Changed;
	Changed.StoryRules = AgainStory;
	Changed.StoryRules.Quests[0].Title += TEXT(" (edited)");
	TestFalse(TEXT("a changed story can't load it"), SimSave::ReadCampaign(Json, Data.WorldRules, Data.AreaRules, AgainNpcs, FSimBuildingRules(), Changed, LoadedParty, Info, Errors));
	TestTrue(TEXT("and it says the story changed"), Errors.ContainsByPredicate([](const FString& Each) { return Each.Contains(TEXT("generated story came out different")); }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSagaEndingTest, "Adventuring.Sim.Saga.Ending", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSagaEndingTest::RunTest(const FString& Parameters)
{
	FSagaTestData Data;
	if (!SagaTestLoad(*this, Data)) { return false; }
	TArray<FString> Errors;
	FSimSagaBible Bible;
	if (!TestTrue(TEXT("generates"), SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 21, FSimSagaOptions(), Bible, Errors))) { return false; }
	const FSimClockDef* PrimaryDef = Bible.Story.Clocks.FindByPredicate([](const FSimClockDef& Clock) { return Clock.bPrimary; });
	if (!TestNotNull(TEXT("a primary clock"), PrimaryDef)) { return false; }
	const FName Primary = PrimaryDef->Id;
	const int32 Segments = PrimaryDef->Segments;
	TestTrue(TEXT("the primary carries the spine's epilogue, names filled"), !PrimaryDef->EpilogueText.IsEmpty() && PrimaryDef->EpilogueText == Bible.Epilogue
		&& !Bible.Epilogue.Contains(TEXT("{")));
	TestTrue(TEXT("a quest outcome ends it, scaled to its length"), Bible.Story.Quests.ContainsByPredicate([Primary, Segments](const FSimQuestDef& Quest)
	{
		return Quest.Outcomes.ContainsByPredicate([Primary, Segments](const FSimQuestOutcome& Outcome) { return Outcome.Clocks.FindRef(Primary) <= -Segments; });
	}));

	// The vow fulfilled: the epilogue waits for the player.
	FSimWorldCampaign Campaign;
	FSimNpcRules Applied;
	if (!TestTrue(TEXT("starts"), SagaTestStart(*this, Data, Bible, Campaign, Applied))) { return false; }
	FSimPartyState Party = Data.Party;
	TArray<FString> Lines;
	TestTrue(TEXT("ending the primary clock"), Campaign.AdvanceClock(Primary, -Segments, Lines));
	TestTrue(TEXT("victory, the epilogue waiting"), Campaign.Story.Ending == ESimCampaignEnding::Victory && Campaign.IsEpiloguePending() && Campaign.Story.Epilogue == Bible.Epilogue
		&& Campaign.Story.EndingDay == Campaign.Clock.Day);
	TestTrue(TEXT("the epilogue is told"), Lines.ContainsByPredicate([](const FString& Line) { return Line.StartsWith(TEXT("Epilogue: ")); }));
	TestNotEqual(TEXT("the campaign isn't over until the player says"), Campaign.Phase, ESimCampaignPhase::Over);
	TestFalse(TEXT("the vow is kept once"), Campaign.FulfilVow(*PrimaryDef, Lines));
	const FSimJournal Journal = SimStory::BuildJournal(Campaign);
	TestTrue(TEXT("the journal has it"), Journal.Ending == ESimCampaignEnding::Victory && Journal.bEpiloguePending && Journal.Epilogue == Bible.Epilogue
		&& Journal.Timeline.ContainsByPredicate([](const FSimStoryEvent& Event) { return Event.Type == ESimStoryEventType::Epilogue; }));
	const FSimCampaignRecord Record = SimSave::MakeRecord(Campaign, &Party, 5);
	TestTrue(TEXT("the history says won, with the epilogue among the deeds"), Record.Outcome == ESimCampaignOutcome::Won
		&& Record.Deeds.ContainsByPredicate([&Bible](const FString& Deed) { return Deed.Contains(Bible.Epilogue); }));

	// Below level 20 the party may play on; at 20 the tale is told.
	TestTrue(TEXT("level 19 may continue"), Campaign.CanContinueAfterEpilogue(19));
	TestFalse(TEXT("level 20 may not"), Campaign.CanContinueAfterEpilogue(20));
	FString Message;
	TestFalse(TEXT("continuing at 20 is refused"), Campaign.ContinueAfterEpilogue(20, Message));
	TestTrue(TEXT("and still waiting"), Campaign.IsEpiloguePending());

	// The waiting epilogue survives a save.
	const auto RoundTrip = [&](const FSimWorldCampaign& From, FSimWorldCampaign& To) -> bool
	{
		FString Json;
		FString Error;
		if (!SimSave::WriteCampaign(From, &Party, 5, Json, Error))
		{
			AddError(Error);
			return false;
		}
		To = FSimWorldCampaign();
		To.StoryRules = From.StoryRules;
		FSimPartyState LoadedParty;
		FSimCampaignSaveInfo Info;
		TArray<FString> LoadErrors;
		const bool bLoaded = SimSave::ReadCampaign(Json, Data.WorldRules, Data.AreaRules, Applied, FSimBuildingRules(), To, LoadedParty, Info, LoadErrors);
		for (const FString& Each : LoadErrors)
		{
			AddError(Each);
		}
		return bLoaded;
	};
	FSimWorldCampaign Loaded;
	if (TestTrue(TEXT("saves and loads with the epilogue waiting"), RoundTrip(Campaign, Loaded)))
	{
		TestTrue(TEXT("the ending came back"), Loaded.Story.Ending == ESimCampaignEnding::Victory && Loaded.Story.bEpiloguePending && !Loaded.Story.bContinued
			&& Loaded.Story.Epilogue == Campaign.Story.Epilogue && Loaded.Story.EndingDay == Campaign.Story.EndingDay && Loaded.Phase == Campaign.Phase);
	}

	// Play on: the world stays, the history notes it, and that survives a save too.
	TestTrue(TEXT("continue at level 7"), Campaign.ContinueAfterEpilogue(7, Message));
	TestTrue(TEXT("played on"), !Campaign.IsEpiloguePending() && Campaign.Story.bContinued && Campaign.Phase != ESimCampaignPhase::Over
		&& Campaign.Story.Events.Last().Type == ESimStoryEventType::CampaignContinued);
	TestFalse(TEXT("nothing left to continue"), Campaign.ContinueAfterEpilogue(7, Message));
	TestEqual(TEXT("still a win in the history"), SimSave::MakeRecord(Campaign, &Party, 7).Outcome, ESimCampaignOutcome::Won);
	if (TestTrue(TEXT("saves and loads after playing on"), RoundTrip(Campaign, Loaded)))
	{
		TestTrue(TEXT("continued came back"), Loaded.Story.Ending == ESimCampaignEnding::Victory && !Loaded.Story.bEpiloguePending && Loaded.Story.bContinued);
	}

	// Or end it there.
	FSimWorldCampaign Ended;
	FSimNpcRules EndedNpcs;
	if (SagaTestStart(*this, Data, Bible, Ended, EndedNpcs))
	{
		Ended.AdvanceClock(Primary, -Segments, Lines);
		TestTrue(TEXT("end after the epilogue"), Ended.EndAfterEpilogue(Message) && Ended.Phase == ESimCampaignPhase::Over && !Ended.IsEpiloguePending());
		TestEqual(TEXT("a closed win"), SimSave::MakeRecord(Ended, &Party, 5).Outcome, ESimCampaignOutcome::Won);
	}

	// The primary doom instead: the story ends in doom and the campaign is over.
	FSimWorldCampaign Doomed;
	FSimNpcRules DoomedNpcs;
	if (SagaTestStart(*this, Data, Bible, Doomed, DoomedNpcs))
	{
		Doomed.AdvanceClock(Primary, Segments, Lines);
		TestTrue(TEXT("doom ends it"), Doomed.Story.Ending == ESimCampaignEnding::Doom && Doomed.Phase == ESimCampaignPhase::Over && !Doomed.IsEpiloguePending());
		TestFalse(TEXT("no epilogue after the doom"), Doomed.EndAfterEpilogue(Message));
		TestEqual(TEXT("doomed in the history"), SimSave::MakeRecord(Doomed, &Party, 5).Outcome, ESimCampaignOutcome::Doomed);
		// A finished campaign isn't saved (the profile's record keeps it); the ending is saved while the campaign can still go on.
		FString Json;
		FString Error;
		TestFalse(TEXT("a doomed campaign isn't saved"), SimSave::WriteCampaign(Doomed, &Party, 5, Json, Error));
	}
	AddInfo(TEXT("Epilogue: ") + Bible.Epilogue);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSagaLedgerTest, "Adventuring.Sim.Saga.Ledger", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSagaLedgerTest::RunTest(const FString& Parameters)
{
	FSagaTestData Data;
	if (!SagaTestLoad(*this, Data)) { return false; }
	TArray<FString> Errors;

	// One player's campaigns in a row: no spine twice running, no primary again inside its cooldown, no twist inside its.
	FSimSagaLedger Ledger;
	TArray<FSimSagaBible> Run;
	for (uint64 Seed = 1; Seed <= 16; ++Seed)
	{
		FSimSagaOptions Options;
		Options.Ledger = &Ledger;
		FSimSagaBible& Bible = Run.AddDefaulted_GetRef();
		if (!TestTrue(TEXT("generates against the ledger"), SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, Seed, Options, Bible, Errors)))
		{
			break;
		}
		if (Run.Num() >= 2)
		{
			const FSimSagaBible& Last = Run[Run.Num() - 2];
			TestNotEqual(FString::Printf(TEXT("seed %llu: not the last spine again"), Seed), Bible.Spine, Last.Spine);
		}
		for (int32 Age = 1; Age <= FSimSagaLedger::PrimaryCooldown && Run.Num() - 1 - Age >= 0; ++Age)
		{
			const FSimSagaBible& Before = Run[Run.Num() - 1 - Age];
			TestFalse(FString::Printf(TEXT("seed %llu: the primary is cooling"), Seed), Before.Primary() && Bible.Primary() && Before.Primary()->Trope == Bible.Primary()->Trope);
		}
		TestEqual(TEXT("the bible keeps the ledger it was made against"), Bible.Ledger.ToJson(), Ledger.ToJson());
		Ledger.Add(Bible);
	}
	TestEqual(TEXT("the ledger keeps the last few"), Ledger.Entries.Num(), FMath::Min(16, FSimSagaLedger::Keep));
	TestTrue(TEXT("a recent trope weighs less"), Ledger.TropeFactor(Run.Last().Primary()->Trope) < 1.0 && Ledger.TropeFactor(FName(TEXT("no_such_trope"))) == 1.0);

	// The ledger as text, and in the profile.
	FSimSagaLedger Back;
	TestTrue(TEXT("ledger JSON round trip"), FSimSagaLedger::FromJson(Ledger.ToJson(), Back) && Back.ToJson() == Ledger.ToJson()
		&& Back.Entries.Last().Seed == Ledger.Entries.Last().Seed && Back.Entries.Last().Twists == Ledger.Entries.Last().Twists);
	FSimProfile Profile;
	Profile.SagaLedger = Ledger;
	FString ProfileJson;
	SimSave::WriteProfile(Profile, ProfileJson);
	FSimProfile LoadedProfile;
	TestTrue(TEXT("the profile keeps the ledger"), SimSave::ReadProfile(ProfileJson, LoadedProfile, Errors) && LoadedProfile.SagaLedger.ToJson() == Ledger.ToJson());

	// A campaign made against a ledger saves the ledger, and loads by generating against it again.
	FSimSagaOptions Options;
	Options.Ledger = &Ledger;
	FSimSagaBible Bible;
	if (!TestTrue(TEXT("one more"), SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 99, Options, Bible, Errors))) { return false; }
	FSimWorldCampaign Campaign;
	FSimNpcRules Applied;
	if (!TestTrue(TEXT("starts"), SagaTestStart(*this, Data, Bible, Campaign, Applied))) { return false; }
	FString Json;
	FString Error;
	if (!TestTrue(TEXT("saves"), SimSave::WriteCampaign(Campaign, &Data.Party, 1, Json, Error))) { AddError(Error); return false; }
	FSimCampaignSaveInfo Info;
	TestTrue(TEXT("peeks the ledger"), SimSave::PeekCampaign(Json, Info, Errors) && Info.SagaSeed == 99 && !Info.SagaLedger.IsEmpty());
	FSimSagaLedger Saved;
	TestTrue(TEXT("the saved ledger reads"), FSimSagaLedger::FromJson(Info.SagaLedger, Saved));
	FSimSagaOptions Again;
	Again.Ledger = &Saved;
	FSimSagaBible Regenerated;
	SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, Info.SagaSeed, Again, Regenerated, Errors);
	TestEqual(TEXT("the same bible again"), Regenerated.Fingerprint, Bible.Fingerprint);
	FSimNpcRules AgainNpcs;
	FSimStoryRules AgainStory;
	SimSaga::Apply(Regenerated, Data.NpcRules, AgainNpcs, AgainStory);
	FSimWorldCampaign Loaded;
	Loaded.StoryRules = AgainStory;
	FSimPartyState LoadedParty;
	TestTrue(TEXT("loads"), SimSave::ReadCampaign(Json, Data.WorldRules, Data.AreaRules, AgainNpcs, FSimBuildingRules(), Loaded, LoadedParty, Info, Errors));
	// Without the ledger the same seed can make another campaign: the save says which ledger to use.
	FSimSagaBible Plain;
	SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 99, FSimSagaOptions(), Plain, Errors);
	AddInfo(FString::Printf(TEXT("seed 99 with the ledger: %s / %s; without: %s / %s"), *Bible.Spine.ToString(), *Bible.Primary()->Trope.ToString(), *Plain.Spine.ToString(),
		*Plain.Primary()->Trope.ToString()));
	for (const FString& Each : Errors)
	{
		AddError(Each);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSagaHooksTest, "Adventuring.Sim.Saga.Hooks", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSimSagaHooksTest::RunTest(const FString& Parameters)
{
	FSagaTestData Data;
	if (!SagaTestLoad(*this, Data)) { return false; }
	// The hero workstream's backgrounds and their hook tags.
	const TArray<FSimHookHero> Backgrounds = {
		{ NAME_None, FString(), TEXT("soldier"), { TEXT("law"), TEXT("war") } }, { NAME_None, FString(), TEXT("acolyte"), { TEXT("faith"), TEXT("cult") } },
		{ NAME_None, FString(), TEXT("outlaw"), { TEXT("outlaw"), TEXT("law") } }, { NAME_None, FString(), TEXT("guild_child"), { TEXT("trade") } },
		{ NAME_None, FString(), TEXT("scholar"), { TEXT("lore") } }, { NAME_None, FString(), TEXT("hedge_witch"), { TEXT("wilds"), TEXT("faith") } },
		{ NAME_None, FString(), TEXT("courtier"), { TEXT("court"), TEXT("law") } }, { NAME_None, FString(), TEXT("hunter"), { TEXT("wilds") } } };
	for (const FSimHookHero& Background : Backgrounds)
	{
		const int32 Own = Data.Library.Tropes.FilterByPredicate([&Background](const FSimTropeDef& Trope) { return Trope.bHook && Trope.HookBackgrounds.Contains(Background.Background); }).Num();
		TestTrue(FString::Printf(TEXT("3 or more hooks for %s"), *Background.Background.ToString()), Own >= 3);
	}
	const auto MakeHero = [&Backgrounds](int32 Index, const TCHAR* Id, const TCHAR* Name)
	{
		FSimHookHero Hero = Backgrounds[Index];
		Hero.Hero = FName(Id);
		Hero.Name = Name;
		return Hero;
	};
	FSimSagaOptions Options;
	Options.Heroes = { MakeHero(0, TEXT("h_sol"), TEXT("Brannoc")), MakeHero(1, TEXT("h_aco"), TEXT("Sister Ilse")), MakeHero(7, TEXT("h_hun"), TEXT("Tavi")),
		MakeHero(4, TEXT("h_sch"), TEXT("Master Odric")) };

	// One hook per hero, fitting them, personal, valid in rules and in play, over many seeds.
	int32 OwnBackground = 0;
	for (uint64 Seed = 1; Seed <= 30; ++Seed)
	{
		TArray<FString> Errors;
		FSimSagaBible Bible;
		if (!TestTrue(FString::Printf(TEXT("seed %llu generates"), Seed), SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, Seed, Options, Bible, Errors)))
		{
			for (const FString& Error : Errors) { AddError(Error); }
			continue;
		}
		TestEqual(FString::Printf(TEXT("seed %llu: a hook per hero"), Seed), Bible.Story.HeroHooks.Num(), Options.Heroes.Num());
		for (const FSimHookHero& Hero : Options.Heroes)
		{
			const FSimHeroHookDef* Hook = Bible.Story.HeroHooks.FindByPredicate([&Hero](const FSimHeroHookDef& Each) { return Each.Hero == Hero.Hero; });
			if (!TestNotNull(FString::Printf(TEXT("seed %llu: %s has a hook"), Seed, *Hero.Name), Hook)) { continue; }
			TestTrue(TEXT("it fits the hero"), Hook->Fits(Hero));
			OwnBackground += Hook->Backgrounds.Contains(Hero.Background) ? 1 : 0;
			const FSimQuestDef* Quest = Bible.Story.FindQuest(Hook->Quest);
			TestTrue(TEXT("a personal quest"), Quest && Quest->Kind == ESimQuestKind::Personal);
			TestTrue(TEXT("names filled, the hero named"), Hook->HeroName == Hero.Name && !Hook->Epilogue.Contains(TEXT("{")) && Hook->Pass.Contains(TEXT("{heir}")));
		}
		TestEqual(TEXT("the heroes kept for regenerating"), Bible.Story.SagaHeroes.Num(), Options.Heroes.Num());
		FSimNpcRules Applied;
		FSimStoryRules Story;
		SimSaga::Apply(Bible, Data.NpcRules, Applied, Story);
		TArray<FString> CheckErrors;
		if (!SimSaga::Check(Bible, Data.Library, Applied, Data.WorldRules, CheckErrors))
		{
			for (const FString& Error : CheckErrors) { AddError(FString::Printf(TEXT("seed %llu: %s"), Seed, *Error)); }
		}
		TArray<FString> WorldErrors;
		if (!SimSaga::CheckInWorld(Bible, Data.WorldRules, Data.AreaRules, Applied, Story, WorldErrors))
		{
			for (const FString& Error : WorldErrors) { AddError(FString::Printf(TEXT("seed %llu: %s"), Seed, *Error)); }
		}
	}
	TestTrue(TEXT("most hooks are written for the hero's own background"), OwnBackground >= 30 * 4 * 3 / 4);
	FSimSagaOptions NoHeroes;
	FSimSagaBible Plain;
	TArray<FString> Errors;
	SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 5, NoHeroes, Plain, Errors);
	TestEqual(TEXT("no party, no hooks"), Plain.Story.HeroHooks.Num(), 0);

	// In play: the soldier dies; a second soldier joins and takes the hook up. Then the hunter leaves and nobody fits.
	FSimSagaBible Bible;
	if (!TestTrue(TEXT("generates seed 7"), SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, 7, Options, Bible, Errors))) { return false; }
	FSimWorldCampaign Campaign;
	FSimNpcRules Applied;
	if (!TestTrue(TEXT("starts"), SagaTestStart(*this, Data, Bible, Campaign, Applied))) { return false; }
	TestEqual(TEXT("every hook held from the start"), Campaign.Story.HookOwners.Num(), 4);
	const FSimHeroHookDef* SoldierHook = Bible.Story.HeroHooks.FindByPredicate([](const FSimHeroHookDef& Each) { return Each.Hero == FName(TEXT("h_sol")); });
	const FSimHeroHookDef* HunterHook = Bible.Story.HeroHooks.FindByPredicate([](const FSimHeroHookDef& Each) { return Each.Hero == FName(TEXT("h_hun")); });
	if (!TestTrue(TEXT("the soldier's and hunter's hooks"), SoldierHook && HunterHook)) { return false; }
	TArray<FString> Lines;
	TestEqual(TEXT("nothing changes while everyone lives"), Campaign.UpdateHookHeroes(Options.Heroes, Lines), 0);
	TArray<FSimHookHero> Living = { Options.Heroes[1], Options.Heroes[2], Options.Heroes[3], MakeHero(0, TEXT("h_sol2"), TEXT("Wenna")) };
	TestEqual(TEXT("one hook passes"), Campaign.UpdateHookHeroes(Living, Lines), 1);
	const FSimHookOwner* Owner = Campaign.Story.FindHookOwner(SoldierHook->Quest);
	TestTrue(TEXT("the new soldier holds it"), Owner && Owner->Hero == FName(TEXT("h_sol2")) && Owner->Name == TEXT("Wenna") && !Owner->bClosed);
	TestTrue(TEXT("the pass line names the heir"), Lines.ContainsByPredicate([](const FString& Line) { return Line.Contains(TEXT("Wenna")); }));
	// The hunter leaves; a courtier joins (court, law: nothing in common with the wilds).
	Living = { Options.Heroes[1], Options.Heroes[3], MakeHero(0, TEXT("h_sol2"), TEXT("Wenna")), MakeHero(6, TEXT("h_cou"), TEXT("Lady Mire")) };
	Lines.Reset();
	const bool bHunterFits = HunterHook->Fits(Living[3]) || HunterHook->Fits(Living[0]) || HunterHook->Fits(Living[1]);
	TestEqual(TEXT("one hook changes"), Campaign.UpdateHookHeroes(Living, Lines), 1);
	const FSimHookOwner* HunterOwner = Campaign.Story.FindHookOwner(HunterHook->Quest);
	if (!bHunterFits)
	{
		TestTrue(TEXT("nobody fits: it closes"), HunterOwner && HunterOwner->bClosed);
		TestTrue(TEXT("its quest is abandoned"), Campaign.Story.StatusOf(HunterHook->Quest) == ESimQuestStatus::Abandoned);
		TestTrue(TEXT("its epilogue line is kept"), Campaign.Story.HookEpilogues.Contains(HunterHook->Epilogue));
		TestTrue(TEXT("the journal has it"), SimStory::BuildJournal(Campaign).HookEpilogues.Contains(HunterHook->Epilogue));
	}
	TestEqual(TEXT("closed hooks stay closed"), Campaign.UpdateHookHeroes(Living, Lines), 0);

	// Round trip: owners, closed lines and the generation's heroes come back.
	FString Json;
	FString Error;
	FSimPartyState Party = Data.Party;
	if (!TestTrue(TEXT("saves"), SimSave::WriteCampaign(Campaign, &Party, 1, Json, Error))) { AddError(Error); return false; }
	FSimWorldCampaign Loaded;
	Loaded.StoryRules = Campaign.StoryRules;
	FSimPartyState LoadedParty;
	FSimCampaignSaveInfo Info;
	TArray<FString> LoadErrors;
	const bool bLoaded = SimSave::ReadCampaign(Json, Data.WorldRules, Data.AreaRules, Applied, FSimBuildingRules(), Loaded, LoadedParty, Info, LoadErrors);
	for (const FString& Each : LoadErrors) { AddError(Each); }
	if (TestTrue(TEXT("loads"), bLoaded))
	{
		TestEqual(TEXT("owners"), Loaded.Story.HookOwners.Num(), Campaign.Story.HookOwners.Num());
		for (const FSimHookOwner& Each : Campaign.Story.HookOwners)
		{
			const FSimHookOwner* Back = Loaded.Story.FindHookOwner(Each.Quest);
			TestTrue(FString::Printf(TEXT("owner of %s"), *Each.Quest.ToString()), Back && Back->Hero == Each.Hero && Back->Name == Each.Name && Back->bClosed == Each.bClosed);
		}
		TestEqual(TEXT("closed lines"), Loaded.Story.HookEpilogues, Campaign.Story.HookEpilogues);
		TestEqual(TEXT("the generation's heroes"), Info.SagaHeroes.Num(), Options.Heroes.Num());
		bool bSame = Info.SagaHeroes.Num() == Options.Heroes.Num();
		for (int32 Index = 0; bSame && Index < Info.SagaHeroes.Num(); ++Index)
		{
			bSame = Info.SagaHeroes[Index].Hero == Options.Heroes[Index].Hero && Info.SagaHeroes[Index].Name == Options.Heroes[Index].Name
				&& Info.SagaHeroes[Index].Background == Options.Heroes[Index].Background && Info.SagaHeroes[Index].Tags == Options.Heroes[Index].Tags;
		}
		TestTrue(TEXT("heroes come back as they were"), bSame);
		// Regenerating with the saved heroes makes the same bible.
		FSimSagaOptions Again;
		Again.Heroes = Info.SagaHeroes;
		FSimSagaBible Regenerated;
		SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, Info.SagaSeed, Again, Regenerated, Errors);
		TestEqual(TEXT("the same bible from the saved heroes"), Regenerated.Fingerprint, Bible.Fingerprint);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSagaPlayTest, "Adventuring.Sim.Saga.Play", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSimSagaPlayTest::RunTest(const FString& Parameters)
{
	// As the game starts one (AAdvCombatDirector::StartWorldCampaign): the party's backgrounds pick the hooks, the story is
	// generated from the world seed and applied; then days of play, a save, and a load that generates the story again.
	FSagaTestData Data;
	if (!SagaTestLoad(*this, Data)) { return false; }
	for (uint64 Seed = 11; Seed <= 20; ++Seed)
	{
		FSimPartyState Party = Data.Party;
		SimNpc::RollHeroPersonalities(Data.NpcRules, Party);
		SimNpc::RollHeroBackgrounds(Data.NpcRules, Party, &Data.Content);
		FSimSagaOptions Options;
		Options.Heroes = SimNpc::HookHeroes(Data.NpcRules, Party);
		TestEqual(TEXT("a hook hero per hero"), Options.Heroes.Num(), Party.Heroes.Num());
		FSimSagaBible Bible;
		TArray<FString> Errors;
		if (!TestTrue(FString::Printf(TEXT("seed %llu generates"), Seed), SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, Seed, Options, Bible, Errors)))
		{
			for (const FString& Error : Errors) { AddError(Error); }
			continue;
		}
		FSimWorldCampaign Campaign;
		FSimNpcRules Applied;
		if (!TestTrue(TEXT("starts"), SagaTestStart(*this, Data, Bible, Campaign, Applied))) { continue; }
		TArray<FString> Lines;
		Campaign.UpdateHookHeroes(Options.Heroes, Lines);
		const FSimSagaPace Pace = SimSaga::Pace(Campaign, Party, Data.PartyRules, ESimSagaPolicy::Wander, 12, Seed);
		TestTrue(FString::Printf(TEXT("seed %llu: days pass"), Seed), Pace.Days >= 5 || Pace.bOver);
		for (const FSimWorldLogEntry& Entry : Campaign.Log)
		{
			if (Entry.Text.StartsWith(TEXT("Error")))
			{
				AddError(FString::Printf(TEXT("seed %llu day %d: %s"), Seed, Entry.Day, *Entry.Text));
			}
		}
		FString Json;
		FString Error;
		if (!TestTrue(TEXT("saves"), SimSave::WriteCampaign(Campaign, &Party, 1, Json, Error))) { AddError(Error); continue; }
		FSimCampaignSaveInfo Info;
		TArray<FString> LoadErrors;
		SimSave::PeekCampaign(Json, Info, LoadErrors);
		FSimSagaOptions Again;
		Again.Heroes = Info.SagaHeroes;
		FSimSagaBible Regenerated;
		SimSaga::Generate(Data.Library, Data.WorldRules, Data.NpcRules, Info.SagaSeed, Again, Regenerated, LoadErrors);
		FSimNpcRules LoadNpcs;
		FSimStoryRules LoadStory;
		SimSaga::Apply(Regenerated, Data.NpcRules, LoadNpcs, LoadStory);
		FSimWorldCampaign Loaded;
		Loaded.StoryRules = LoadStory;
		FSimPartyState LoadedParty;
		const bool bLoaded = SimSave::ReadCampaign(Json, Data.WorldRules, Data.AreaRules, LoadNpcs, FSimBuildingRules(), Loaded, LoadedParty, Info, LoadErrors);
		for (const FString& Each : LoadErrors) { AddError(FString::Printf(TEXT("seed %llu load: %s"), Seed, *Each)); }
		TestTrue(FString::Printf(TEXT("seed %llu loads, the story generated again"), Seed), bLoaded && Loaded.Clock.Day == Campaign.Clock.Day
			&& Loaded.Story.HookOwners.Num() == Campaign.Story.HookOwners.Num());
	}
	return true;
}

#endif
