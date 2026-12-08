// Adventuring - automation tests for the world map: generation, fog of war, secret entrances and timed travel.

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimChecks.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimSite.h"
#include "SimWorld.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	bool WorldLoad(FAutomationTestBase& Test, FSimWorldRules& OutRules)
	{
		TArray<FString> Errors;
		FSimWorldRules::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), OutRules, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return Errors.Num() == 0;
	}

	bool WorldMake(FAutomationTestBase& Test, const FSimWorldRules& Rules, uint64 Seed, FSimWorld& OutWorld)
	{
		TArray<FString> Errors;
		const bool bOk = SimWorld::Generate(Rules, Seed, OutWorld, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(FString::Printf(TEXT("seed %llu: %s"), Seed, *Error));
		}
		return bOk;
	}

	/** Do segments P1-P2 and Q1-Q2 cross (properly, not just meet at an end)? */
	bool WorldSegmentsCross(const FSimWorldPoint& P1, const FSimWorldPoint& P2, const FSimWorldPoint& Q1, const FSimWorldPoint& Q2)
	{
		const auto Cross = [](const FSimWorldPoint& O, const FSimWorldPoint& A, const FSimWorldPoint& B)
		{
			return (A.X - O.X) * (B.Y - O.Y) - (A.Y - O.Y) * (B.X - O.X);
		};
		const double D1 = Cross(Q1, Q2, P1);
		const double D2 = Cross(Q1, Q2, P2);
		const double D3 = Cross(P1, P2, Q1);
		const double D4 = Cross(P1, P2, Q2);
		return ((D1 > 1e-6 && D2 < -1e-6) || (D1 < -1e-6 && D2 > 1e-6)) && ((D3 > 1e-6 && D4 < -1e-6) || (D3 < -1e-6 && D4 > 1e-6));
	}

	int32 WorldFirstSecret(const FSimWorld& World)
	{
		for (const FSimWorldZone& Zone : World.Zones)
		{
			if (Zone.bSecret)
			{
				return Zone.Index;
			}
		}
		return INDEX_NONE;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimWorldContentTest, "Adventuring.Sim.World.Content", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimWorldContentTest::RunTest(const FString& Parameters)
{
	FSimWorldRules Rules;
	if (!WorldLoad(*this, Rules)) { return false; }
	TArray<FString> Errors;
	const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
	FSimContent Content;
	FSimUtilityContent Utility;
	FSimSiteTemplates Sites;
	FSimContentLoader::LoadFromDirectory(Dir, Content, Errors);
	FSimUtilityContent::LoadFromDirectory(Dir, Utility, Errors);
	FSimSiteTemplates::LoadFromDirectory(Dir, Sites, Errors);
	TestEqual(TEXT("content loads"), Errors.Num(), 0);

	// Every hostile scenario, area template and entrance skill in world.json exists.
	for (const TPair<int32, TArray<FName>>& Pair : Rules.Hostile)
	{
		for (const FName Scenario : Pair.Value)
		{
			TestNotNull(*FString::Printf(TEXT("hostile scenario %s"), *Scenario.ToString()), Content.FindScenario(Scenario));
		}
	}
	TestTrue(TEXT("danger tiers 1-3 have hostile pools"), Rules.Hostile.Contains(1) && Rules.Hostile.Contains(2) && Rules.Hostile.Contains(3));
	for (const FSimZoneKindDef& Kind : Rules.Kinds)
	{
		if (!Kind.AreaTemplate.IsNone())
		{
			TestNotNull(*FString::Printf(TEXT("%s area %s"), *Kind.Id.ToString(), *Kind.AreaTemplate.ToString()), Sites.Find(Kind.AreaTemplate));
		}
		for (const FSimSecretFeature& Feature : Kind.Features)
		{
			for (const FName Skill : Feature.Skills)
			{
				TestNotNull(*FString::Printf(TEXT("%s entrance skill %s"), *Kind.Id.ToString(), *Skill.ToString()), Utility.FindSkill(Skill));
			}
		}
	}
	TestTrue(TEXT("road beats trail beats wild for speed"), Rules.Routes[0].Speed > Rules.Routes[1].Speed && Rules.Routes[1].Speed > Rules.Routes[2].Speed);

	// Bad data is reported.
	FSimWorldRules Bad;
	TArray<FString> BadErrors;
	FSimWorldRules::LoadFromString(TEXT("{ \"hostile\": { \"x\": [] }, \"kinds\": [ { \"id\": \"a\", \"hosts\": [\"nope\"] } ] }"), Bad, BadErrors);
	TestTrue(TEXT("bad tier, unknown host, featureless host and no start kind all reported"), BadErrors.Num() >= 4);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimWorldGenerateTest, "Adventuring.Sim.World.Generate", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimWorldGenerateTest::RunTest(const FString& Parameters)
{
	FSimWorldRules Rules;
	if (!WorldLoad(*this, Rules)) { return false; }

	int32 SecretsTotal = 0;
	for (uint64 Seed = 1; Seed <= 40; ++Seed)
	{
		FSimWorld World;
		if (!WorldMake(*this, Rules, Seed, World)) { continue; }
		const FString Tag = FString::Printf(TEXT("seed %llu"), Seed);

		int32 Surface = 0;
		TSet<FString> Names;
		TMap<FName, int32> KindCount;
		for (const FSimWorldZone& Zone : World.Zones)
		{
			Surface += Zone.bSecret ? 0 : 1;
			SecretsTotal += Zone.bSecret ? 1 : 0;
			TestFalse(*(Tag + TEXT(": names are unique")), Names.Contains(Zone.Name));
			Names.Add(Zone.Name);
			KindCount.FindOrAdd(Zone.Kind)++;
			TestTrue(*(Tag + TEXT(": danger 1-3")), Zone.Danger >= 1 && Zone.Danger <= 3);
			const FSimZoneKindDef* Kind = Rules.FindKind(Zone.Kind);
			TestTrue(*(Tag + TEXT(": secret-only kinds only as secrets")), Kind && (!Kind->bSecretOnly || Zone.bSecret));
			if (Zone.bSecret)
			{
				TestTrue(*(Tag + TEXT(": secret has an entrance and DC")), !Zone.Entrance.Text.IsEmpty() && Zone.EntranceDC >= 12);
				TestTrue(*(Tag + TEXT(": secret is at least as dangerous as its host")), Zone.Danger >= World.Zones[Zone.Host].Danger);
			}
		}
		TestTrue(*(Tag + TEXT(": most zones placed")), Surface * 4 >= Rules.Zones * 3);
		for (const FSimZoneKindDef& Kind : Rules.Kinds)
		{
			const int32* Count = KindCount.Find(Kind.Id);
			TestTrue(*FString::Printf(TEXT("%s: %s within its cap"), *Tag, *Kind.Id.ToString()), Kind.Max <= 0 || !Count || *Count <= Kind.Max);
		}
		const FSimZoneKindDef* StartKind = Rules.FindKind(World.Zones[World.Start].Kind);
		TestTrue(*(Tag + TEXT(": start is a start kind")), StartKind && StartKind->bStart);
		TestEqual(*(Tag + TEXT(": start danger")), World.Zones[World.Start].Danger, 1);

		// Surface routes don't cross (straight segments: the Gabriel graph is planar), and their hours follow their kind.
		for (int32 I = 0; I < World.Routes.Num(); ++I)
		{
			const FSimWorldRoute& RI = World.Routes[I];
			TestEqual(*(Tag + TEXT(": hours = length / speed")), RI.Hours, RI.Length / Rules.Routes[static_cast<int32>(RI.Kind)].Speed, 1e-6);
			TestTrue(*(Tag + TEXT(": route has a drawing")), RI.Points.Num() >= 2);
			if (RI.Kind == ESimRouteKind::Secret)
			{
				continue;
			}
			for (int32 J = I + 1; J < World.Routes.Num(); ++J)
			{
				const FSimWorldRoute& RJ = World.Routes[J];
				if (RJ.Kind == ESimRouteKind::Secret || RI.Touches(RJ.A) || RI.Touches(RJ.B))
				{
					continue;
				}
				TestFalse(*FString::Printf(TEXT("%s: routes %d and %d cross"), *Tag, I, J),
					WorldSegmentsCross(World.Zones[RI.A].Position, World.Zones[RI.B].Position, World.Zones[RJ.A].Position, World.Zones[RJ.B].Position));
			}
		}
	}
	TestTrue(TEXT("secret zones get generated"), SecretsTotal >= 40 * FMath::Min(Rules.Secrets, 1));

	// Same seed, same world; different seed, different world.
	FSimWorld A;
	FSimWorld B;
	FSimWorld C;
	WorldMake(*this, Rules, 7, A);
	WorldMake(*this, Rules, 7, B);
	WorldMake(*this, Rules, 8, C);
	TestEqual(TEXT("deterministic"), SimWorld::Describe(A), SimWorld::Describe(B));
	TestEqual(TEXT("deterministic drawing"), SimWorld::ToSvg(A), SimWorld::ToSvg(B));
	TestNotEqual(TEXT("seeds differ"), SimWorld::Describe(A), SimWorld::Describe(C));
	TestTrue(TEXT("zone seeds differ"), A.Zones.Num() > 1 && A.Zones[0].Seed != A.Zones[1].Seed);

	// Too crowded a map is an error, not a hang.
	FSimWorldRules Crowded = Rules;
	Crowded.MinSpacing = 600.0;
	FSimWorld Fail;
	TArray<FString> Errors;
	TestFalse(TEXT("crowded map fails"), SimWorld::Generate(Crowded, 1, Fail, Errors));
	TestTrue(TEXT("crowded map says why"), Errors.Num() > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimWorldFogTest, "Adventuring.Sim.World.Fog", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimWorldFogTest::RunTest(const FString& Parameters)
{
	FSimWorldRules Rules;
	if (!WorldLoad(*this, Rules)) { return false; }
	FSimWorld World;
	uint64 Seed = 1;
	// A seed whose start zone hosts a secret, to test discovery from where the party stands.
	for (; Seed < 400; ++Seed)
	{
		TArray<FString> Errors;
		if (SimWorld::Generate(Rules, Seed, World, Errors) && World.SecretsIn(World.Start).Num() > 0)
		{
			break;
		}
	}
	if (!TestTrue(TEXT("found a world whose start hosts a secret"), World.SecretsIn(World.Start).Num() > 0)) { return false; }

	FSimWorldKnowledge Map = SimWorld::StartKnowledge(World);
	TestTrue(TEXT("start visited"), Map.IsVisited(World.Start));
	for (const FSimWorldZone& Zone : World.Zones)
	{
		const int32 Route = World.FindRoute(World.Start, Zone.Index);
		if (Zone.Index == World.Start)
		{
			continue;
		}
		if (Zone.bSecret)
		{
			TestFalse(*FString::Printf(TEXT("secret %s hidden at the start"), *Zone.Name), Map.IsKnown(Zone.Index));
			TestFalse(TEXT("secret route hidden"), Map.IsRouteKnown(Route));
		}
		else if (Route != INDEX_NONE)
		{
			TestTrue(*FString::Printf(TEXT("neighbour %s seen"), *Zone.Name), Map.Zones[Zone.Index] == ESimZoneKnowledge::Seen);
			TestTrue(TEXT("route out of the start known"), Map.IsRouteKnown(Route));
		}
		else
		{
			TestFalse(*FString::Printf(TEXT("far zone %s hidden"), *Zone.Name), Map.IsKnown(Zone.Index));
		}
	}
	// Routes between two seen zones stay unknown until one of them is visited.
	for (int32 Index = 0; Index < World.Routes.Num(); ++Index)
	{
		const FSimWorldRoute& Route = World.Routes[Index];
		if (!Route.Touches(World.Start))
		{
			TestFalse(TEXT("routes not out of a visited zone are unknown"), Map.IsRouteKnown(Index));
		}
	}

	// You can't travel into a secret zone you haven't found; once found it's on the map and reachable.
	const int32 Secret = World.SecretsIn(World.Start)[0];
	TestEqual(TEXT("no path to an unfound secret"), SimWorld::FindPath(World, Map, World.Start, Secret).Num(), 0);
	TestTrue(TEXT("discover"), SimWorld::Discover(World, Map, Secret));
	TestTrue(TEXT("found secret is seen"), Map.Zones[Secret] == ESimZoneKnowledge::Seen);
	TestEqual(TEXT("path to found secret"), SimWorld::FindPath(World, Map, World.Start, Secret).Num(), 2);
	TestFalse(TEXT("discover refuses a surface zone"), SimWorld::Discover(World, Map, World.Start));
	TestFalse(TEXT("reveal refuses a secret zone"), SimWorld::Reveal(World, Map, Secret));

	// Visiting a neighbour puts its routes and their far ends on the map.
	int32 Neighbour = INDEX_NONE;
	for (const int32 Route : World.RoutesOf(World.Start))
	{
		if (World.Routes[Route].Kind != ESimRouteKind::Secret)
		{
			Neighbour = World.Routes[Route].Other(World.Start);
			break;
		}
	}
	SimWorld::Visit(World, Map, Neighbour);
	for (const int32 Route : World.RoutesOf(Neighbour))
	{
		const int32 Other = World.Routes[Route].Other(Neighbour);
		if (!World.Zones[Other].bSecret)
		{
			TestTrue(TEXT("visited zone's routes known"), Map.IsRouteKnown(Route));
			TestTrue(TEXT("their far ends seen"), Map.IsKnown(Other));
		}
	}

	// A rumor puts a hidden zone next to the map on it, with one route.
	int32 Rumor = INDEX_NONE;
	for (const FSimWorldZone& Zone : World.Zones)
	{
		if (!Zone.bSecret && !Map.IsKnown(Zone.Index))
		{
			for (const int32 Route : World.RoutesOf(Zone.Index))
			{
				if (Map.IsKnown(World.Routes[Route].Other(Zone.Index)))
				{
					Rumor = Zone.Index;
				}
			}
		}
	}
	if (Rumor != INDEX_NONE)
	{
		TestTrue(TEXT("reveal"), SimWorld::Reveal(World, Map, Rumor));
		TestTrue(TEXT("revealed zone seen"), Map.Zones[Rumor] == ESimZoneKnowledge::Seen);
		TestTrue(TEXT("a path leads to it"), SimWorld::FindPath(World, Map, World.Start, Rumor).Num() >= 2);
	}

	// The fogged drawing leaves out what the party doesn't know.
	const FString Fogged = SimWorld::ToSvg(World, &Map);
	const FString Full = SimWorld::ToSvg(World);
	TestTrue(TEXT("fogged map draws less"), Fogged.Len() < Full.Len());
	for (const FSimWorldZone& Zone : World.Zones)
	{
		if (!Map.IsKnown(Zone.Index))
		{
			TestFalse(*FString::Printf(TEXT("hidden %s not drawn"), *Zone.Name), Fogged.Contains(Zone.Name));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimWorldTravelTest, "Adventuring.Sim.World.Travel", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimWorldTravelTest::RunTest(const FString& Parameters)
{
	FSimWorldRules Rules;
	if (!WorldLoad(*this, Rules)) { return false; }
	FSimWorld World;
	if (!WorldMake(*this, Rules, 5, World)) { return false; }

	// Unknown destinations are refused.
	FSimWorldKnowledge Map = SimWorld::StartKnowledge(World);
	int32 Far = INDEX_NONE;
	for (const FSimWorldZone& Zone : World.Zones)
	{
		if (!Zone.bSecret && !Map.IsKnown(Zone.Index))
		{
			Far = Zone.Index;
			break;
		}
	}
	FSimTravelPlan Refused = SimWorld::PlanTravel(World, Map, World.Start, Far);
	TestTrue(TEXT("unknown destination refused"), Refused.Path.Num() == 0 && !Refused.Error.IsEmpty());

	// Walk the whole map, leg by leg, with everything revealed: hours add up, nights are camped, the clock stays in daylight.
	FSimWorldKnowledge Full = SimWorld::StartKnowledge(World);
	for (const FSimWorldZone& Zone : World.Zones)
	{
		Full.Zones[Zone.Index] = ESimZoneKnowledge::Visited;
	}
	for (bool& Known : Full.Routes)
	{
		Known = true;
	}
	FSimRng Rng(99, 302);
	FSimWorldClock Clock;
	double Hours = 0.0;
	double ExpectedHours = 0.0;
	int32 Camps = 0;
	int32 Hostile = 0;
	int32 Friendly = 0;
	double RoadHours[static_cast<int32>(ESimRouteKind::Count)] = {};
	int32 RoadMeets[static_cast<int32>(ESimRouteKind::Count)] = {};
	int32 Here = World.Start;
	for (int32 Trip = 0; Trip < 300; ++Trip)
	{
		const TArray<int32> Routes = World.RoutesOf(Here);
		const FSimWorldRoute& Route = World.Routes[Routes[Rng.RangeInclusive(0, Routes.Num() - 1)]];
		const int32 To = Route.Other(Here);
		const int32 StartDay = Clock.Day;
		const FSimTravelResult Result = SimWorld::Travel(Rules, World, Full, Clock, Here, To, Rng);
		TestTrue(TEXT("arrived"), Result.bArrived);
		// The fastest known way can run through other zones rather than straight down the picked route.
		double LegHours = 0.0;
		for (const FSimTravelEvent& Event : Result.Events)
		{
			LegHours += Event.Kind == ESimTravelEventKind::Arrive ? World.Routes[Event.Route].Hours : 0.0;
		}
		TestTrue(TEXT("fastest way is no slower than the picked route"), LegHours <= Route.Hours + 1e-6);
		TestEqual(TEXT("trip hours = its legs' hours"), Result.Hours, LegHours, 1e-6);
		TestTrue(TEXT("clock in daylight"), Clock.Hour >= Rules.DayStartHour - 1e-9 && Clock.Hour <= Rules.DayStartHour + Rules.HoursPerDay + 1e-9);
		TestEqual(TEXT("one camp per day passed"), Clock.Day - StartDay, Result.Camps);
		TestTrue(TEXT("events open with depart and close with arrive"), Result.Events.Num() >= 2 && Result.Events[0].Kind == ESimTravelEventKind::Depart
			&& Result.Events.Last().Kind == ESimTravelEventKind::Arrive);
		for (const FSimTravelEvent& Event : Result.Events)
		{
			if (Event.Kind == ESimTravelEventKind::Hostile || Event.Kind == ESimTravelEventKind::CampAmbush)
			{
				TestFalse(TEXT("fights have a scenario"), Event.Scenario.IsNone());
			}
			if (Event.Kind == ESimTravelEventKind::Arrive)
			{
				RoadHours[static_cast<int32>(World.Routes[Event.Route].Kind)] += World.Routes[Event.Route].Hours;
			}
			if (Event.Kind == ESimTravelEventKind::Hostile || Event.Kind == ESimTravelEventKind::Friendly)
			{
				RoadMeets[static_cast<int32>(World.Routes[Event.Route].Kind)]++;
				TestTrue(TEXT("encounters happen on the route"), Event.Along > 0.0 && Event.Along <= 1.0 + 1e-9);
			}
		}
		Hours += Result.Hours;
		ExpectedHours += LegHours;
		Camps += Result.Camps;
		Hostile += Result.Hostile;
		Friendly += Result.Friendly;
		Here = To;
	}
	TestEqual(TEXT("hours add up"), Hours, ExpectedHours, 1e-6);
	TestTrue(TEXT("nights camped"), Camps > 0);
	TestTrue(TEXT("hostile and friendly encounters happen"), Hostile > 0 && Friendly > 0);
	AddInfo(FString::Printf(TEXT("300 legs: %.0f hours, %d camps, %d hostile, %d friendly"), Hours, Camps, Hostile, Friendly));
	for (int32 Kind = 0; Kind < static_cast<int32>(ESimRouteKind::Secret); ++Kind)
	{
		if (RoadHours[Kind] < 40.0)
		{
			continue;
		}
		const double Rate = RoadMeets[Kind] / RoadHours[Kind];
		const double Expected = Rules.Routes[Kind].EncounterPerHour / 100.0;
		AddInfo(FString::Printf(TEXT("%s: %.3f encounters per hour (rules %.3f) over %.0f hours"), SimWorldEnums::ToString(static_cast<ESimRouteKind>(Kind)), Rate, Expected, RoadHours[Kind]));
		TestTrue(*FString::Printf(TEXT("%s encounter rate near the rules"), SimWorldEnums::ToString(static_cast<ESimRouteKind>(Kind))),
			Rate > Expected * 0.5 && Rate < Expected * 1.6);
	}

	// Same seed, same trip.
	const auto Trip = [&](uint64 RngSeed)
	{
		FSimWorldKnowledge M = Full;
		FSimWorldClock C;
		FSimRng R(RngSeed, 302);
		int32 Far2 = World.Start;
		double Longest = 0.0;
		for (const FSimWorldZone& Zone : World.Zones)
		{
			const TArray<int32> P = SimWorld::FindPath(World, M, World.Start, Zone.Index);
			double Total = 0.0;
			for (int32 Step = 0; Step + 1 < P.Num(); ++Step)
			{
				Total += World.Routes[World.FindRoute(P[Step], P[Step + 1])].Hours;
			}
			if (Total > Longest)
			{
				Longest = Total;
				Far2 = Zone.Index;
			}
		}
		const FSimTravelResult R2 = SimWorld::Travel(Rules, World, M, C, World.Start, Far2, R);
		FString Log;
		for (const FSimTravelEvent& Event : R2.Events)
		{
			Log += FString::Printf(TEXT("%d/%d/%.2f/%d/%s;"), static_cast<int32>(Event.Kind), Event.Day, Event.Hour, Event.Route, *Event.Scenario.ToString());
		}
		return Log;
	};
	TestEqual(TEXT("travel deterministic"), Trip(4), Trip(4));

	// Stopping at fights and resuming covers the same ground as one go.
	{
		FSimWorldKnowledge M = Full;
		FSimWorldClock C;
		FSimRng R(17, 302);
		const int32 Last = World.Zones.Num() - 1;
		FSimTravelPlan Plan = SimWorld::PlanTravel(World, M, World.Start, World.Zones[Last].bSecret ? World.Zones[Last].Host : Last);
		double Total = 0.0;
		int32 Stops = 0;
		for (int32 Guard = 0; Guard < 200 && !Plan.IsDone(); ++Guard)
		{
			const FSimTravelResult Part = SimWorld::ContinueTravel(Rules, World, M, C, Plan, R, true);
			Total += Part.Hours;
			if (Part.bStoppedForFight)
			{
				Stops++;
				const ESimTravelEventKind LastKind = Part.Events.Last().Kind;
				TestTrue(TEXT("stops on a fight"), LastKind == ESimTravelEventKind::Hostile || LastKind == ESimTravelEventKind::CampAmbush);
			}
			else
			{
				TestTrue(TEXT("finished"), Part.bArrived);
			}
		}
		double Expected = 0.0;
		for (int32 Step = 0; Step + 1 < Plan.Path.Num(); ++Step)
		{
			Expected += World.Routes[World.FindRoute(Plan.Path[Step], Plan.Path[Step + 1])].Hours;
		}
		TestTrue(TEXT("plan done"), Plan.IsDone());
		TestEqual(TEXT("resumed trip covers the whole way"), Total, Expected, 1e-6);
		AddInfo(FString::Printf(TEXT("resumable trip: %.1f hours, %d fights stopped for"), Total, Stops));
	}

	// Rumors from friendly encounters put new zones on a fogged map.
	{
		FSimWorldRules Chatty = Rules;
		for (FSimRouteKindDef& Def : Chatty.Routes)
		{
			Def.EncounterPerHour = Def.EncounterPerHour > 0 ? 100 : 0;
			Def.HostilePercent = 0;
		}
		Chatty.RumorPercent = 100;
		FSimWorldKnowledge M = SimWorld::StartKnowledge(World);
		FSimWorldClock C;
		FSimRng R(3, 302);
		int32 KnownBefore = 0;
		for (const ESimZoneKnowledge K : M.Zones) { KnownBefore += K != ESimZoneKnowledge::Hidden ? 1 : 0; }
		const int32 To = World.Routes[World.RoutesOf(World.Start)[0]].Other(World.Start);
		const FSimTravelResult Result = SimWorld::Travel(Chatty, World, M, C, World.Start, World.Zones[To].bSecret ? World.Start : To, R);
		int32 Revealed = 0;
		for (const FSimTravelEvent& Event : Result.Events)
		{
			Revealed += Event.RevealedZone != INDEX_NONE ? 1 : 0;
			if (Event.RevealedZone != INDEX_NONE)
			{
				TestFalse(TEXT("rumors never reveal secrets"), World.Zones[Event.RevealedZone].bSecret);
			}
		}
		TestTrue(TEXT("rumors revealed zones"), Revealed > 0 || Result.Friendly == 0);
	}
	return true;
}

#endif
