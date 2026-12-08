#!/usr/bin/env python3
"""p45: -Mode=World walks the party through each zone's area (world map step 2, 2026-11-30). Idempotent. Needs p44.
  -Seed=1 -Walk=6   as p44
  -Party=A          the walking party (A, B, C or ids joined with '+'), at level 1
Each arrival generates the zone's area (SimArea, SimData/areas.json) and explores it on foot: NPCs, events (checks with
utility cards; a failure can start a fight), wandering fights and searches for hidden ways, which put found secret zones
on the map. Fights are listed, not played. The report adds every zone's area and the walk's area logs."""
import sys, os
p = os.path.join(sys.argv[1], 'Source/AdventuringHarness/Private/CombatSimCommandlet.cpp')
s = open(p, newline='').read(); crlf = '\r\n' in s; s = s.replace('\r\n', '\n')
if 'SimArea::Explore' in s:
    print('p45: already applied'); sys.exit(0)
mark = '// ---- p44: -Mode=World (world map step 1) ----'
if mark not in s:
    sys.exit('p45: apply p44 first')
if '#include "SimArea.h"' not in s:
    s = s.replace('#include "SimCampaign.h"\n', '#include "SimArea.h"\n#include "SimCampaign.h"\n', 1)

s = s[:s.index(mark)] + '''// ---- p44: -Mode=World (world map step 1), p45: areas (step 2) ----
namespace
{
	const TCHAR* CombatSimTravelKind(ESimTravelEventKind Kind)
	{
		switch (Kind)
		{
		case ESimTravelEventKind::Depart: return TEXT("depart");
		case ESimTravelEventKind::Hostile: return TEXT("hostile");
		case ESimTravelEventKind::Friendly: return TEXT("friendly");
		case ESimTravelEventKind::Camp: return TEXT("camp");
		case ESimTravelEventKind::CampAmbush: return TEXT("camp ambush");
		case ESimTravelEventKind::Arrive: return TEXT("arrive");
		default: return TEXT("?");
		}
	}

	/** World: generates the campaign's world map and its zones' areas, walks a party around it and draws both maps (see p44, p45). */
	int32 CombatSimRunWorld(const FString& Params)
	{
		int64 Seed = 1;
		FParse::Value(*Params, TEXT("Seed="), Seed);
		int32 Walk = 6;
		FParse::Value(*Params, TEXT("Walk="), Walk);
		FString PartySpec = TEXT("A");
		FParse::Value(*Params, TEXT("Party="), PartySpec);

		FSimContent Content;
		if (!LoadProjectSimContent(Content))
		{
			return 1;
		}
		const FString SimDataDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")));
		TArray<FString> Errors;
		FSimUtilityContent Utility;
		FSimSiteTemplates Sites;
		FSimWorldRules Rules;
		FSimAreaRules AreaRules;
		FSimWorld World;
		FSimUtilityContent::LoadFromDirectory(SimDataDir, Utility, Errors);
		FSimSiteTemplates::LoadFromDirectory(SimDataDir, Sites, Errors);
		FSimWorldRules::LoadFromDirectory(SimDataDir, Rules, Errors);
		FSimAreaRules::LoadFromDirectory(SimDataDir, AreaRules, Errors);
		if (Errors.Num() == 0 && AreaRules.Validate(Rules, Content, Utility, Sites, Errors))
		{
			SimWorld::Generate(Rules, static_cast<uint64>(Seed), World, Errors);
		}
		TArray<FSimArea> Areas;
		for (int32 Zone = 0; Errors.Num() == 0 && Zone < World.Zones.Num(); ++Zone)
		{
			SimArea::Generate(AreaRules, Rules, World, Zone, Areas.AddDefaulted_GetRef(), Errors);
		}
		FSimPartyState Party;
		TArray<FSimHeroSheet> Sheets;
		FSimAreaExploreOptions Explore;
		if (Errors.Num() == 0 && SimCampaign::CreateParty(Content, CombatSimParseParty(PartySpec), 1, static_cast<uint64>(Seed), 0, Explore.Rules, Party, Errors))
		{
			SimChecks::GiveUtilityDecks(Content, Utility, Party, Explore.Rules);
			SimChecks::BuildSheets(Content, Utility, Party, 1, Sheets, Errors);
		}
		for (const FString& Error : Errors)
		{
			UE_LOG(LogAdventuringHarness, Error, TEXT("  %s"), *Error);
		}
		if (Errors.Num() > 0)
		{
			return 1;
		}

		FSimWorldKnowledge Map = SimWorld::StartKnowledge(World);
		FSimWorldClock Clock;
		FSimRng Rng(static_cast<uint64>(Seed), 302);
		FSimRng AreaRng(static_cast<uint64>(Seed), 404);
		FString Log = FString::Printf(TEXT("\\n## The party's walk (%d trips from %s, party %s)\\n\\n"), Walk, *World.Zones[World.Start].Name,
			*CombatSimPartyLabel(PartySpec));
		TArray<int32> LastPath;
		TArray<bool> Explored;
		Explored.Init(false, World.Zones.Num());
		int32 Here = World.Start;
		const auto ExploreHere = [&](int32 Zone)
		{
			if (Explored[Zone])
			{
				return;
			}
			Explored[Zone] = true;
			// A night in a settlement or at a camp between areas: the party walks each new area fresh.
			SimCampaign::Camp(Party, Explore.Rules);
			const FSimAreaVisit Visit = SimArea::Explore(AreaRules, World, Map, Areas[Zone], Utility, Sheets, Party, Explore, AreaRng);
			Log += FString::Printf(TEXT("\\n#### Exploring %s (%d NPCs met, events %d passed / %d failed, %d fights, %d rumors, %d hidden ways found)\\n\\n"),
				*World.Zones[Zone].Name, Visit.Npcs, Visit.EventsPassed, Visit.EventsFailed, Visit.Fights, Visit.Rumors, Visit.SecretsFound);
			Log += SimArea::DescribeVisit(Areas[Zone], World, Visit);
		};
		ExploreHere(Here);
		for (int32 Trip = 0; Trip < Walk; ++Trip)
		{
			TArray<int32> Targets;
			for (const FSimWorldZone& Zone : World.Zones)
			{
				if (Map.IsKnown(Zone.Index) && !Map.IsVisited(Zone.Index))
				{
					Targets.Add(Zone.Index);
				}
			}
			if (Targets.Num() == 0)
			{
				break;
			}
			const int32 To = Targets[Rng.RangeInclusive(0, Targets.Num() - 1)];
			FSimTravelPlan Plan = SimWorld::PlanTravel(World, Map, Here, To);
			LastPath = Plan.Path;
			const FSimTravelResult Result = SimWorld::ContinueTravel(Rules, World, Map, Clock, Plan, Rng, false);
			Log += FString::Printf(TEXT("\\n### Trip %d: %s to %s (%.1f hours, %d camps, %d hostile, %d friendly)\\n\\n"), Trip + 1,
				*World.Zones[Here].Name, *World.Zones[To].Name, Result.Hours, Result.Camps, Result.Hostile, Result.Friendly);
			for (const FSimTravelEvent& Event : Result.Events)
			{
				FString What;
				if (Event.Kind == ESimTravelEventKind::Hostile || Event.Kind == ESimTravelEventKind::CampAmbush)
				{
					What = Event.Scenario.ToString();
				}
				else if (Event.Kind == ESimTravelEventKind::Friendly)
				{
					What = Event.Text + (Event.RevealedZone != INDEX_NONE ? FString::Printf(TEXT(", who tell of %s"), *World.Zones[Event.RevealedZone].Name) : FString());
				}
				else if (Event.Kind == ESimTravelEventKind::Arrive)
				{
					What = World.Zones[Event.From].Name;
				}
				const FString Where = Event.Route != INDEX_NONE && Event.Kind != ESimTravelEventKind::Arrive
					? FString::Printf(TEXT(" (%.0f%% along the %s from %s)"), Event.Along * 100.0, SimWorldEnums::ToString(World.Routes[Event.Route].Kind), *World.Zones[Event.From].Name)
					: FString();
				Log += FString::Printf(TEXT("- Day %d, %02d:%02d %s: %s%s\\n"), Event.Day, FMath::FloorToInt(Event.Hour),
					FMath::FloorToInt((Event.Hour - FMath::FloorToInt(Event.Hour)) * 60.0), CombatSimTravelKind(Event.Kind), *What, *Where);
			}
			Here = To;
			ExploreHere(Here);
		}

		FString AreaText = TEXT("\\n## Areas\\n\\n");
		for (const FSimArea& Area : Areas)
		{
			AreaText += SimArea::Describe(Area, World) + TEXT("\\n");
		}
		const FString Base = FString::Printf(TEXT("world_seed%lld"), Seed);
		const FString Text = FString::Printf(TEXT("# World map, seed %lld\\n\\n"), Seed) + SimWorld::Describe(World, &Map) + Log + AreaText;
		const bool bSaved = CombatSimSave(Base + TEXT(".md"), Text)
			&& CombatSimSave(Base + TEXT("_full.svg"), SimWorld::ToSvg(World))
			&& CombatSimSave(Base + TEXT("_party.svg"), SimWorld::ToSvg(World, &Map, LastPath));
		return bSaved ? 0 : 1;
	}
}
'''
if crlf:
    s = s.replace('\n', '\r\n')
open(p, 'w', newline='').write(s)
print('p45: applied')
