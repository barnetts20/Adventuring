// Adventuring - automation tests for the overworld layer: skills and checks, utility decks, site generation and site runs.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimCampaign.h"
#include "SimChecks.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimController.h"
#include "SimSite.h"
#include "SimState.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool OverworldLoad(FAutomationTestBase& Test, FSimContent& OutContent, FSimUtilityContent& OutUtility, FSimSiteTemplates& OutSites)
	{
		TArray<FString> Errors;
		const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
		FSimContentLoader::LoadFromDirectory(Dir, OutContent, Errors);
		FSimUtilityContent::LoadFromDirectory(Dir, OutUtility, Errors);
		OutUtility.Validate(OutContent, Errors);
		FSimSiteTemplates::LoadFromDirectory(Dir, OutSites, Errors);
		OutSites.Validate(OutContent, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return Errors.Num() == 0;
	}

	TArray<FName> OverworldParty()
	{
		return { FName(TEXT("guardian_warrior")), FName(TEXT("mender_cleric")), FName(TEXT("assassin_rogue")), FName(TEXT("evoker_magus")) };
	}

	FSimCheck OverworldCheck(ESimCheckKind Kind, const TCHAR* Skill, int32 DC, int32 Stakes = 1)
	{
		FSimCheck Check;
		Check.Kind = Kind;
		Check.Skills.Add(FName(Skill));
		Check.DC = DC;
		Check.Stakes = Stakes;
		return Check;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimOverworldUtilityContentTest, "Adventuring.Sim.Overworld.UtilityContent", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimOverworldUtilityContentTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	FSimUtilityContent Utility;
	FSimSiteTemplates Sites;
	if (!OverworldLoad(*this, Content, Utility, Sites)) { return false; }

	for (const TPair<FName, FSimClassDef>& Pair : Content.Classes)
	{
		const TArray<FName>* Deck = Utility.ClassDecks.Find(Pair.Key);
		TestTrue(FString::Printf(TEXT("%s has a utility deck"), *Pair.Key.ToString()), Deck != nullptr);
		if (Deck)
		{
			TestEqual(FString::Printf(TEXT("%s utility deck size"), *Pair.Key.ToString()), Deck->Num(), 12);
		}
	}

	// Bad data is reported, not swallowed.
	TArray<FString> Errors;
	FSimUtilityContent Bad;
	FSimUtilityContent::LoadFromString(TEXT("{ \"cards\": [ { \"id\": \"x\", \"kinds\": [\"Teleport\"], \"dice\": \"zd6\" } ] }"), Bad, Errors);
	TestEqual(TEXT("unknown kind and bad dice both reported"), Errors.Num(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimOverworldChecksTest, "Adventuring.Sim.Overworld.Checks", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimOverworldChecksTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	FSimUtilityContent Utility;
	FSimSiteTemplates Sites;
	if (!OverworldLoad(*this, Content, Utility, Sites)) { return false; }

	// Odds: natural 1 always fails, natural 20 always passes.
	TestEqual(TEXT("+0 against DC 11"), SimChecks::PassChance(0, 11, false), 0.5, 1e-9);
	TestEqual(TEXT("impossible DC still passes on a 20"), SimChecks::PassChance(0, 40, false), 0.05, 1e-9);
	TestEqual(TEXT("trivial DC still fails on a 1"), SimChecks::PassChance(10, 2, false), 0.95, 1e-9);
	TestEqual(TEXT("advantage at even odds"), SimChecks::PassChance(0, 11, true), 0.75, 1e-9);

	FSimCampaignRules Rules;
	FSimPartyState Party;
	TArray<FString> Errors;
	TestTrue(TEXT("party"), SimCampaign::CreateParty(Content, OverworldParty(), 1, 7, 0, Rules, Party, Errors));
	TArray<FSimHeroSheet> Sheets;
	TestTrue(TEXT("sheets"), SimChecks::BuildSheets(Content, Utility, Party, 1, Sheets, Errors));
	if (Sheets.Num() != 4) { return false; }

	// The Assassin is trained in Stealth: Agility modifier + proficiency, and a halfling (Underfoot) trained twice over gets +2 more.
	// The Evoker isn't trained in it.
	const FSimHeroSheet& Rogue = Sheets[2];
	TestTrue(TEXT("rogue trained in stealth"), Rogue.IsTrained(FName(TEXT("stealth"))));
	TestEqual(TEXT("rogue stealth modifier"), Rogue.SkillModifier(Utility, FName(TEXT("stealth"))),
		Rogue.Attributes.Modifier(ESimAttribute::Agility) + Rogue.Proficiency + 2);
	TestFalse(TEXT("evoker untrained in stealth"), Sheets[3].IsTrained(FName(TEXT("stealth"))));
	// Elf (Evoker): Keen Senses trains Perception.
	TestTrue(TEXT("elf trained in perception"), Sheets[3].IsTrained(FName(TEXT("perception"))));

	// A hard lock: the Rogue plays Lockpick from hand, and it goes to the discard.
	for (FSimHeroState& Hero : Party.Heroes)
	{
		Hero.UtilityHand.Reset();
		Hero.UtilityDiscard.Reset();
	}
	Party.Heroes[2].UtilityHand = { FName(TEXT("lockpick")) };
	FSimCheckPolicy Policy;
	FSimRng Rng(5, 9);
	FSimCheckResult Result = SimChecks::Resolve(Utility, Sheets, Party, OverworldCheck(ESimCheckKind::Lock, TEXT("sleight_of_hand"), 19, 2), Policy, Rng);
	TestEqual(TEXT("rogue picks the lock"), Result.HeroIndex, 2);
	TestEqual(TEXT("one card played"), Result.CardsPlayed.Num(), 1);
	TestEqual(TEXT("lockpick left the hand"), Party.Heroes[2].UtilityHand.Num(), 0);
	TestEqual(TEXT("lockpick in the discard"), Party.Heroes[2].UtilityDiscard.Num(), 1);

	// Knock opens any lock of DC 20 or less, every time.
	int32 Passed = 0;
	for (int32 Trial = 0; Trial < 20; ++Trial)
	{
		Party.Heroes[3].UtilityHand = { FName(TEXT("knock")) };
		Passed += SimChecks::Resolve(Utility, Sheets, Party, OverworldCheck(ESimCheckKind::Lock, TEXT("sleight_of_hand"), 20, 2), Policy, Rng).bPassed ? 1 : 0;
	}
	TestEqual(TEXT("knock always opens DC 20"), Passed, 20);

	// An easy check is left to the dice: no card spent.
	Party.Heroes[3].UtilityHand = { FName(TEXT("knock")) };
	Result = SimChecks::Resolve(Utility, Sheets, Party, OverworldCheck(ESimCheckKind::Lock, TEXT("sleight_of_hand"), 5, 2), Policy, Rng);
	TestEqual(TEXT("no card on an easy lock"), Result.CardsPlayed.Num(), 0);

	// Group check: about half the party has to pass. Every hero rolls against DC 2, so it passes.
	FSimCheck Group = OverworldCheck(ESimCheckKind::Stealth, TEXT("stealth"), 2, 1);
	Group.bGroup = true;
	Result = SimChecks::Resolve(Utility, Sheets, Party, Group, Policy, Rng);
	TestTrue(TEXT("easy group check passes"), Result.bPassed);
	// Passive check: no roll, no cards.
	FSimCheck Passive = OverworldCheck(ESimCheckKind::Spot, TEXT("perception"), 1, 1);
	Passive.bPassive = true;
	TestTrue(TEXT("passive perception against DC 1"), SimChecks::Resolve(Utility, Sheets, Party, Passive, Policy, Rng).bPassed);
	Passive.DC = 30;
	TestFalse(TEXT("passive perception against DC 30"), SimChecks::Resolve(Utility, Sheets, Party, Passive, Policy, Rng).bPassed);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimOverworldSiteGenTest, "Adventuring.Sim.Overworld.SiteGeneration", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimOverworldSiteGenTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	FSimUtilityContent Utility;
	FSimSiteTemplates Sites;
	if (!OverworldLoad(*this, Content, Utility, Sites)) { return false; }
	TestTrue(TEXT("site templates"), Sites.Templates.Num() >= 3);

	for (const TPair<FName, FSimSiteTemplate>& Pair : Sites.Templates)
	{
		for (const int32 Level : { 1, 5, 11 })
		{
			int32 Failures = 0;
			for (uint64 Seed = 1; Seed <= 100; ++Seed)
			{
				FSimSite Site;
				TArray<FString> Errors;
				if (!SimSite::Generate(Content, Pair.Value, Level, Seed, Site, Errors))
				{
					++Failures;
					continue;
				}
				TArray<FString> Recheck;
				if (!SimSite::Validate(Content, Pair.Value, Site, Recheck))
				{
					++Failures;
				}
				if (Site.Rooms.Num() < Pair.Value.MainMin + 2 || Site.Rooms[0].Role != ESimRoomRole::Entrance || Site.Rooms[Site.BossRoom].Role != ESimRoomRole::Boss)
				{
					++Failures;
				}
			}
			TestEqual(FString::Printf(TEXT("%s level %d: every seed makes a valid site"), *Pair.Key.ToString(), Level), Failures, 0);
		}
	}

	// Same seed, same site; another seed, almost surely another site.
	const FSimSiteTemplate* Template = Sites.Find(FName(TEXT("old_crypt")));
	if (!TestNotNull(TEXT("old crypt"), Template)) { return false; }
	FSimSite A, B, C;
	TArray<FString> Errors;
	SimSite::Generate(Content, *Template, 1, 42, A, Errors);
	SimSite::Generate(Content, *Template, 1, 42, B, Errors);
	SimSite::Generate(Content, *Template, 1, 43, C, Errors);
	TestEqual(TEXT("same seed, same preview"), SimSite::Preview(A), SimSite::Preview(B));
	TestTrue(TEXT("other seed, other preview"), SimSite::Preview(A) != SimSite::Preview(C));

	// A key placed past its own door fails validation.
	FSimSite Broken = A;
	for (FSimSiteRoom& Room : Broken.Rooms)
	{
		Room.bHoldsKey = false;
		Room.bKeyDoor = false;
	}
	Broken.Rooms[1].bKeyDoor = true;
	Broken.Rooms[Broken.BossRoom].bHoldsKey = true;
	TArray<FString> BrokenErrors;
	TestFalse(TEXT("key behind its door is rejected"), SimSite::Validate(Content, *Template, Broken, BrokenErrors));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimOverworldSiteRunTest, "Adventuring.Sim.Overworld.SiteRun", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimOverworldSiteRunTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	FSimUtilityContent Utility;
	FSimSiteTemplates Sites;
	if (!OverworldLoad(*this, Content, Utility, Sites)) { return false; }
	const FSimSiteTemplate* Template = Sites.Find(FName(TEXT("bandit_hideout")));
	if (!TestNotNull(TEXT("bandit hideout"), Template)) { return false; }

	FSimSiteRunOptions Options;
	FSimBasicAI PartyAI;
	FSimBasicAI EnemyAI;
	int32 Outcomes[4] = {};
	int32 Played = 0;
	for (uint64 Seed = 1; Seed <= 12; ++Seed)
	{
		FSimSite Site;
		TArray<FString> Errors;
		if (!TestTrue(TEXT("site"), SimSite::Generate(Content, *Template, 1, Seed, Site, Errors))) { return false; }
		const FSimSiteRunResult First = SimSite::Run(Content, Utility, *Template, Site, OverworldParty(), Options, Seed, PartyAI, EnemyAI);
		const FSimSiteRunResult Again = SimSite::Run(Content, Utility, *Template, Site, OverworldParty(), Options, Seed, PartyAI, EnemyAI);
		TestEqual(TEXT("no errors"), First.Errors.Num(), 0);
		TestEqual(TEXT("deterministic outcome"), static_cast<int32>(First.Outcome), static_cast<int32>(Again.Outcome));
		TestEqual(TEXT("deterministic rooms"), First.RoomsVisited, Again.RoomsVisited);
		TestEqual(TEXT("deterministic cards"), First.UtilityCardsPlayed, Again.UtilityCardsPlayed);
		TestTrue(TEXT("rooms visited within the site"), First.RoomsVisited >= 1 && First.RoomsVisited <= First.RoomsTotal);
		TestTrue(TEXT("cleared means the boss fell"), First.Outcome != ESimSiteOutcome::Cleared || First.bBossBeaten);
		TestTrue(TEXT("hand never goes negative"), First.UtilityCardsPlayed <= 4 * (Options.Rules.MaxUtilityHand + 4));
		Outcomes[static_cast<int32>(First.Outcome)]++;
		Played += First.UtilityCardsPlayed;
	}
	TestTrue(TEXT("some sites are cleared"), Outcomes[static_cast<int32>(ESimSiteOutcome::Cleared)] > 0);
	TestTrue(TEXT("utility cards get played"), Played > 0);
	return true;
}

namespace
{
	void TestTrueQuiet(FAutomationTestBase& Test, bool bValue);

	/** Max HP of the enemies of a tier (or all regular enemies) after ApplyToFight with Rules. */
	int32 OverworldEnemyHP(FAutomationTestBase& Test, const FSimContent& Content, const FSimCampaignRules& Rules, FName Scenario, ESimTier Tier,
		int32* OutCount = nullptr)
	{
		FSimPartyState Party;
		TArray<FString> Errors;
		if (!SimCampaign::CreateParty(Content, OverworldParty(), 1, 1, 0, Rules, Party, Errors))
		{
			Test.AddError(TEXT("party"));
			return 0;
		}
		FSimState State;
		FString Error;
		if (!FSimScenarioBuilder::Build(Content, Scenario, 1, Party.LivingTemplateIds(), State, Errors) || !SimCampaign::ApplyToFight(Party, Rules, State, Error))
		{
			Test.AddError(FString::Printf(TEXT("fight %s: %s"), *Scenario.ToString(), *Error));
			return 0;
		}
		int32 Total = 0;
		int32 Count = 0;
		for (const FSimUnit& Unit : State.Units)
		{
			const bool bRegular = Unit.Tier == ESimTier::Standard || Unit.Tier == ESimTier::Minion;
			if (Unit.Team == ESimTeam::Enemy && (Unit.Tier == Tier || (Tier == ESimTier::Standard && bRegular)))
			{
				Total += Unit.Stats.MaxHP;
				TestTrueQuiet(Test, Unit.HP == Unit.Stats.MaxHP);
				++Count;
			}
		}
		if (OutCount)
		{
			*OutCount = Count;
		}
		return Total;
	}

	void TestTrueQuiet(FAutomationTestBase& Test, bool bValue)
	{
		if (!bValue)
		{
			Test.AddError(TEXT("an enemy doesn't start at full HP"));
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimOverworldEncounterTuningTest, "Adventuring.Sim.Overworld.EncounterTuning", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimOverworldEncounterTuningTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	FSimUtilityContent Utility;
	FSimSiteTemplates Sites;
	if (!OverworldLoad(*this, Content, Utility, Sites)) { return false; }
	const FName Boss(TEXT("bandit_captain_l1"));

	FSimCampaignRules Plain;
	Plain.EnemyHPPercent = 100;
	Plain.EnemiesRemoved = 0;
	Plain.PartySize = 4;
	const int32 BossHP = OverworldEnemyHP(*this, Content, Plain, Boss, ESimTier::Boss);
	int32 Regulars = 0;
	const int32 RegularHP = OverworldEnemyHP(*this, Content, Plain, Boss, ESimTier::Standard, &Regulars);
	TestTrue(TEXT("the boss fight has a boss and regulars"), BossHP > 0 && Regulars > 0);

	FSimCampaignRules Tuned = Plain;
	Tuned.BossHPPercent = 200;
	Tuned.LeaderHPPercentBySize = { 0, 0, 0, 0, 150 };
	TestEqual(TEXT("boss HP x2 x1.5 at 4 heroes"), OverworldEnemyHP(*this, Content, Tuned, Boss, ESimTier::Boss), BossHP * 3);
	TestEqual(TEXT("regulars untouched by boss knobs"), OverworldEnemyHP(*this, Content, Tuned, Boss, ESimTier::Standard), RegularHP);
	Tuned.RegularHPPercentBySize = { 0, 0, 0, 0, 50 };
	TestTrue(TEXT("regulars at half"), FMath::Abs(OverworldEnemyHP(*this, Content, Tuned, Boss, ESimTier::Standard) * 2 - RegularHP) <= Regulars);

	// To-hit by party size lands on the boss only.
	int32 BossAccuracy = 0;
	{
		FSimPartyState Party;
		TArray<FString> PartyErrors;
		SimCampaign::CreateParty(Content, OverworldParty(), 1, 1, 0, Plain, Party, PartyErrors);
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			FSimCampaignRules Rules = Plain;
			if (Pass == 1)
			{
				Rules.LeaderAccuracyBySize = { 0, 0, 0, 0, 2 };
			}
			FSimState State;
			FString Error;
			FSimScenarioBuilder::Build(Content, Boss, 1, Party.LivingTemplateIds(), State, PartyErrors);
			SimCampaign::ApplyToFight(Party, Rules, State, Error);
			for (const FSimUnit& Unit : State.Units)
			{
				if (Unit.Tier == ESimTier::Boss)
				{
					BossAccuracy = Pass == 0 ? Unit.Stats.Accuracy : BossAccuracy;
					if (Pass == 1)
					{
						TestEqual(TEXT("boss to-hit +2 at 4 heroes"), Unit.Stats.Accuracy, BossAccuracy + 2);
					}
				}
			}
		}
	}

	// Exact budget: at 5 heroes the regulars' total HP is 5/4 of the 4-hero total, whichever units were copied.
	FSimCampaignRules Five = Plain;
	Five.PartySize = 5;
	Five.bExactEnemyBudget = true;
	int32 Built = 0;
	const int32 ExactHP = OverworldEnemyHP(*this, Content, Five, Boss, ESimTier::Standard, &Built);
	TestEqual(TEXT("regulars built for 5"), Built, SimCampaign::ScaledRegularEnemyCount(Regulars, 5));
	TestTrue(FString::Printf(TEXT("exact budget lands on 5/4 of the regulars' HP (%d vs %d)"), ExactHP * 4, RegularHP * 5),
		FMath::Abs(ExactHP * 4 - RegularHP * 5) <= 4 * Built);

	// Per-encounter tuning from sites.json text.
	FSimSiteTemplates Parsed;
	TArray<FString> Errors;
	FSimSiteTemplates::LoadFromString(TEXT("{ \"sites\": [], \"encounters\": { \"bandit_captain_l1\": { \"hp\": 50, \"accuracy\": -1, \"damage\": 2 } } }"), Parsed, Errors);
	TestEqual(TEXT("tuning parses"), Errors.Num(), 0);
	const FSimCampaignRules FromSite = Parsed.TunedRules(Boss, Plain);
	TestEqual(TEXT("tuning HP"), FromSite.EnemyHPPercent, 50);
	TestEqual(TEXT("tuning accuracy"), FromSite.EnemyAccuracyBonus, -1);
	TestEqual(TEXT("tuning damage"), FromSite.EnemyDamageBonus, 2);
	TestEqual(TEXT("other scenarios untouched"), Parsed.TunedRules(FName(TEXT("ogre_den_l1")), Plain).EnemyHPPercent, 100);
	FSimSiteTemplates::LoadFromString(TEXT("{ \"sites\": [], \"encounters\": { \"x\": { \"hp\": 0 } } }"), Parsed, Errors);
	TestEqual(TEXT("zero HP tuning is an error"), Errors.Num(), 1);

	// Party scaling from sites.json fills in the rules' empty tables; a table the rules already have wins.
	FSimSiteTemplates Scaled;
	Errors.Reset();
	FSimSiteTemplates::LoadFromString(TEXT("{ \"sites\": [], \"partyScaling\": { \"exactEnemyBudget\": true, \"regularHP\": { \"3\": 90, \"6\": 120 }, \"leaderHP\": { \"5\": 130 }, \"leaderAccuracy\": { \"3\": -2 }, \"levels\": { \"5\": { \"regularHP\": { \"3\": 80 } } } } }"),
		Scaled, Errors);
	TestEqual(TEXT("scaling parses"), Errors.Num(), 0);
	const FSimCampaignRules Filled = Scaled.TunedRules(Boss, Plain);
	TestTrue(TEXT("exact budget on"), Filled.bExactEnemyBudget);
	TestTrue(TEXT("regular table"), Filled.RegularHPPercentBySize.Num() == 7 && Filled.RegularHPPercentBySize[3] == 90 && Filled.RegularHPPercentBySize[6] == 120);
	TestTrue(TEXT("leader table"), Filled.LeaderHPPercentBySize.Num() == 6 && Filled.LeaderHPPercentBySize[5] == 130);
	TestTrue(TEXT("leader to-hit table takes negatives"), Filled.LeaderAccuracyBySize.Num() == 4 && Filled.LeaderAccuracyBySize[3] == -2);
	FSimCampaignRules Own = Plain;
	Own.RegularHPPercentBySize = { 0, 0, 0, 70 };
	TestEqual(TEXT("the rules' own table wins"), Scaled.TunedRules(Boss, Own).RegularHPPercentBySize[3], 70);
	const FSimCampaignRules AtFive = Scaled.TunedRules(Boss, Plain, 7);
	TestTrue(TEXT("level 5 tables from level 5 up"), AtFive.RegularHPPercentBySize.IsValidIndex(3) && AtFive.RegularHPPercentBySize[3] == 80);
	TestEqual(TEXT("level 5 has no leader table of its own"), AtFive.LeaderHPPercentBySize.Num(), 0);
	TestTrue(TEXT("exact budget holds at every level"), AtFive.bExactEnemyBudget);
	for (const TPair<FName, FSimEncounterTuning>& Pair : Sites.Encounters)
	{
		TestTrue(FString::Printf(TEXT("%s tuning HP in range"), *Pair.Key.ToString()), Pair.Value.HPPercent >= 25 && Pair.Value.HPPercent <= 400);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimOverworldExpeditionTest, "Adventuring.Sim.Overworld.Expedition", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimOverworldExpeditionTest::RunTest(const FString& Parameters)
{
	FSimContent Content;
	FSimUtilityContent Utility;
	FSimSiteTemplates Sites;
	if (!OverworldLoad(*this, Content, Utility, Sites)) { return false; }

	FSimExpeditionOptions Options;
	for (const TPair<FName, FSimSiteTemplate>& Pair : Sites.Templates)
	{
		Options.Templates.Add(Pair.Key);
	}
	Options.Templates.Sort([](const FName& Lhs, const FName& Rhs) { return Lhs.LexicalLess(Rhs); });
	Options.Sites = 3;
	Options.MaxDays = 5;
	FSimBasicAI PartyAI;
	FSimBasicAI EnemyAI;
	int32 Survived = 0;
	for (uint64 Seed = 1; Seed <= 4; ++Seed)
	{
		const FSimExpeditionResult First = SimSite::RunExpedition(Content, Utility, Sites, OverworldParty(), Options, Seed, PartyAI, EnemyAI);
		const FSimExpeditionResult Again = SimSite::RunExpedition(Content, Utility, Sites, OverworldParty(), Options, Seed, PartyAI, EnemyAI);
		TestEqual(TEXT("no errors"), First.Errors.Num(), 0);
		TestEqual(TEXT("deterministic sites"), First.SitesCleared, Again.SitesCleared);
		TestEqual(TEXT("deterministic days"), First.Days, Again.Days);
		TestEqual(TEXT("deterministic losses"), First.HeroesLost, Again.HeroesLost);
		TestTrue(TEXT("days within the limit"), First.Days <= Options.MaxDays);
		TestTrue(TEXT("a day per attempt"), First.Days == First.SitesCleared + First.Retreats + First.Blocked + (First.bWiped ? 1 : 0));
		TestTrue(TEXT("survived means every site cleared"), !First.bSurvived || (First.SitesCleared == Options.Sites && !First.bWiped));
		TestTrue(TEXT("a wipe names its site"), First.bWiped == (First.WipedAtSite > 0));
		Survived += First.bSurvived ? 1 : 0;
	}
	AddInfo(FString::Printf(TEXT("%d of 4 three-site expeditions survived"), Survived));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimOverworldSorcererDraftTest, "Adventuring.Sim.Overworld.SorcererDraft", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimOverworldSorcererDraftTest::RunTest(const FString& Parameters)
{
	// Sam, 2026-11-29: the Sorcerer drafts a deck each long rest, so card exhaustion reaches it like everyone else.
	FSimContent Content;
	FSimUtilityContent Utility;
	FSimSiteTemplates Sites;
	if (!OverworldLoad(*this, Content, Utility, Sites))
	{
		return false;
	}
	const TArray<FName> Heroes = { FName(TEXT("guardian_warrior")), FName(TEXT("wild_sorcerer")), FName(TEXT("godtouched_sorcerer")) };
	FSimCampaignRules Rules;
	FSimPartyState Party;
	TArray<FString> Errors;
	if (!TestTrue(TEXT("party"), SimCampaign::CreateParty(Content, Heroes, 1, 11, 100, Rules, Party, Errors)))
	{
		return false;
	}
	const auto DeckOf = [&](const FSimPartyState& InParty, int32 Slot, int32& OutPoolSize) -> TArray<FName>
	{
		FSimState State;
		TArray<FString> BuildErrors;
		TArray<FName> Out;
		if (!FSimScenarioBuilder::Build(Content, FName(TEXT("bandit_ambush_l1")), 5, InParty.LivingTemplateIds(), State, BuildErrors))
		{
			return Out;
		}
		int32 Seen = 0;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.bHero && Seen++ == Slot)
			{
				OutPoolSize = Unit.Deck.Num();
			}
		}
		FString Error;
		if (!SimCampaign::ApplyToFight(InParty, Rules, State, Error))
		{
			return Out;
		}
		Seen = 0;
		for (const FSimUnit& Unit : State.Units)
		{
			if (Unit.bHero && Seen++ == Slot)
			{
				Out = Unit.Deck;
			}
		}
		return Out;
	};
	for (int32 Slot = 1; Slot <= 2; ++Slot)
	{
		int32 PoolSize = 0;
		const TArray<FName> First = DeckOf(Party, Slot, PoolSize);
		TestTrue(FString::Printf(TEXT("hero %d's open pool is bigger than a deck"), Slot), PoolSize > Rules.SorcererDraftSize);
		TestEqual(FString::Printf(TEXT("hero %d drafts %d cards"), Slot, Rules.SorcererDraftSize), First.Num(), Rules.SorcererDraftSize);
		TSet<FName> Distinct;
		for (const FName Id : First)
		{
			Distinct.Add(Id);
		}
		TestEqual(FString::Printf(TEXT("hero %d's draft has no duplicates"), Slot), Distinct.Num(), First.Num());
		int32 Unused = 0;
		TestTrue(FString::Printf(TEXT("hero %d keeps the same draft all day"), Slot), DeckOf(Party, Slot, Unused) == First);
		FSimPartyState NextDay = Party;
		SimCampaign::Camp(NextDay, Rules);
		TestTrue(FString::Printf(TEXT("hero %d drafts again after a long rest"), Slot), DeckOf(NextDay, Slot, Unused) != First);
		// An exhausted card stays out of the day's draft.
		FSimPartyState Tired = Party;
		Tired.Heroes[Slot].Exhausted.Add(First[0]);
		TestEqual(FString::Printf(TEXT("hero %d's exhausted card is out"), Slot), DeckOf(Tired, Slot, Unused).Num(), First.Num() - 1);
	}
	FSimCampaignRules OpenPool = Rules;
	OpenPool.SorcererDraftSize = 0;
	FSimState State;
	TArray<FString> BuildErrors;
	FSimScenarioBuilder::Build(Content, FName(TEXT("bandit_ambush_l1")), 5, Party.LivingTemplateIds(), State, BuildErrors);
	FString Error;
	SimCampaign::ApplyToFight(Party, OpenPool, State, Error);
	int32 Seen = 0;
	for (const FSimUnit& Unit : State.Units)
	{
		if (Unit.bHero && Seen++ == 1)
		{
			TestTrue(TEXT("draft size 0 keeps the open pool"), Unit.Deck.Num() > Rules.SorcererDraftSize);
		}
	}
	return true;
}

#endif
