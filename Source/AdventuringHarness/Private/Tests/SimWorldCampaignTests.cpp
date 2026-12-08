// Adventuring - automation tests for the playable world campaign the map screen drives.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimArea.h"
#include "SimCampaign.h"
#include "SimChecks.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimSite.h"
#include "SimWorld.h"
#include "SimWorldCampaign.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	struct FCampaignTestData
	{
		FSimContent Content;
		FSimUtilityContent Utility;
		FSimSiteTemplates Sites;
		FSimWorldRules WorldRules;
		FSimAreaRules AreaRules;
		FSimCampaignRules PartyRules;
		FSimPartyState Party;
		TArray<FSimHeroSheet> Sheets;
	};

	bool CampaignLoad(FAutomationTestBase& Test, FCampaignTestData& Out, uint64 PartySeed = 1)
	{
		TArray<FString> Errors;
		const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
		FSimContentLoader::LoadFromDirectory(Dir, Out.Content, Errors);
		FSimUtilityContent::LoadFromDirectory(Dir, Out.Utility, Errors);
		FSimSiteTemplates::LoadFromDirectory(Dir, Out.Sites, Errors);
		FSimWorldRules::LoadFromDirectory(Dir, Out.WorldRules, Errors);
		FSimAreaRules::LoadFromDirectory(Dir, Out.AreaRules, Errors);
		const TArray<FName> Lineup = { FName(TEXT("guardian_warrior")), FName(TEXT("mender_cleric")), FName(TEXT("assassin_rogue")), FName(TEXT("evoker_magus")) };
		SimCampaign::CreateParty(Out.Content, Lineup, 1, PartySeed, 0, Out.PartyRules, Out.Party, Errors);
		SimChecks::GiveUtilityDecks(Out.Content, Out.Utility, Out.Party, Out.PartyRules);
		SimChecks::BuildSheets(Out.Content, Out.Utility, Out.Party, 1, Out.Sheets, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return Errors.Num() == 0;
	}

	/** Wins every fight the campaign hands out and plays out travel, until the party stands in an area (or a guard runs out). */
	int32 CampaignSettle(FSimWorldCampaign& Campaign, FCampaignTestData& Data)
	{
		int32 Fights = 0;
		for (int32 Guard = 0; Guard < 100; ++Guard)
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
				Fights++;
			}
			else
			{
				break;
			}
		}
		return Fights;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimWorldCampaignAreaTest, "Adventuring.Sim.WorldCampaign.Area", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimWorldCampaignAreaTest::RunTest(const FString& Parameters)
{
	FCampaignTestData Data;
	if (!CampaignLoad(*this, Data)) { return false; }
	FSimWorldCampaign Campaign;
	TArray<FString> Errors;
	if (!TestTrue(TEXT("starts"), Campaign.Start(Data.WorldRules, Data.AreaRules, 3, Errors))) { return false; }
	TestTrue(TEXT("in the start zone's area"), Campaign.Phase == ESimCampaignPhase::InArea && Campaign.Zone == Campaign.World.Start && Campaign.CurrentArea() != nullptr);
	TestEqual(TEXT("at the exit"), Campaign.Location, 0);

	// Can't travel from inside an area.
	FString Message;
	TestFalse(TEXT("must leave before travelling"), Campaign.SetOut(Campaign.World.Routes[Campaign.World.RoutesOf(Campaign.World.Start)[0]].Other(Campaign.World.Start), Message));

	// Walk every location and take on every event.
	const int32 Count = Campaign.CurrentArea()->Locations.Num();
	int32 Events = 0;
	for (int32 Index = 1; Index < Count; ++Index)
	{
		TestTrue(TEXT("go to"), Campaign.GoTo(Index, Message));
		CampaignSettle(Campaign, Data);
		if (!Campaign.CurrentArea()->Locations[Index].Event.IsNone())
		{
			TestTrue(TEXT("take on the event"), Campaign.TakeOnEvent(Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message));
			TestFalse(TEXT("only once"), Campaign.TakeOnEvent(Data.Utility, Data.Sheets, Data.Party, Data.PartyRules, Message));
			Events++;
			CampaignSettle(Campaign, Data);
		}
	}
	TestTrue(TEXT("time passes in the area"), Campaign.Clock.Hour > Data.WorldRules.DayStartHour);

	// A night's rest: next morning.
	const int32 Day = Campaign.Clock.Day;
	TestTrue(TEXT("long rest"), Campaign.LongRest(Data.Party, Data.PartyRules, Message));
	CampaignSettle(Campaign, Data);
	TestEqual(TEXT("next day"), Campaign.Clock.Day, Day + 1);
	TestEqual(TEXT("morning"), Campaign.Clock.Hour, static_cast<double>(Data.WorldRules.DayStartHour), 1e-9);

	TestTrue(TEXT("leave"), Campaign.LeaveArea(Message));
	TestTrue(TEXT("on the map at the exit"), Campaign.Phase == ESimCampaignPhase::OnMap && Campaign.Location == 0);
	TestTrue(TEXT("back in"), Campaign.ReturnToArea(Message));
	TestTrue(TEXT("in again"), Campaign.Phase == ESimCampaignPhase::InArea);
	TestTrue(TEXT("the log has it all"), Campaign.Log.Num() > Count);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimWorldCampaignTravelTest, "Adventuring.Sim.WorldCampaign.Travel", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimWorldCampaignTravelTest::RunTest(const FString& Parameters)
{
	FCampaignTestData Data;
	if (!CampaignLoad(*this, Data)) { return false; }

	const auto Play = [&](uint64 Seed, FSimWorldCampaign& Campaign, int32& OutFights, int32& OutChunks)
	{
		TArray<FString> Errors;
		Campaign.Start(Data.WorldRules, Data.AreaRules, Seed, Errors);
		FString Message;
		OutFights = 0;
		OutChunks = 0;
		for (int32 Trip = 0; Trip < 6 && Campaign.Phase != ESimCampaignPhase::Over; ++Trip)
		{
			Campaign.LeaveArea(Message);
			int32 Target = INDEX_NONE;
			for (const FSimWorldZone& Zone : Campaign.World.Zones)
			{
				if (Campaign.Knowledge.IsKnown(Zone.Index) && !Campaign.Knowledge.IsVisited(Zone.Index))
				{
					Target = Zone.Index;
					break;
				}
			}
			if (Target == INDEX_NONE || !Campaign.SetOut(Target, Message))
			{
				break;
			}
			for (int32 Guard = 0; Guard < 50 && Campaign.Phase != ESimCampaignPhase::InArea; ++Guard)
			{
				if (Campaign.Phase == ESimCampaignPhase::Travelling)
				{
					OutChunks++;
					const FSimTravelChunk& Chunk = Campaign.Chunk;
					TestEqual(TEXT("an hour mark per event"), Chunk.EventHours.Num(), Chunk.Result.Events.Num());
					for (int32 Index = 0; Index < Chunk.EventHours.Num(); ++Index)
					{
						TestTrue(TEXT("event hours in order and inside the chunk"), Chunk.EventHours[Index] >= (Index > 0 ? Chunk.EventHours[Index - 1] : 0.0) - 1e-9
							&& Chunk.EventHours[Index] <= Chunk.Result.Hours + 1e-6);
					}
					// The token starts where the party was and ends where the chunk ends.
					const FSimWorldPoint Start = Campaign.TokenAt(0.0);
					const FSimWorldPoint End = Campaign.TokenAt(Chunk.Result.Hours);
					if (Chunk.StartPlan.Leg == 0 && Chunk.StartPlan.LegHoursDone <= 0.0)
					{
						const FSimWorldPoint From = Campaign.World.Zones[Chunk.StartPlan.Path[0]].Position;
						TestTrue(TEXT("token starts at the departure zone"), FMath::Abs(Start.X - From.X) < 1e-6 && FMath::Abs(Start.Y - From.Y) < 1e-6);
					}
					if (Chunk.Result.bArrived)
					{
						const FSimWorldPoint To = Campaign.World.Zones[Target].Position;
						TestTrue(TEXT("token ends at the destination"), FMath::Abs(End.X - To.X) < 1e-6 && FMath::Abs(End.Y - To.Y) < 1e-6);
					}
					// The map shows what was known before the chunk until it's committed.
					TestFalse(TEXT("destination not yet visited on the shown map"), Chunk.Result.bArrived && Chunk.KnowledgeBefore.IsVisited(Target));
					Campaign.CommitTravel(Data.Party, Data.PartyRules);
				}
				else if (Campaign.Phase == ESimCampaignPhase::FightPending)
				{
					FName Scenario;
					TestTrue(TEXT("take the fight"), Campaign.TakePendingFight(Scenario));
					TestNotNull(TEXT("fight exists"), Data.Content.FindScenario(Scenario));
					TestFalse(TEXT("no second take"), Campaign.TakePendingFight(Scenario));
					Campaign.FightFinished(true, false);
					OutFights++;
				}
				else
				{
					break;
				}
			}
			if (Campaign.Phase == ESimCampaignPhase::InArea)
			{
				TestEqual(TEXT("arrived where we set out for"), Campaign.Zone, Target);
				TestTrue(TEXT("visited now"), Campaign.Knowledge.IsVisited(Target));
			}
		}
	};

	FSimWorldCampaign A;
	FSimWorldCampaign B;
	int32 FightsA = 0;
	int32 ChunksA = 0;
	int32 FightsB = 0;
	int32 ChunksB = 0;
	Play(5, A, FightsA, ChunksA);
	Play(5, B, FightsB, ChunksB);
	TestTrue(TEXT("travel happened, in chunks broken by fights"), ChunksA >= 6 && ChunksA >= FightsA);
	TestEqual(TEXT("deterministic"), FightsA, FightsB);
	TestEqual(TEXT("deterministic log"), A.Log.Num(), B.Log.Num());
	TestTrue(TEXT("days pass"), A.Clock.Day > 1);
	AddInfo(FString::Printf(TEXT("6 trips: %d chunks, %d fights, day %d"), ChunksA, FightsA, A.Clock.Day));

	// A wipe ends the campaign.
	FSimWorldCampaign C;
	TArray<FString> Errors;
	C.Start(Data.WorldRules, Data.AreaRules, 5, Errors);
	FString Message;
	C.RevealAll();
	C.LeaveArea(Message);
	bool bFought = false;
	for (const FSimWorldZone& Zone : C.World.Zones)
	{
		if (Zone.Index == C.Zone || Zone.bSecret || !C.SetOut(Zone.Index, Message))
		{
			continue;
		}
		for (int32 Guard = 0; Guard < 20 && !bFought; ++Guard)
		{
			if (C.Phase == ESimCampaignPhase::Travelling)
			{
				C.CommitTravel(Data.Party, Data.PartyRules);
			}
			else if (C.Phase == ESimCampaignPhase::FightPending)
			{
				FName Scenario;
				C.TakePendingFight(Scenario);
				C.FightFinished(false, true);
				bFought = true;
			}
			else if (C.Phase == ESimCampaignPhase::InArea)
			{
				C.LeaveArea(Message);
				break;
			}
		}
		if (bFought)
		{
			break;
		}
	}
	TestTrue(TEXT("found a fight to lose"), bFought);
	TestTrue(TEXT("wiped: over"), C.Phase == ESimCampaignPhase::Over);
	FString Ignored;
	TestFalse(TEXT("nothing more to do"), C.LeaveArea(Ignored));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimWorldCampaignDungeonTest, "Adventuring.Sim.WorldCampaign.Dungeon", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimWorldCampaignDungeonTest::RunTest(const FString& Parameters)
{
	FCampaignTestData Data;
	if (!CampaignLoad(*this, Data)) { return false; }
	FSimWorldCampaign Campaign;
	TArray<FString> Errors;
	Campaign.Start(Data.WorldRules, Data.AreaRules, 2, Errors);
	Campaign.RevealAll();

	// Travel to the nearest zone with a dungeon.
	int32 Target = INDEX_NONE;
	double Best = 1e18;
	for (const FSimWorldZone& Zone : Campaign.World.Zones)
	{
		const FSimTravelPlan Plan = Campaign.PlanTo(Zone.Index);
		if (!Zone.AreaTemplate.IsNone() && Plan.Path.Num() > 1 && Plan.Path.Num() < Best)
		{
			Best = Plan.Path.Num();
			Target = Zone.Index;
		}
	}
	if (!TestTrue(TEXT("a dungeon zone"), Target != INDEX_NONE)) { return false; }
	FString Message;
	Campaign.LeaveArea(Message);
	TestTrue(TEXT("set out"), Campaign.SetOut(Target, Message));
	CampaignSettle(Campaign, Data);
	if (!TestEqual(TEXT("there"), Campaign.Zone, Target)) { return false; }

	const int32 Site = Campaign.CurrentArea()->SiteLocation();
	TestFalse(TEXT("no dungeon at the exit"), Campaign.EnterDungeon(Data.Content, Data.Sites, Message));
	Campaign.GoTo(Site, Message);
	CampaignSettle(Campaign, Data);
	int32 Rooms = 0;
	for (int32 Guard = 0; Guard < 30; ++Guard)
	{
		if (!Campaign.EnterDungeon(Data.Content, Data.Sites, Message))
		{
			break;
		}
		TestTrue(TEXT("a dungeon fight waits"), Campaign.Phase == ESimCampaignPhase::FightPending);
		FName Scenario;
		Campaign.TakePendingFight(Scenario);
		TestNotNull(TEXT("room fight exists"), Data.Content.FindScenario(Scenario));
		Campaign.FightFinished(true, false);
		TestTrue(TEXT("back in the area between rooms"), Campaign.Phase == ESimCampaignPhase::InArea);
		Rooms++;
	}
	const FSimZoneState* State = Campaign.CurrentZoneState();
	TestTrue(TEXT("dungeon done"), State && State->bDungeonDone);
	TestTrue(TEXT("every room fought"), State && Rooms == State->DungeonFights.Num() && Rooms >= 2);
	TestFalse(TEXT("no more"), Campaign.EnterDungeon(Data.Content, Data.Sites, Message));
	AddInfo(FString::Printf(TEXT("dungeon of %d fights"), Rooms));

	// Losing a room throws the party out, progress kept.
	FSimWorldCampaign Other;
	Other.Start(Data.WorldRules, Data.AreaRules, 2, Errors);
	Other.RevealAll();
	Other.LeaveArea(Message);
	Other.SetOut(Target, Message);
	CampaignSettle(Other, Data);
	Other.GoTo(Site, Message);
	CampaignSettle(Other, Data);
	Other.EnterDungeon(Data.Content, Data.Sites, Message);
	FName Scenario;
	Other.TakePendingFight(Scenario);
	Other.FightFinished(false, false);
	TestTrue(TEXT("out of the dungeon, still in the area"), Other.Phase == ESimCampaignPhase::InArea && Other.CurrentZoneState()->DungeonCleared == 0);
	TestTrue(TEXT("can go back in"), Other.EnterDungeon(Data.Content, Data.Sites, Message));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimWorldCampaignPerceptionTest, "Adventuring.Sim.WorldCampaign.Perception", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimWorldCampaignPerceptionTest::RunTest(const FString& Parameters)
{
	FCampaignTestData Data;
	if (!CampaignLoad(*this, Data)) { return false; }
	const FSimPartySenses Senses = SimArea::Senses(Data.Utility, Data.Sheets, Data.Party);
	TestTrue(TEXT("senses cover the skills"), Senses.IsSet());

	// The best hero rolls: the highest modifier among the living for any of the check's skills.
	const TArray<FName> Skills = { FName(TEXT("perception")), FName(TEXT("investigation")) };
	FName Skill;
	const FSimSense Best = Senses.BestFor(Skills, Skill);
	int32 Highest = MIN_int32;
	for (const FSimHeroSheet& Sheet : Data.Sheets)
	{
		for (const FName Each : Skills)
		{
			Highest = FMath::Max(Highest, Sheet.SkillModifier(Data.Utility, Each));
		}
	}
	TestEqual(TEXT("best modifier"), Best.Modifier, Highest);
	TestTrue(TEXT("names its skill"), Skills.Contains(Skill));

	// The dead don't look.
	FSimPartyState Fallen = Data.Party;
	Fallen.Heroes[Best.Hero].bDead = true;
	FName FallenSkill;
	TestTrue(TEXT("someone else rolls"), SimArea::Senses(Data.Utility, Data.Sheets, Fallen).BestFor(Skills, FallenSkill).Hero != Best.Hero);

	// Each place rolls once on the first visit (waiting for the senses if they aren't known yet), and never again.
	// Search mode doubles walking time and gives each place one more roll, with advantage.
	int32 Hosts = 0;
	int32 Spotted = 0;
	int32 SecondLooks = 0;
	int32 SecondFinds = 0;
	int32 HiddenLines = 0;
	const auto Hours = [](const FSimWorldCampaign& Campaign) { return Campaign.Clock.Day * 24.0 + Campaign.Clock.Hour; };
	for (uint64 Seed = 1; Seed <= 40; ++Seed)
	{
		FSimWorldCampaign Campaign;
		TArray<FString> Errors;
		if (!TestTrue(TEXT("starts"), Campaign.Start(Data.WorldRules, Data.AreaRules, Seed, Errors))) { return false; }
		const int32 Start = Campaign.World.Start;
		TestFalse(TEXT("no roll before the senses are known"), Campaign.CurrentZoneState()->Locations[0].bPerceived);
		Campaign.SetSenses(Senses);
		TestTrue(TEXT("the exit rolls once the senses are known"), Campaign.CurrentZoneState()->Locations[0].bPerceived);

		FString Message;
		const int32 Count = Campaign.CurrentArea()->Locations.Num();
		for (int32 Index = 1; Index < Count; ++Index)
		{
			const double Before = Hours(Campaign);
			TestTrue(TEXT("go to"), Campaign.GoTo(Index, Message));
			TestEqual(TEXT("a walk takes half an hour"), Hours(Campaign) - Before, 0.5, 1e-9);
			TestTrue(TEXT("rolled on the first visit"), Campaign.CurrentZoneState()->Locations[Index].bPerceived);
			CampaignSettle(Campaign, Data);
		}
		const FSimZoneState& State = *Campaign.CurrentZoneState();
		const int32 Secrets = Campaign.World.SecretsIn(Start).Num();
		TestEqual(TEXT("one free roll per hidden way"), State.SecretsSpotted.Num() + State.SecretsMissed.Num(), Secrets);
		for (const int32 Found : State.SecretsSpotted)
		{
			TestTrue(TEXT("spotted ways go on the map"), Campaign.Knowledge.IsKnown(Found));
		}
		for (const int32 Missed : State.SecretsMissed)
		{
			TestFalse(TEXT("missed ways stay hidden"), Campaign.Knowledge.IsKnown(Missed));
		}
		Hosts += Secrets;
		Spotted += State.SecretsSpotted.Num();

		// Walking back rolls nothing new.
		const int32 Log = Campaign.Log.Num();
		TestTrue(TEXT("back to the exit"), Campaign.GoTo(0, Message));
		CampaignSettle(Campaign, Data);
		TestEqual(TEXT("no second free roll"), Campaign.Log.Num(), Log + 1);

		// Search mode: turning it on searches the exit, then every place gets one careful look.
		const TArray<int32> MissedBefore = State.SecretsMissed;
		double Before = Hours(Campaign);
		TestTrue(TEXT("search mode on"), Campaign.SetSearchMode(true, Message));
		TestEqual(TEXT("searching where you stand takes half an hour"), Hours(Campaign) - Before, 0.5, 1e-9);
		TestTrue(TEXT("the exit searched"), Campaign.CurrentZoneState()->Locations[0].bActiveSearched);
		for (int32 Index = 1; Index < Count; ++Index)
		{
			Before = Hours(Campaign);
			TestTrue(TEXT("go to, searching"), Campaign.GoTo(Index, Message));
			TestEqual(TEXT("a walk takes an hour in search mode"), Hours(Campaign) - Before, 1.0, 1e-9);
			TestTrue(TEXT("searched on arrival"), Campaign.CurrentZoneState()->Locations[Index].bActiveSearched);
			CampaignSettle(Campaign, Data);
		}
		TestEqual(TEXT("every hidden way counted once"), State.SecretsSpotted.Num() + State.SecretsMissed.Num(), Secrets);
		SecondLooks += MissedBefore.Num();
		for (const int32 Missed : MissedBefore)
		{
			SecondFinds += Campaign.Knowledge.IsKnown(Missed) ? 1 : 0;
		}
		const int32 Searched = Campaign.Log.Num();
		TestTrue(TEXT("back to the exit again"), Campaign.GoTo(0, Message));
		CampaignSettle(Campaign, Data);
		TestEqual(TEXT("one careful look per place"), Campaign.Log.Num(), Searched + 1);
		TestTrue(TEXT("search mode off"), Campaign.SetSearchMode(false, Message));
		TestFalse(TEXT("only once"), Campaign.SetSearchMode(false, Message));

		for (const FSimWorldLogEntry& Entry : Campaign.Log)
		{
			HiddenLines += Entry.bHidden ? 1 : 0;
		}
	}
	AddInfo(FString::Printf(TEXT("first visits spotted %d of %d hidden ways; search mode found %d of the %d missed; %d hidden log lines for the DM"),
		Spotted, Hosts, SecondFinds, SecondLooks, HiddenLines));
	TestTrue(TEXT("some spotted, some missed"), Hosts > 0 && Spotted > 0 && Spotted < Hosts);
	TestTrue(TEXT("search mode finds some of the missed"), SecondLooks > 0 && SecondFinds > 0);
	return true;
}

#endif
