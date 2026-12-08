#!/usr/bin/env python3
"""p44: -Mode=World, a preview of the world map (overworld thread, world map step 1, 2026-11-30). Idempotent.
  -Seed=1      campaign seed
  -Walk=6      the party makes this many trips from the start, each to a zone on its map it hasn't visited yet,
               searching each visited zone for hidden entrances (a stand-in d20+4 roll until areas exist)
Writes world_seed<seed>.md (zones, routes, travel log), world_seed<seed>_full.svg (the whole map) and
world_seed<seed>_party.svg (the party's map after the walk, last trip in gold) to Saved/SimRuns."""
import sys, os
p = os.path.join(sys.argv[1], 'Source/AdventuringHarness/Private/CombatSimCommandlet.cpp')
s = open(p, newline='').read(); crlf = '\r\n' in s; s = s.replace('\r\n', '\n')
if 'CombatSimRunWorld' in s:
    print('p44: already applied'); sys.exit(0)

def rep(old, new):
    global s
    if s.count(old) != 1:
        sys.exit('p44: anchor not found once: ' + old.strip()[:60])
    s = s.replace(old, new, 1)

rep('#include "SimUnit.h"\n', '#include "SimUnit.h"\n#include "SimWorld.h"\n')
rep('\tint32 CombatSimRunSweep(const FString& Params);\n}\n',
    '\tint32 CombatSimRunSweep(const FString& Params);\n\tint32 CombatSimRunWorld(const FString& Params);\n}\n')
rep('''	if (Mode.Equals(TEXT("Sweep"), ESearchCase::IgnoreCase))
	{
		return CombatSimRunSweep(Params);
	}
''', '''	if (Mode.Equals(TEXT("Sweep"), ESearchCase::IgnoreCase))
	{
		return CombatSimRunSweep(Params);
	}
	if (Mode.Equals(TEXT("World"), ESearchCase::IgnoreCase))
	{
		return CombatSimRunWorld(Params);
	}
''')
s = s.replace('Gauntlet, Site or Sweep)', 'Gauntlet, Site, Sweep or World)', 1)

s = s.rstrip('\n') + '''

// ---- p44: -Mode=World (world map step 1) ----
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

	/** World: generates the campaign's world map, walks a party around it and draws both maps (see p44). */
	int32 CombatSimRunWorld(const FString& Params)
	{
		int64 Seed = 1;
		FParse::Value(*Params, TEXT("Seed="), Seed);
		int32 Walk = 6;
		FParse::Value(*Params, TEXT("Walk="), Walk);

		const FString SimDataDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")));
		TArray<FString> Errors;
		FSimWorldRules Rules;
		FSimWorld World;
		if (FSimWorldRules::LoadFromDirectory(SimDataDir, Rules, Errors))
		{
			SimWorld::Generate(Rules, static_cast<uint64>(Seed), World, Errors);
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
		FString Log = FString::Printf(TEXT("\\n## The party's walk (%d trips from %s)\\n\\n"), Walk, *World.Zones[World.Start].Name);
		TArray<int32> LastPath;
		int32 Here = World.Start;
		const auto Search = [&](int32 Zone)
		{
			for (const int32 Secret : World.SecretsIn(Zone))
			{
				if (Map.IsKnown(Secret))
				{
					continue;
				}
				const int32 Roll = Rng.RangeInclusive(1, 20) + 4;
				const FSimWorldZone& Found = World.Zones[Secret];
				Log += FString::Printf(TEXT("- Searching %s: %d vs DC %d for the way %s: %s\\n"), *World.Zones[Zone].Name, Roll, Found.EntranceDC,
					*Found.Entrance.Text, Roll >= Found.EntranceDC ? *FString::Printf(TEXT("found %s"), *Found.Name) : TEXT("nothing"));
				if (Roll >= Found.EntranceDC)
				{
					SimWorld::Discover(World, Map, Secret);
				}
			}
		};
		Search(Here);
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
			Search(Here);
		}

		const FString Base = FString::Printf(TEXT("world_seed%lld"), Seed);
		const FString Text = FString::Printf(TEXT("# World map, seed %lld\\n\\n"), Seed) + SimWorld::Describe(World, &Map) + Log;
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
print('p44: applied')
