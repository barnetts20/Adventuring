// Adventuring - automation tests for zone areas: generation from world zones, hidden entrances, exploring on foot.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimArea.h"
#include "SimCampaign.h"
#include "SimChecks.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimSite.h"
#include "SimWorld.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	struct FAreaTestData
	{
		FSimContent Content;
		FSimUtilityContent Utility;
		FSimSiteTemplates Sites;
		FSimWorldRules WorldRules;
		FSimAreaRules AreaRules;
	};

	bool AreaLoad(FAutomationTestBase& Test, FAreaTestData& Out)
	{
		TArray<FString> Errors;
		const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
		FSimContentLoader::LoadFromDirectory(Dir, Out.Content, Errors);
		FSimUtilityContent::LoadFromDirectory(Dir, Out.Utility, Errors);
		FSimSiteTemplates::LoadFromDirectory(Dir, Out.Sites, Errors);
		FSimWorldRules::LoadFromDirectory(Dir, Out.WorldRules, Errors);
		FSimAreaRules::LoadFromDirectory(Dir, Out.AreaRules, Errors);
		if (Errors.Num() == 0)
		{
			Out.AreaRules.Validate(Out.WorldRules, Out.Content, Out.Utility, Out.Sites, Errors);
		}
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return Errors.Num() == 0;
	}

	bool AreaParty(FAutomationTestBase& Test, const FAreaTestData& Data, uint64 Seed, FSimPartyState& OutParty, TArray<FSimHeroSheet>& OutSheets)
	{
		TArray<FString> Errors;
		FSimCampaignRules Rules;
		const TArray<FName> Lineup = { FName(TEXT("guardian_warrior")), FName(TEXT("mender_cleric")), FName(TEXT("assassin_rogue")), FName(TEXT("evoker_magus")) };
		SimCampaign::CreateParty(Data.Content, Lineup, 1, Seed, 0, Rules, OutParty, Errors);
		SimChecks::GiveUtilityDecks(Data.Content, Data.Utility, OutParty, Rules);
		SimChecks::BuildSheets(Data.Content, Data.Utility, OutParty, 1, OutSheets, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return Errors.Num() == 0;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimAreaContentTest, "Adventuring.Sim.Area.Content", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimAreaContentTest::RunTest(const FString& Parameters)
{
	FAreaTestData Data;
	if (!AreaLoad(*this, Data)) { return false; }
	for (const FSimZoneKindDef& Kind : Data.WorldRules.Kinds)
	{
		TestNotNull(*FString::Printf(TEXT("area for %s"), *Kind.Id.ToString()), Data.AreaRules.FindArea(Kind.Id));
	}
	for (const FSimLocationDef& Location : Data.AreaRules.Locations)
	{
		bool bUsed = false;
		for (const FSimAreaDef& Area : Data.AreaRules.Areas)
		{
			bUsed = bUsed || Area.Exit == Location.Id || Area.Required.Contains(Location.Id) || Area.Optional.Contains(Location.Id);
			// Or only in the bigger sizes (a city's cathedral and palace).
			for (const TArray<FName>& Extra : Area.ExtraFor)
			{
				bUsed = bUsed || Extra.Contains(Location.Id);
			}
		}
		TestTrue(*FString::Printf(TEXT("location %s is used by an area"), *Location.Id.ToString()), bUsed);
	}

	// Bad data is reported.
	TArray<FString> Errors;
	FSimAreaRules Bad;
	FSimAreaRules::LoadFromString(TEXT("{ \"locations\": [ { \"id\": \"a\", \"name\": \"A\", \"role\": \"moon\" } ], \"areas\": [ { \"kind\": \"town\", \"exit\": \"a\", \"required\": [\"nope\"] } ], ")
		TEXT("\"events\": [ { \"id\": \"e\", \"text\": \"t\", \"where\": [\"a\"], \"kind\": \"Dance\", \"skills\": [\"x\"], \"pass\": \"loot\", \"fail\": \"none\" } ] }"), Bad, Errors);
	TestTrue(TEXT("bad role, bad exit, bad check kind all reported"), Errors.Num() >= 3);

	// Cross-checks catch an area that can't hold its kind's hidden entrance.
	FSimAreaRules Broken = Data.AreaRules;
	for (FSimAreaDef& Area : Broken.Areas)
	{
		if (Area.Kind == FName(TEXT("town")))
		{
			Area.Optional.Remove(FName(TEXT("barn")));
			Area.OptionalMax = FMath::Min(Area.OptionalMax, Area.Optional.Num());
		}
	}
	TArray<FString> CrossErrors;
	TestFalse(TEXT("missing barn caught"), Broken.Validate(Data.WorldRules, Data.Content, Data.Utility, Data.Sites, CrossErrors));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimAreaGenerateTest, "Adventuring.Sim.Area.Generate", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimAreaGenerateTest::RunTest(const FString& Parameters)
{
	FAreaTestData Data;
	if (!AreaLoad(*this, Data)) { return false; }

	int32 Areas = 0;
	int32 Events = 0;
	int32 Npcs = 0;
	int32 Wander = 0;
	int32 Sites = 0;
	for (uint64 Seed = 1; Seed <= 15; ++Seed)
	{
		FSimWorld World;
		TArray<FString> Errors;
		if (!TestTrue(TEXT("world generates"), SimWorld::Generate(Data.WorldRules, Seed, World, Errors))) { continue; }
		for (const FSimWorldZone& Zone : World.Zones)
		{
			FSimArea Area;
			const FString Tag = FString::Printf(TEXT("seed %llu %s"), Seed, *Zone.Name);
			if (!TestTrue(*(Tag + TEXT(": area generates")), SimArea::Generate(Data.AreaRules, Data.WorldRules, World, Zone.Index, Area, Errors)))
			{
				continue;
			}
			Areas++;
			const FSimAreaDef* Def = Data.AreaRules.FindArea(Zone.Kind);
			TestTrue(*(Tag + TEXT(": exit first")), Area.Locations.Num() > 0 && Area.Locations[0].Role == ESimLocationRole::Exit && Area.Locations[0].Id == Def->Exit);
			for (const FName Required : Def->Required)
			{
				TestTrue(*FString::Printf(TEXT("%s: has %s"), *Tag, *Required.ToString()), Area.Find(Required) != INDEX_NONE);
			}
			TestEqual(*(Tag + TEXT(": level from danger")), Area.Level, Data.WorldRules.LevelFor(Zone.Danger));
			const int32 Site = Area.SiteLocation();
			TestTrue(*(Tag + TEXT(": a dungeon exactly when the kind has one")), (Site != INDEX_NONE) == !Zone.AreaTemplate.IsNone());
			if (Site != INDEX_NONE)
			{
				Sites++;
				TestEqual(*(Tag + TEXT(": dungeon at the far end")), Site, Area.Locations.Num() - 1);
				TestTrue(*(Tag + TEXT(": dungeon template")), Area.Locations[Site].SiteTemplate == Zone.AreaTemplate);
			}
			TSet<FString> Names;
			for (const FSimAreaLocation& Location : Area.Locations)
			{
				for (const FSimAreaNpc& Npc : Location.Npcs)
				{
					TestFalse(*(Tag + TEXT(": NPC names unique")), Names.Contains(Npc.Name));
					Names.Add(Npc.Name);
					Npcs++;
				}
				if (!Location.Event.IsNone())
				{
					Events++;
					TestTrue(*(Tag + TEXT(": event DC sane")), Location.EventCheck.DC >= 12 && Location.EventCheck.DC <= 25);
					TestTrue(*(Tag + TEXT(": event has skills")), Location.EventCheck.Skills.Num() > 0);
					if (Location.Fail == ESimAreaOutcome::Fight)
					{
						TestNotNull(*(Tag + TEXT(": event fight exists")), Data.Content.FindScenario(Location.FailScenario));
					}
				}
				if (!Location.WanderScenario.IsNone())
				{
					Wander++;
					TestTrue(*(Tag + TEXT(": wandering fights only in the wild")), Location.Role == ESimLocationRole::Wild);
					TestNotNull(*(Tag + TEXT(": wandering fight exists")), Data.Content.FindScenario(Location.WanderScenario));
				}
				for (const FSimAreaSecret& Secret : Location.Secrets)
				{
					TestEqual(*(Tag + TEXT(": entrance leads to one of this zone's secrets")), World.Zones[Secret.Zone].Host, Zone.Index);
					const FName Where = World.Zones[Secret.Zone].Entrance.Location;
					TestTrue(*(Tag + TEXT(": entrance where the feature says")), Where.IsNone() || Location.Id == Where);
					TestEqual(*(Tag + TEXT(": entrance DC")), Secret.Check.DC, World.Zones[Secret.Zone].EntranceDC);
				}
			}
			int32 Entrances = 0;
			for (const FSimAreaLocation& Location : Area.Locations)
			{
				Entrances += Location.Secrets.Num();
			}
			TestEqual(*(Tag + TEXT(": every secret has its entrance")), Entrances, World.SecretsIn(Zone.Index).Num());

			// Same zone, same area.
			FSimArea Again;
			SimArea::Generate(Data.AreaRules, Data.WorldRules, World, Zone.Index, Again, Errors);
			TestEqual(*(Tag + TEXT(": deterministic")), SimArea::Describe(Again, World), SimArea::Describe(Area, World));

			// The dungeon builds at the area's level (first world only, to keep the test quick).
			if (Seed == 1 && Site != INDEX_NONE)
			{
				const FSimSiteTemplate* Template = Data.Sites.Find(Area.Locations[Site].SiteTemplate);
				FSimSite Dungeon;
				TestTrue(*(Tag + TEXT(": dungeon generates")), Template && SimSite::Generate(Data.Content, *Template, Area.Level, Area.Locations[Site].SiteSeed, Dungeon, Errors));
			}
		}
		for (const FString& Error : Errors)
		{
			AddError(Error);
		}
	}
	AddInfo(FString::Printf(TEXT("%d areas: %d events, %d NPCs, %d wandering fights, %d dungeons"), Areas, Events, Npcs, Wander, Sites));
	TestTrue(TEXT("areas have events, people and some wandering fights"), Events > Areas / 2 && Npcs > Areas && Wander > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimAreaExploreTest, "Adventuring.Sim.Area.Explore", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimAreaExploreTest::RunTest(const FString& Parameters)
{
	FAreaTestData Data;
	if (!AreaLoad(*this, Data)) { return false; }

	int32 Hosts = 0;
	int32 Found = 0;
	int32 Passed = 0;
	int32 Failed = 0;
	int32 Fights = 0;
	int32 Rumors = 0;
	for (uint64 Seed = 1; Seed <= 30; ++Seed)
	{
		FSimWorld World;
		TArray<FString> Errors;
		SimWorld::Generate(Data.WorldRules, Seed, World, Errors);
		for (const FSimWorldZone& Zone : World.Zones)
		{
			if (Zone.bSecret)
			{
				continue;
			}
			FSimArea Area;
			SimArea::Generate(Data.AreaRules, Data.WorldRules, World, Zone.Index, Area, Errors);
			FSimPartyState Party;
			TArray<FSimHeroSheet> Sheets;
			if (!AreaParty(*this, Data, Seed * 100 + Zone.Index, Party, Sheets)) { return false; }
			FSimWorldKnowledge Map = SimWorld::StartKnowledge(World);
			SimWorld::Visit(World, Map, Zone.Index);
			int32 KnownBefore = 0;
			for (const ESimZoneKnowledge Known : Map.Zones) { KnownBefore += Known != ESimZoneKnowledge::Hidden ? 1 : 0; }

			FSimRng Rng(Seed, 402 + Zone.Index);
			FSimAreaExploreOptions Options;
			const FSimAreaVisit Visit = SimArea::Explore(Data.AreaRules, World, Map, Area, Data.Utility, Sheets, Party, Options, Rng);
			TestTrue(TEXT("visit enters and leaves by the exit"), Visit.Steps.Num() >= 2 && Visit.Steps[0].Kind == ESimAreaStepKind::Enter
				&& Visit.Steps.Last().Kind == ESimAreaStepKind::Leave);
			for (const FSimHeroState& Hero : Party.Heroes)
			{
				TestTrue(TEXT("area harm never kills"), Hero.HP >= 1 && Hero.HP <= Hero.MaxHP(Options.Rules));
			}
			int32 KnownAfter = 0;
			for (const ESimZoneKnowledge Known : Map.Zones) { KnownAfter += Known != ESimZoneKnowledge::Hidden ? 1 : 0; }
			TestEqual(TEXT("each rumor and find adds one zone to the map"), KnownAfter - KnownBefore, Visit.Rumors + Visit.SecretsFound);
			for (const FSimAreaStep& Step : Visit.Steps)
			{
				if (Step.Kind == ESimAreaStepKind::SecretSpotted)
				{
					TestTrue(TEXT("found secret on the map"), Map.IsKnown(Step.Zone));
					TestEqual(TEXT("and reachable from here"), SimWorld::FindPath(World, Map, Zone.Index, Step.Zone).Num(), 2);
				}
				if (Step.Kind == ESimAreaStepKind::Wander || (Step.Kind == ESimAreaStepKind::EventFailed && Step.Outcome == ESimAreaOutcome::Fight))
				{
					TestFalse(TEXT("fights name a scenario"), Step.Scenario.IsNone());
				}
				if (Step.Outcome == ESimAreaOutcome::Rumor && Step.Zone != INDEX_NONE)
				{
					TestFalse(TEXT("rumors never give away secrets"), World.Zones[Step.Zone].bSecret);
				}
			}
			Hosts += World.SecretsIn(Zone.Index).Num();
			TestEqual(TEXT("one perception roll per hidden way"), Visit.SecretsFound + Visit.SecretsMissed, World.SecretsIn(Zone.Index).Num());
			Found += Visit.SecretsFound;
			Passed += Visit.EventsPassed;
			Failed += Visit.EventsFailed;
			Fights += Visit.Fights;
			Rumors += Visit.Rumors;

			// Without the perception roll, nothing hidden is found.
			if (World.SecretsIn(Zone.Index).Num() > 0)
			{
				FSimWorldKnowledge Blind = SimWorld::StartKnowledge(World);
				SimWorld::Visit(World, Blind, Zone.Index);
				FSimAreaExploreOptions NoPerception;
				NoPerception.bPerceive = false;
				FSimRng Rng2(Seed, 403);
				const FSimAreaVisit Quiet = SimArea::Explore(Data.AreaRules, World, Blind, Area, Data.Utility, Sheets, Party, NoPerception, Rng2);
				TestEqual(TEXT("no perception, no find"), Quiet.SecretsFound, 0);
			}
		}
		for (const FString& Error : Errors)
		{
			AddError(Error);
		}
	}
	AddInfo(FString::Printf(TEXT("hidden ways found %d of %d; events passed %d, failed %d; %d fights; %d rumors"), Found, Hosts, Passed, Failed, Fights, Rumors));
	TestTrue(TEXT("some hidden ways found, some missed"), Hosts > 0 && Found > 0 && Found < Hosts);
	TestTrue(TEXT("events pass more often than not, but not always"), Passed > Failed && Failed > 0);
	TestTrue(TEXT("areas start some fights and spread rumors"), Fights > 0 && Rumors > 0);
	return true;
}

#endif
