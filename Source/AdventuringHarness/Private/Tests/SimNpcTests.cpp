// Adventuring - automation tests for NPC specs, interactions and dialogue.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimArea.h"
#include "SimCampaign.h"
#include "SimChecks.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimNpc.h"
#include "SimWorld.h"
#include "SimWorldCampaign.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	struct FNpcTestData
	{
		FSimContent Content;
		FSimUtilityContent Utility;
		FSimWorldRules WorldRules;
		FSimAreaRules AreaRules;
		FSimNpcRules NpcRules;
		FSimCampaignRules PartyRules;
		FSimPartyState Party;
		TArray<FSimHeroSheet> Sheets;
	};

	bool NpcTestLoad(FAutomationTestBase& Test, FNpcTestData& Out)
	{
		TArray<FString> Errors;
		const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
		FSimContentLoader::LoadFromDirectory(Dir, Out.Content, Errors);
		FSimUtilityContent::LoadFromDirectory(Dir, Out.Utility, Errors);
		FSimWorldRules::LoadFromDirectory(Dir, Out.WorldRules, Errors);
		FSimAreaRules::LoadFromDirectory(Dir, Out.AreaRules, Errors);
		FSimNpcRules::LoadFromDirectory(Dir, Out.NpcRules, Errors);
		if (Errors.Num() == 0)
		{
			Out.NpcRules.Validate(Out.Utility, Out.WorldRules, Out.Content, Errors);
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

	/** Plays out travel and wins every fight until the party stands in an area. */
	void NpcTestSettle(FSimWorldCampaign& Campaign, FNpcTestData& Data)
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

	/** Walks the party out and over to a zone (the whole map revealed). True if it got there. */
	bool NpcTestTravel(FSimWorldCampaign& Campaign, FNpcTestData& Data, int32 Target)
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
		NpcTestSettle(Campaign, Data);
		return Campaign.Zone == Target && Campaign.Phase == ESimCampaignPhase::InArea;
	}

	int32 NpcTestFind(const FSimWorldCampaign& Campaign, FName Id)
	{
		return Campaign.Npcs.IndexOfByPredicate([Id](const FSimNpc& Npc) { return Npc.Id == Id; });
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimNpcRulesTest, "Adventuring.Sim.Npc.Rules", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimNpcRulesTest::RunTest(const FString& Parameters)
{
	FNpcTestData Data;
	if (!NpcTestLoad(*this, Data)) { return false; }
	const FSimNpcRules& Rules = Data.NpcRules;
	TestTrue(TEXT("loaded"), Rules.IsLoaded() && Rules.Verbs.Num() > 0 && Rules.Trees.Num() > 0 && Rules.Named.Num() > 0);

	// Bands.
	TestEqual(TEXT("-100 is hostile"), Rules.BandFor(-100), FName(TEXT("hostile")));
	TestEqual(TEXT("0 is neutral"), Rules.BandFor(0), FName(TEXT("neutral")));
	TestEqual(TEXT("20 is friendly"), Rules.BandFor(20), FName(TEXT("friendly")));
	TestEqual(TEXT("100 is helpful"), Rules.BandFor(100), FName(TEXT("helpful")));
	TestTrue(TEXT("friendly is at least neutral"), SimNpc::AtLeast(Rules, 30, FName(TEXT("neutral"))));
	TestFalse(TEXT("unfriendly isn't neutral"), SimNpc::AtLeast(Rules, -30, FName(TEXT("neutral"))));

	// Archetypes fill roles; traits stay inside their ranges; disposition sets the attitude.
	const FSimNpcArchetype* Innkeeper = Rules.FindArchetype(FName(TEXT("innkeeper")));
	if (!TestNotNull(TEXT("innkeeper archetype"), Innkeeper)) { return false; }
	FSimRng Rng(7, 1);
	for (int32 Roll = 0; Roll < 200; ++Roll)
	{
		const FSimNpc Npc = SimNpc::Make(Rules, TEXT("Tam"), TEXT("Innkeeper"), FName(TEXT("friendly")), Rng);
		TestTrue(TEXT("role picks the archetype"), Npc.Archetype == Innkeeper->Id);
		TestTrue(TEXT("offers rooms"), Npc.Services.Contains(FName(TEXT("room"))));
		for (const FSimNpcAxis& Axis : Rules.Axes)
		{
			const FIntPoint* Range = Innkeeper->Personality.Find(Axis.Id);
			const int32 Value = Npc.Trait(Axis.Id);
			TestTrue(TEXT("trait in range"), Range ? (Value >= Range->X && Value <= Range->Y) : (Value >= -1 && Value <= 1));
		}
		TestTrue(TEXT("friendly start"), Npc.Attitude >= 20 && Npc.Attitude <= 40);
		TestTrue(TEXT("coin in range"), Npc.Coin >= Innkeeper->CoinMin && Npc.Coin <= Innkeeper->CoinMax);
	}
	TestTrue(TEXT("unknown roles fall back"), SimNpc::Make(Rules, TEXT("Bo"), TEXT("juggler"), FName(TEXT("neutral")), Rng).Archetype == Rules.FallbackArchetype);

	// DC: base + weight x trait + band + memory. A greedy (+3), honest (+2) NPC: bribe 10 - 6 + 4 = 8.
	FSimNpc Guard;
	Guard.Personality.Add(FName(TEXT("greed")), 3);
	Guard.Personality.Add(FName(TEXT("honesty")), 2);
	const FSimNpcVerbDef* Bribe = Rules.FindVerb(FName(TEXT("bribe")));
	if (!TestNotNull(TEXT("bribe"), Bribe)) { return false; }
	Guard.Attitude = 0;
	TestEqual(TEXT("bribe DC, neutral"), SimNpc::CheckDC(Rules, Guard, Bribe->Check, true), 8);
	Guard.Attitude = 30;
	TestEqual(TEXT("bribe DC, friendly"), SimNpc::CheckDC(Rules, Guard, Bribe->Check, true), 6);
	TestEqual(TEXT("attitude ignored when the verb says so"), SimNpc::CheckDC(Rules, Guard, Bribe->Check, false), 8);
	const FSimNpcVerbDef* Deceive = Rules.FindVerb(FName(TEXT("deceive")));
	if (!TestNotNull(TEXT("deceive"), Deceive)) { return false; }
	const int32 Fresh = SimNpc::CheckDC(Rules, Guard, Deceive->Check, true);
	Guard.Memory.Add(FName(TEXT("deceived")));
	TestEqual(TEXT("a lie remembered makes the next one harder"), SimNpc::CheckDC(Rules, Guard, Deceive->Check, true), Fresh + 5);

	// Verb gates: attitude, limits, services, coin.
	Guard.Attitude = -80;
	TestFalse(TEXT("hostile won't be persuaded"), SimNpc::VerbBlocked(Rules, Guard, *Rules.FindVerb(FName(TEXT("persuade"))), 1, 100).IsEmpty());
	TestTrue(TEXT("but can be robbed"), SimNpc::VerbBlocked(Rules, Guard, *Rules.FindVerb(FName(TEXT("pickpocket"))), 1, 100).IsEmpty());
	Guard.Attitude = 0;
	TestFalse(TEXT("no room without the service"), SimNpc::VerbBlocked(Rules, Guard, *Rules.FindVerb(FName(TEXT("rent_room"))), 1, 100).IsEmpty());
	TestFalse(TEXT("a bribe needs the silver"), SimNpc::VerbBlocked(Rules, Guard, *Bribe, 1, 5).IsEmpty());
	Guard.VerbDay.Add(Bribe->Id, 3);
	TestFalse(TEXT("daily: not twice a day"), SimNpc::VerbBlocked(Rules, Guard, *Bribe, 3, 100).IsEmpty());
	TestTrue(TEXT("daily: again tomorrow"), SimNpc::VerbBlocked(Rules, Guard, *Bribe, 4, 100).IsEmpty());

	// Dialogue conditions.
	const FSimDialogueTree* Aldric = Rules.FindTree(FName(TEXT("aldric")));
	if (!TestNotNull(TEXT("aldric's tree"), Aldric)) { return false; }
	const FSimDialogueNode* Hello = Aldric->FindNode(Aldric->Start);
	if (!TestNotNull(TEXT("start node"), Hello)) { return false; }
	FSimNpc Priest;
	Priest.Attitude = 10;
	const TArray<FName> NoFlags;
	const TArray<FName> Found = { FName(TEXT("found_cult")) };
	// The ledger option needs the missing-folk quest's report step (never shown without the story state), and the acolyte's
	// litany needs an acolyte in the party (never shown without the party's backgrounds).
	TestEqual(TEXT("flagged option hidden"), SimNpc::AvailableOptions(Rules, Priest, *Hello, NoFlags).Num(), Hello->Options.Num() - 3);
	TestEqual(TEXT("flagged option shown"), SimNpc::AvailableOptions(Rules, Priest, *Hello, Found).Num(), Hello->Options.Num() - 2);
	Priest.OptionsUsed.Add(TEXT("hello:2"));
	TestEqual(TEXT("once options go"), SimNpc::AvailableOptions(Rules, Priest, *Hello, Found).Num(), Hello->Options.Num() - 3);

	// Validation catches broken specs.
	FSimNpcRules Broken;
	TArray<FString> Errors;
	FSimNpcRules::LoadFromStrings(
		TEXT("{\"axes\":[{\"id\":\"greed\"}],\"attitudeBands\":[{\"id\":\"neutral\",\"min\":-100}],\"archetypes\":[{\"id\":\"x\",\"personality\":{\"wit\":[0,1]}}],\"fallbackArchetype\":\"x\"}"),
		TEXT("{\"verbs\":[{\"id\":\"v\",\"name\":\"V\",\"check\":{\"skills\":[\"juggling\"]},\"success\":[{\"teleport\":1}]}]}"),
		TEXT("{\"trees\":[{\"id\":\"t\",\"start\":\"a\",\"nodes\":[{\"id\":\"a\",\"line\":\"Hi\",\"options\":[{\"text\":\"Go\",\"next\":\"nowhere\"}]}]}]}"),
		Broken, Errors);
	TestTrue(TEXT("unknown effect refused at load"), Errors.ContainsByPredicate([](const FString& E) { return E.Contains(TEXT("teleport")); }));
	Errors.Reset();
	Broken.Validate(Data.Utility, Data.WorldRules, Data.Content, Errors);
	TestTrue(TEXT("unknown skill"), Errors.ContainsByPredicate([](const FString& E) { return E.Contains(TEXT("juggling")); }));
	TestTrue(TEXT("unknown trait"), Errors.ContainsByPredicate([](const FString& E) { return E.Contains(TEXT("wit")); }));
	TestTrue(TEXT("unknown node"), Errors.ContainsByPredicate([](const FString& E) { return E.Contains(TEXT("nowhere")); }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimNpcCampaignTest, "Adventuring.Sim.Npc.Campaign", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimNpcCampaignTest::RunTest(const FString& Parameters)
{
	FNpcTestData Data;
	if (!NpcTestLoad(*this, Data)) { return false; }
	int32 Talks = 0;
	int32 Verbs = 0;
	int32 Exposed = 0;
	int32 AldricFights = 0;
	for (uint64 Seed = 1; Seed <= 12; ++Seed)
	{
		FSimWorldCampaign Campaign;
		TArray<FString> Errors;
		if (!TestTrue(TEXT("starts"), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Seed, Errors))) { return false; }

		// Named NPCs live in zones of their kinds; area NPCs match the area's slots.
		for (const FSimNamedNpcDef& Def : Data.NpcRules.Named)
		{
			const int32 Index = NpcTestFind(Campaign, Def.Id);
			if (Index != INDEX_NONE)
			{
				TestTrue(TEXT("placed in a zone of its kind"), Def.Kinds.Contains(Campaign.World.Zones[Campaign.Npcs[Index].Zone].Kind));
			}
		}
		const FSimArea& Area = *Campaign.CurrentArea();
		int32 Slots = 0;
		for (const FSimAreaLocation& Place : Area.Locations)
		{
			Slots += Place.Npcs.Num();
		}
		int32 Here = 0;
		for (const FSimNpc& Npc : Campaign.Npcs)
		{
			Here += Npc.Zone == Campaign.Zone && !Npc.bNamed ? 1 : 0;
			TestTrue(TEXT("built zones' NPCs have a place"), !Campaign.Areas.Contains(Npc.Zone) || Area.Locations.IsValidIndex(Npc.Location) || Npc.Zone != Campaign.Zone);
		}
		TestEqual(TEXT("one NPC per slot"), Here, Slots);

		// Same seed, same people.
		FSimWorldCampaign Again;
		Again.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Seed, Errors);
		TestEqual(TEXT("same NPCs from the same seed"), Again.Npcs.Num(), Campaign.Npcs.Num());
		for (int32 Index = 0; Index < FMath::Min(Again.Npcs.Num(), Campaign.Npcs.Num()); ++Index)
		{
			TestTrue(TEXT("same NPC"), Again.Npcs[Index].Name == Campaign.Npcs[Index].Name && Again.Npcs[Index].Attitude == Campaign.Npcs[Index].Attitude);
		}

		// Every NPC in the start area: talk, and try every verb.
		FString Message;
		for (int32 Place = 0; Place < Area.Locations.Num(); ++Place)
		{
			if (!Campaign.GoTo(Place, Message))
			{
				continue;
			}
			NpcTestSettle(Campaign, Data);
			for (const int32 NpcIndex : Campaign.NpcsHere())
			{
				if (Campaign.Talk(NpcIndex, Message))
				{
					Talks++;
					Campaign.EndTalk();
				}
				for (const FSimNpcVerbDef& Verb : Data.NpcRules.Verbs)
				{
					if (Campaign.Phase != ESimCampaignPhase::InArea || !Campaign.NpcsHere().Contains(NpcIndex))
					{
						break;
					}
					const int32 CoinBefore = Campaign.Coin;
					const int32 Cost = SimNpc::VerbCost(Campaign.Npcs[NpcIndex], Verb);
					const bool bOpen = Campaign.VerbBlocked(NpcIndex, Verb.Id).IsEmpty();
					TestEqual(TEXT("interacts exactly when not blocked"), Campaign.Interact(NpcIndex, Verb.Id, Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message), bOpen);
					if (bOpen)
					{
						Verbs++;
						const bool bCoinEffect = Verb.Success.ContainsByPredicate([](const FSimNpcEffect& E) { return E.Kind == ESimNpcEffectKind::Coin || E.Kind == ESimNpcEffectKind::StealCoin; });
						TestTrue(TEXT("pays the cost"), bCoinEffect || Campaign.Coin == CoinBefore - Cost);
						if (Verb.Limit != ESimVerbLimit::None)
						{
							TestFalse(TEXT("limited verbs can't repeat at once"), Campaign.VerbBlocked(NpcIndex, Verb.Id).IsEmpty());
						}
					}
					NpcTestSettle(Campaign, Data);
				}
			}
		}

		// Brother Aldric: talk through his tree.
		const int32 AldricIndex = NpcTestFind(Campaign, FName(TEXT("brother_aldric")));
		if (AldricIndex == INDEX_NONE || !NpcTestTravel(Campaign, Data, Campaign.Npcs[AldricIndex].Zone))
		{
			continue;
		}
		const FSimNpc& Aldric = Campaign.Npcs[AldricIndex];
		TestTrue(TEXT("Aldric has a place"), Campaign.CurrentArea()->Locations.IsValidIndex(Aldric.Location));
		Campaign.GoTo(Aldric.Location, Message);
		NpcTestSettle(Campaign, Data);
		if (!TestTrue(TEXT("talk to Aldric"), Campaign.Talk(AldricIndex, Message))) { continue; }
		TestTrue(TEXT("his tree starts"), Campaign.TalkNodeDef() && Campaign.TalkNodeDef()->Id == FName(TEXT("hello")));
		TestFalse(TEXT("no accusation before the cult is found"), Campaign.TalkOptions().Contains(3));
		TestTrue(TEXT("ask about the parish"), Campaign.ChooseOption(1, Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message));
		TestTrue(TEXT("parish node"), Campaign.TalkNodeDef() && Campaign.TalkNodeDef()->Id == FName(TEXT("parish")));
		TestTrue(TEXT("back"), Campaign.ChooseOption(0, Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message));
		TestTrue(TEXT("heard of the well"), Campaign.StoryFlags.Contains(FName(TEXT("heard_of_well"))));
		TestTrue(TEXT("work"), Campaign.ChooseOption(0, Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message));
		const int32 Coin = Campaign.Coin;
		const int32 Attitude = Campaign.Npcs[AldricIndex].Attitude;
		TestTrue(TEXT("give to the poor box"), Campaign.ChooseOption(0, Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message));
		TestEqual(TEXT("paid"), Campaign.Coin, Coin - 5);
		TestEqual(TEXT("warmer"), Campaign.Npcs[AldricIndex].Attitude, FMath::Min(100, Attitude + 15));
		TestTrue(TEXT("back again"), Campaign.ChooseOption(0, Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message));
		TestTrue(TEXT("at hello"), Campaign.TalkNodeDef() && Campaign.TalkNodeDef()->Id == FName(TEXT("hello")));
		TestTrue(TEXT("to work again"), Campaign.ChooseOption(0, Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message));
		TestFalse(TEXT("the gift is once only"), Campaign.TalkOptions().Contains(0));
		Campaign.ChooseOption(1, Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message);

		// Found out: the accusation turns him, and he fights.
		Campaign.StoryFlags.AddUnique(FName(TEXT("found_cult")));
		TestTrue(TEXT("accusation offered"), Campaign.TalkOptions().Contains(3));
		TestTrue(TEXT("accuse him"), Campaign.ChooseOption(3, Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message));
		TestTrue(TEXT("he fights"), Campaign.Phase == ESimCampaignPhase::FightPending && Campaign.PendingSource == ESimFightSource::Npc);
		TestEqual(TEXT("the talk is over"), Campaign.TalkNpc, INDEX_NONE);
		AldricFights++;
		NpcTestSettle(Campaign, Data);
		TestFalse(TEXT("he won't talk now"), Campaign.Talk(AldricIndex, Message));

		// Going through the hidden way in his zone sets his exposed flag.
		Campaign.StoryFlags.Remove(FName(TEXT("found_cult")));
		const TArray<int32> Secrets = Campaign.World.SecretsIn(Campaign.Npcs[AldricIndex].Zone);
		if (Secrets.Num() > 0 && NpcTestTravel(Campaign, Data, Secrets[0]))
		{
			TestTrue(TEXT("found out"), Campaign.StoryFlags.Contains(FName(TEXT("found_cult"))));
			Exposed++;
		}
	}
	AddInfo(FString::Printf(TEXT("%d talks, %d interactions; Aldric fought %d times, found out through his hidden way %d times"), Talks, Verbs, AldricFights, Exposed));
	TestTrue(TEXT("talks and interactions happened"), Talks > 0 && Verbs > 0);
	TestTrue(TEXT("Aldric's tree played"), AldricFights > 0);
	return true;
}

#endif
