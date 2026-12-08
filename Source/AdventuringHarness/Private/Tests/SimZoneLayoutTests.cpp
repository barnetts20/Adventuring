// Adventuring - automation tests for walkable zone layouts: blueprints, generation over many worlds, paths, NPC spots.

#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "SimArea.h"
#include "SimCampaign.h"
#include "SimChecks.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimSite.h"
#include "SimNpc.h"
#include "SimWorld.h"
#include "SimWorldCampaign.h"
#include "SimZoneLayout.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	struct FZoneTestData
	{
		FSimContent Content;
		FSimUtilityContent Utility;
		FSimSiteTemplates Sites;
		FSimWorldRules WorldRules;
		FSimAreaRules AreaRules;
		FSimBuildingRules Buildings;
		FSimNpcRules NpcRules;
		FSimCampaignRules PartyRules;
		FSimPartyState Party;
		TArray<FSimHeroSheet> Sheets;
	};

	bool ZoneTestLoad(FAutomationTestBase& Test, FZoneTestData& Out)
	{
		TArray<FString> Errors;
		const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
		FSimContentLoader::LoadFromDirectory(Dir, Out.Content, Errors);
		FSimUtilityContent::LoadFromDirectory(Dir, Out.Utility, Errors);
		FSimSiteTemplates::LoadFromDirectory(Dir, Out.Sites, Errors);
		FSimWorldRules::LoadFromDirectory(Dir, Out.WorldRules, Errors);
		FSimAreaRules::LoadFromDirectory(Dir, Out.AreaRules, Errors);
		FSimBuildingRules::LoadFromDirectory(Dir, Out.Buildings, Errors);
		FSimNpcRules::LoadFromDirectory(Dir, Out.NpcRules, Errors);
		if (Errors.Num() == 0)
		{
			Out.Buildings.Validate(Out.AreaRules, Errors);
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

	/** The area's NPCs as placement requests (key = location * 100 + slot), tagged with their role. */
	TArray<FSimZoneNpcRequest> ZoneTestRequests(const FSimArea& Area)
	{
		TArray<FSimZoneNpcRequest> Out;
		for (const FSimAreaLocation& Place : Area.Locations)
		{
			for (int32 Slot = 0; Slot < Place.Npcs.Num(); ++Slot)
			{
				FSimZoneNpcRequest Request;
				Request.Key = Place.Index * 100 + Slot;
				Request.Location = Place.Index;
				Request.Tags.Add(FName(*Place.Npcs[Slot].Role));
				Out.Add(Request);
			}
		}
		return Out;
	}

	/** Plays out travel and wins every fight until the party stands in an area again. */
	void ZoneTestSettle(FSimWorldCampaign& Campaign, FZoneTestData& Data)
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

	/** What a walk met on the way. */
	struct FZoneTestWalked
	{
		int32 Arrivals = 0;
		int32 Falls = 0;
		int32 Climbs = 0;
		int32 Found = 0;
	};

	/**
	 * Walks the party to Target's middle in straight legs (SimZoneLayout::FindWalk), taking links as they come and winning
	 * fights, planning again wherever it stopped short (a fight, a fall through a sinkhole it didn't know of). True if it
	 * got there.
	 */
	bool ZoneTestWalk(FAutomationTestBase& Test, FSimWorldCampaign& Campaign, FZoneTestData& Data, const FIntVector& Target, FZoneTestWalked& Walked,
		int32& OutEntry)
	{
		OutEntry = INDEX_NONE;
		for (int32 Plan = 0; Plan < 16; ++Plan)
		{
			const FSimZoneLayout* Layout = Campaign.CurrentLayout();
			if (!Layout)
			{
				return false;
			}
			const FSimPos Point = Layout->PointOf(Target);
			if (Campaign.PartyCell == Target && SimGeo::Distance(Campaign.PartyPos, Point) < 0.01)
			{
				return true;
			}
			TArray<FSimZoneWaypoint> Walk;
			if (!SimZoneLayout::FindWalk(*Layout, Campaign.PartyPos, Campaign.PartyCell.Z, Point, Target.Z, Walk))
			{
				return false;
			}
			bool bReplan = false;
			for (const FSimZoneWaypoint& Way : Walk)
			{
				const FSimWalkStep Step = Way.Link != INDEX_NONE ? Campaign.TakeLink(Way.Link) : Campaign.WalkTo(Way.Point);
				if (!Step.bMoved)
				{
					Test.AddError(FString::Printf(TEXT("leg from %s (cell %d,%d,%d) to %s (level %d) refused: %s"), *Campaign.PartyPos.ToString(),
						Campaign.PartyCell.X, Campaign.PartyCell.Y, Campaign.PartyCell.Z, *Way.Point.ToString(), Way.Level, *Step.Message));
					return false;
				}
				Walked.Arrivals += Step.bArrived ? 1 : 0;
				Walked.Falls += Step.bFell ? 1 : 0;
				Walked.Climbs += Step.Link != INDEX_NONE && !Step.bFell ? 1 : 0;
				Walked.Found += Step.Found;
				OutEntry = Step.Entry != INDEX_NONE ? Step.Entry : OutEntry;
				if (Step.bStop)
				{
					ZoneTestSettle(Campaign, Data);
				}
				if (Step.bFell || SimGeo::Distance(Campaign.PartyPos, Way.Point) > 0.01 || Campaign.PartyCell.Z != Way.Level)
				{
					bReplan = true;
					break;
				}
			}
			if (!bReplan)
			{
				return Campaign.PartyCell == Target;
			}
		}
		return false;
	}

	/**
	 * Gridless: walks the party in straight legs to Point on a level (SimZoneLayout::FindWalk), taking links as they come
	 * and winning fights, planning again after a fall. True if it got there. Counts the legs.
	 */
	bool ZoneTestWalkTo(FAutomationTestBase& Test, FSimWorldCampaign& Campaign, FZoneTestData& Data, const FSimPos& Point, int32 Level, int32& OutLegs)
	{
		for (int32 Plan = 0; Plan < 4; ++Plan)
		{
			const FSimZoneLayout* Layout = Campaign.CurrentLayout();
			TArray<FSimZoneWaypoint> Walk;
			if (!Layout || !SimZoneLayout::FindWalk(*Layout, Campaign.PartyPos, Campaign.PartyCell.Z, Point, Level, Walk))
			{
				return false;
			}
			bool bReplan = false;
			for (const FSimZoneWaypoint& Way : Walk)
			{
				const FSimWalkStep Step = Way.Link != INDEX_NONE ? Campaign.TakeLink(Way.Link) : Campaign.WalkTo(Way.Point);
				if (!Step.bMoved)
				{
					Test.AddError(FString::Printf(TEXT("leg from %s (level %d) to %s (level %d) refused: %s"), *Campaign.PartyPos.ToString(), Campaign.PartyCell.Z,
						*Way.Point.ToString(), Way.Level, *Step.Message));
					return false;
				}
				++OutLegs;
				if (Step.bStop)
				{
					ZoneTestSettle(Campaign, Data);
				}
				if (Step.bFell || SimGeo::Distance(Campaign.PartyPos, Way.Point) > 0.01 || Campaign.PartyCell.Z != Way.Level)
				{
					bReplan = true;
					break;
				}
			}
			if (!bReplan)
			{
				return Campaign.PartyCell.Z == Level && SimGeo::Distance(Campaign.PartyPos, Point) < 0.01;
			}
		}
		return false;
	}

	/** Takes the party to a zone over the map (wins its fights). True if it is in that zone's area. */
	bool ZoneTestTravel(FSimWorldCampaign& Campaign, FZoneTestData& Data, int32 ZoneIndex)
	{
		if (Campaign.Zone == ZoneIndex && Campaign.Phase == ESimCampaignPhase::InArea)
		{
			return true;
		}
		FString Message;
		if (Campaign.Phase == ESimCampaignPhase::InArea)
		{
			Campaign.LeaveArea(Message);
		}
		Campaign.RevealAll();
		if (!Campaign.SetOut(ZoneIndex, Message))
		{
			return false;
		}
		ZoneTestSettle(Campaign, Data);
		return Campaign.Zone == ZoneIndex && Campaign.Phase == ESimCampaignPhase::InArea;
	}

	/** Each step of a path is a step a walker can take, or a drop through a sinkhole. */
	bool ZoneTestPathSteps(const FSimZoneLayout& Layout, const TArray<FIntVector>& Path)
	{
		for (int32 Step = 1; Step < Path.Num(); ++Step)
		{
			const int32 Link = Layout.LinkAtCell(Path[Step - 1]);
			const bool bDrop = Link != INDEX_NONE && Layout.Links[Link].Kind == ESimZoneLinkKind::Sinkhole && Layout.Links[Link].B == Path[Step];
			if (!bDrop && !SimZoneLayout::CanStep(Layout, Path[Step - 1], Path[Step]))
			{
				return false;
			}
		}
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimZoneRulesTest, "Adventuring.Sim.Zone.Rules", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimZoneRulesTest::RunTest(const FString& Parameters)
{
	FZoneTestData Data;
	if (!ZoneTestLoad(*this, Data))
	{
		return false;
	}
	TestTrue(TEXT("props loaded"), Data.Buildings.Props.Num() >= 10);
	TestTrue(TEXT("every place has a blueprint"), Data.AreaRules.Locations.Num() > 0);

	// The inn: a front door on its bottom row, a roofed inside and an innkeeper's spot.
	const FSimBuildingTemplate* Inn = Data.Buildings.TemplateFor(FName(TEXT("inn")));
	if (TestNotNull(TEXT("inn blueprint"), Inn))
	{
		const FSimBlueprint& Print = Inn->Variants[0];
		TestEqual(TEXT("inn front on the bottom row"), Print.Front.Y, Print.Height - 1);
		TestTrue(TEXT("inn front is a door"), Print.At(Print.Front.X, Print.Front.Y).Cell == ESimZoneCell::Door);
		int32 Interior = 0;
		for (const FSimBlueprintCell& Cell : Print.Cells)
		{
			Interior += Cell.bInterior ? 1 : 0;
		}
		TestTrue(TEXT("inn has an inside"), Interior > 20);
		const TArray<FName>* Keeper = Inn->Spots.Find(1);
		TestTrue(TEXT("spot 1 is the innkeeper's"), Keeper && Keeper->Contains(FName(TEXT("innkeeper"))));
	}
	// An open lot has no inside; a smithy's yard is outside, its shop inside.
	const FSimBuildingTemplate* Clearing = Data.Buildings.TemplateFor(FName(TEXT("clearing")));
	if (TestNotNull(TEXT("clearing blueprint"), Clearing))
	{
		TestFalse(TEXT("clearing is open"), Clearing->Variants[0].Cells.ContainsByPredicate([](const FSimBlueprintCell& Cell) { return Cell.bInterior; }));
	}

	// Broken blueprints are reported.
	FSimBuildingRules Broken;
	TArray<FString> Errors;
	FSimBuildingRules::LoadFromString(TEXT("{ \"props\": { \"t\": { \"id\": \"table\" } }, \"templates\": [")
		TEXT("{ \"id\": \"ragged\", \"variants\": [[\"###\", \"#.\", \"#D#\"]] },")
		TEXT("{ \"id\": \"frontless\", \"variants\": [[\"###\", \"#.#\", \"###\"]] },")
		TEXT("{ \"id\": \"spotless\", \"variants\": [[\"###\", \"#1#\", \"#D#\"]] },")
		TEXT("{ \"id\": \"odd\", \"variants\": [[\"#Q#\", \"#D#\"]] } ], \"kinds\": [ { \"kind\": \"town\", \"style\": \"town\", \"size\": [8, 8] } ] }"),
		Broken, Errors);
	const auto Mentions = [&Errors](const TCHAR* Text) { return Errors.ContainsByPredicate([Text](const FString& Error) { return Error.Contains(Text); }); };
	TestTrue(TEXT("ragged row reported"), Mentions(TEXT("row 1 is 2 wide")));
	TestTrue(TEXT("missing front reported"), Mentions(TEXT("needs a front door")));
	TestTrue(TEXT("untagged spot reported"), Mentions(TEXT("spot 1 has no tags")));
	TestTrue(TEXT("unknown character reported"), Mentions(TEXT("unknown blueprint character 'Q'")));
	TestTrue(TEXT("bad style reported"), Mentions(TEXT("style is settlement or wilds")));
	TestTrue(TEXT("bad size reported"), Mentions(TEXT("16 to 512")));
	// Floors that don't fit together are reported.
	Errors.Reset();
	FSimBuildingRules::LoadFromString(TEXT("{ \"templates\": [")
		TEXT("{ \"id\": \"loft\", \"variants\": [{ \"rows\": [\"####\", \"#.^#\", \"##D#\"], \"floors\": { \"1\": [\"####\", \"#..#\", \"####\"] } }] },")
		TEXT("{ \"id\": \"pit\", \"variants\": [{ \"rows\": [\"####\", \"#.%#\", \"##D#\"], \"floors\": { \"-1\": [\"####\", \"####\", \"####\"] } }] },")
		TEXT("{ \"id\": \"short\", \"variants\": [{ \"rows\": [\"####\", \"#..#\", \"##D#\"], \"floors\": { \"1\": [\"####\"] } }] }")
		TEXT("], \"kinds\": [] }"), Broken, Errors);
	TestTrue(TEXT("stairs without a top reported"), Mentions(TEXT("need stairs down 'V' above them")));
	TestTrue(TEXT("trap door over nothing reported"), Mentions(TEXT("needs open floor below it")));
	TestTrue(TEXT("floor of the wrong size reported"), Mentions(TEXT("the ground is 4x3")));
	// The inn has rooms upstairs and a cellar, joined by stairs.
	if (Inn)
	{
		const FSimBlueprint& Print = Inn->Variants[0];
		TestEqual(TEXT("inn goes down to a cellar"), Print.LowestLevel(), -1);
		TestEqual(TEXT("inn goes up to rooms"), Print.HighestLevel(), 1);
		TestTrue(TEXT("inn stairs up"), Print.Cells.ContainsByPredicate([](const FSimBlueprintCell& Cell) { return Cell.Cell == ESimZoneCell::StairsUp && Cell.bLink; }));
	}
	TestTrue(TEXT("caves under the wilds"), Data.Buildings.FindKind(FName(TEXT("wilds"))) && Data.Buildings.FindKind(FName(TEXT("wilds")))->Under == FName(TEXT("caves")));
	// Sizes scale a kind: medium as written, huge four times across.
	if (const FSimLayoutKindDef* Town = Data.Buildings.FindKind(FName(TEXT("town"))))
	{
		TestEqual(TEXT("medium town as written"), Town->ForSize(ESimZoneSize::Medium).Width, Town->Width);
		TestEqual(TEXT("huge town four times across"), Town->ForSize(ESimZoneSize::Huge).Width, FMath::Min(512, Town->Width * 4));
		TestTrue(TEXT("vast at most 512"), Town->ForSize(ESimZoneSize::Vast).Width <= 512);
	}
	Errors.Reset();
	Broken.Validate(Data.AreaRules, Errors);
	TestTrue(TEXT("missing places reported"), Mentions(TEXT("no blueprint for place 'inn'")));
	TestTrue(TEXT("missing kinds reported"), Mentions(TEXT("no layout kind for 'wilds'")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimZoneGenerateTest, "Adventuring.Sim.Zone.Generate", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimZoneGenerateTest::RunTest(const FString& Parameters)
{
	FZoneTestData Data;
	if (!ZoneTestLoad(*this, Data))
	{
		return false;
	}
	int32 Layouts = 0;
	int32 Npcs = 0;
	int32 OnTaggedSpot = 0;
	int32 Keepers = 0;
	int32 KeepersBehindBar = 0;
	int32 Hidden = 0;
	int32 Sites = 0;
	int32 Failures = 0;
	int32 Grown = 0;
	TMap<FName, int32> KindCounts;
	// Per size class: layouts, how many needed a bigger map, seconds in all and the slowest, cells, levels below and above.
	struct FSizeStats
	{
		int32 Count = 0;
		int32 Grown = 0;
		double Seconds = 0.0;
		double Slowest = 0.0;
		int64 Cells = 0;
		int32 Links = 0;
		int32 Hidden = 0;
		TMap<FString, int32> GrownKinds;
	};
	FSizeStats SizeStats[static_cast<int32>(ESimZoneSize::Count)];
	int32 Below = 0;
	int32 Above = 0;
	// The first world with a vast city: it and its districts get previews too.
	uint64 CitySeed = 0;
	for (uint64 Seed = 1; Seed <= 30; ++Seed)
	{
		FSimWorld World;
		TArray<FString> Errors;
		if (!TestTrue(TEXT("world generates"), SimWorld::Generate(Data.WorldRules, Seed, World, Errors)))
		{
			continue;
		}
		for (const FSimWorldZone& Zone : World.Zones)
		{
			CitySeed = CitySeed == 0 && Zone.Kind == FName(TEXT("city")) && Zone.Size == ESimZoneSize::Vast ? Seed : CitySeed;
		}
		for (const FSimWorldZone& Zone : World.Zones)
		{
			FSimArea Area;
			if (!SimArea::Generate(Data.AreaRules, Data.WorldRules, World, Zone.Index, Area, Errors))
			{
				continue;
			}
			const FString Tag = FString::Printf(TEXT("seed %llu zone %d (%s)"), Seed, Zone.Index, *Zone.Kind.ToString());
			const TArray<FSimZoneNpcRequest> Requests = ZoneTestRequests(Area);
			FSimZoneLayout Layout;
			TArray<FString> LayoutErrors;
			const double Began = FPlatformTime::Seconds();
			const bool bMade = SimZoneLayout::Generate(Data.Buildings, World, Area, Requests, Layout, LayoutErrors);
			const double Took = FPlatformTime::Seconds() - Began;
			SimZoneLayout::Check(Layout, Area, LayoutErrors);
			if (!bMade || LayoutErrors.Num() > 0)
			{
				++Failures;
				if (Failures <= 6)
				{
					for (const FString& Error : LayoutErrors)
					{
						AddError(Tag + TEXT(": ") + Error);
					}
					FString Lots;
					for (const FSimZoneLot& Lot : Layout.Lots)
					{
						Lots += FString::Printf(TEXT("%s r%d v%d at %d,%d size %d,%d front %d,%d\n"), *Lot.Template.ToString(), Lot.Rotation, Lot.Variant, Lot.Min.X, Lot.Min.Y,
							Lot.Size.X, Lot.Size.Y, Lot.Front.X, Lot.Front.Y);
					}
					AddInfo(Tag + TEXT("\n") + SimZoneLayout::ToAscii(Layout) + Lots);
				}
				continue;
			}
			++Layouts;
			const FSimLayoutKindDef* KindDef = Data.Buildings.FindKind(Zone.Kind);
			const bool bGrown = KindDef && Layout.GroundWidth() > KindDef->ForSize(Zone.Size).Width;
			Grown += bGrown ? 1 : 0;
			FSizeStats& Stats = SizeStats[static_cast<int32>(Zone.Size)];
			++Stats.Count;
			Stats.Grown += bGrown ? 1 : 0;
			if (bGrown)
			{
				Stats.GrownKinds.FindOrAdd(Zone.Kind.ToString()) += 1;
			}
			Stats.Seconds += Took;
			Stats.Slowest = FMath::Max(Stats.Slowest, Took);
			Stats.Cells += Layout.Cells.Num();
			Stats.Links += Layout.Links.Num();
			Stats.Hidden += Layout.Links.FilterByPredicate([](const FSimZoneLink& Link) { return Link.bHidden; }).Num();
			Below += Layout.LowestLevel() < 0 ? 1 : 0;
			Above += Layout.HighestLevel() > 0 ? 1 : 0;
			KindCounts.FindOrAdd(Zone.Kind) += 1;

			// Every edge road leads to a zone this one has a route to; every hidden way to a secret zone hosted here.
			for (const FSimZoneEntry& Entry : Layout.Entries)
			{
				if (Entry.Route != INDEX_NONE)
				{
					const FSimWorldRoute& Route = World.Routes[Entry.Route];
					TestTrue(*(Tag + TEXT(": entry route touches the zone")), Route.A == Zone.Index || Route.B == Zone.Index);
				}
				if (Entry.bHidden)
				{
					++Hidden;
					TestTrue(*(Tag + TEXT(": hidden way leads to a secret zone")), World.Zones[Entry.To].bSecret && World.Zones[Entry.To].Host == Zone.Index);
					TestEqual(*(Tag + TEXT(": hidden way is in its place")), Layout.LocationAt(Entry.Cell), Entry.Location);
				}
			}
			const int32 EdgeEntries = Layout.Entries.FilterByPredicate([](const FSimZoneEntry& Entry) { return !Entry.bHidden; }).Num();
			int32 OpenRoutes = 0;
			for (const int32 RouteIndex : World.RoutesOf(Zone.Index))
			{
				const FSimWorldRoute& Route = World.Routes[RouteIndex];
				const FSimWorldZone& Other = World.Zones[Route.A == Zone.Index ? Route.B : Route.A];
				OpenRoutes += Other.bSecret && Other.Host == Zone.Index ? 0 : 1;
			}
			TestEqual(*(Tag + TEXT(": a road out for each open route")), EdgeEntries, FMath::Max(1, OpenRoutes));

			// NPCs: all placed, mostly at spots tagged for them; innkeepers behind their bar.
			TestEqual(*(Tag + TEXT(": every NPC placed")), Layout.Npcs.Num(), Requests.Num());
			TArray<int32> InnsWithKeepers;
			TArray<int32> InnsKeeperAtBar;
			for (const FSimZoneNpcPlacement& Placement : Layout.Npcs)
			{
				++Npcs;
				const FSimZoneNpcRequest* Request = Requests.FindByPredicate([&Placement](const FSimZoneNpcRequest& R) { return R.Key == Placement.Key; });
				const bool bTagged = Request && Placement.Spot != INDEX_NONE && Layout.Spots[Placement.Spot].Tags.Contains(Request->Tags[0]);
				OnTaggedSpot += bTagged ? 1 : 0;
				if (Request && Request->Tags[0] == FName(TEXT("innkeeper")))
				{
					InnsWithKeepers.AddUnique(Request->Location);
					if (bTagged)
					{
						InnsKeeperAtBar.AddUnique(Request->Location);
					}
				}
			}
			Keepers += InnsWithKeepers.Num();
			KeepersBehindBar += InnsKeeperAtBar.Num();
			// The site's way down is in the site's lot.
			const int32 Site = Area.SiteLocation();
			if (Site != INDEX_NONE)
			{
				++Sites;
				const int32 Lot = Layout.LotOf(Site);
				TestTrue(*(Tag + TEXT(": the way down is in the site")), Lot != INDEX_NONE && Layout.LocationAt(Layout.Lots[Lot].Stairs) == Site);
			}
			// A walk from the main entry to each place's front.
			const FSimZoneEntry* Main = Layout.Entries.FindByPredicate([](const FSimZoneEntry& Entry) { return Entry.bMain; });
			for (const FSimZoneLot& Lot : Layout.Lots)
			{
				if (Lot.Location <= 0 || Lot.Front.X == INDEX_NONE)
				{
					continue;
				}
				TArray<FIntVector> Path;
				if (!TestTrue(*(Tag + TEXT(": path to ") + Lot.Template.ToString()), Main && SimZoneLayout::FindPath(Layout, Main->Cell, Lot.Front, Path)))
				{
					continue;
				}
				TestTrue(*(Tag + TEXT(": path steps are walkable neighbours")), Path[0] == Main->Cell && Path.Last() == Lot.Front && ZoneTestPathSteps(Layout, Path));
			}
			// Deterministic.
			FSimZoneLayout Again;
			TArray<FString> AgainErrors;
			SimZoneLayout::Generate(Data.Buildings, World, Area, Requests, Again, AgainErrors);
			TestTrue(*(Tag + TEXT(": same layout again")), SimZoneLayout::ToAscii(Again) == SimZoneLayout::ToAscii(Layout));

			// Previews of the first world's zones in Saved/ZoneLayouts, and of the first vast city and its districts.
			const bool bCityPreview = Seed == CitySeed && (Zone.Kind == FName(TEXT("city")) || Zone.City != INDEX_NONE);
			if (Seed == 1 || bCityPreview)
			{
				TMap<int32, FString> Names;
				for (const FSimAreaLocation& Place : Area.Locations)
				{
					for (int32 Slot = 0; Slot < Place.Npcs.Num(); ++Slot)
					{
						Names.Add(Place.Index * 100 + Slot, FString::Printf(TEXT("%s (%s)"), *Place.Npcs[Slot].Name, *Place.Npcs[Slot].Role));
					}
				}
				const FString Base = FPaths::Combine(FPaths::ProjectSavedDir(), FString::Printf(TEXT("ZoneLayouts/%szone%02d_%s"), Seed == 1 ? TEXT("") : TEXT("city_"),
					Zone.Index, *Zone.Kind.ToString()));
				FFileHelper::SaveStringToFile(SimZoneLayout::ToSvg(Layout, Area, World, Names), *(Base + TEXT(".svg")));
				FFileHelper::SaveStringToFile(SimZoneLayout::ToAscii(Layout), *(Base + TEXT(".txt")));
				// Organic zones: how the plan lies on the ground (warped, walls as lines).
				FFileHelper::SaveStringToFile(SimZoneLayout::ToGroundSvg(Layout, Area, Layout.GroundWidth() > 160 ? 3 : 8, 0), *(Base + TEXT("_ground.svg")));
				for (const int32 Level : Layout.Levels)
				{
					if (Level != 0)
					{
						const FString LevelBase = Base + FString::Printf(TEXT("_level%+d"), Level);
						FFileHelper::SaveStringToFile(SimZoneLayout::ToSvg(Layout, Area, World, Names, 14, Level), *(LevelBase + TEXT(".svg")));
						FFileHelper::SaveStringToFile(SimZoneLayout::ToAscii(Layout, Level), *(LevelBase + TEXT(".txt")));
					}
				}
			}
		}
	}
	TestEqual(TEXT("no layout failed"), Failures, 0);
	TestTrue(TEXT("hidden ways laid out"), Hidden > 10);
	TestTrue(TEXT("sites laid out"), Sites > 10);
	TestTrue(TEXT("innkeepers met"), Keepers > 10);
	TestEqual(TEXT("an innkeeper behind every bar that has one"), KeepersBehindBar, Keepers);
	TestTrue(TEXT("most NPCs at spots tagged for them"), OnTaggedSpot * 10 >= Npcs * 6);
	FString Kinds;
	for (const TPair<FName, int32>& Pair : KindCounts)
	{
		Kinds += FString::Printf(TEXT(" %s %d"), *Pair.Key.ToString(), Pair.Value);
	}
	AddInfo(FString::Printf(TEXT("%d layouts (%s), %d NPCs, %d at spots tagged for their role, %d hidden ways, %d sites, %d needed a bigger map"), Layouts, *Kinds,
		Npcs, OnTaggedSpot, Hidden, Sites, Grown));
	for (int32 Size = 0; Size < static_cast<int32>(ESimZoneSize::Count); ++Size)
	{
		const FSizeStats& Stats = SizeStats[Size];
		FString GrownKinds;
		for (const TPair<FString, int32>& Pair : Stats.GrownKinds)
		{
			GrownKinds += FString::Printf(TEXT(" %s %d"), *Pair.Key, Pair.Value);
		}
		AddInfo(FString::Printf(TEXT("%s: %d layouts, %d grown (%s), %.1f ms each, slowest %.0f ms, %lld cells each, %.1f links (%.1f hidden) each"),
			SimWorldEnums::ToString(static_cast<ESimZoneSize>(Size)), Stats.Count, Stats.Grown, *GrownKinds, Stats.Count ? 1000.0 * Stats.Seconds / Stats.Count : 0.0,
			1000.0 * Stats.Slowest, Stats.Count ? Stats.Cells / Stats.Count : 0, Stats.Count ? double(Stats.Links) / Stats.Count : 0.0,
			Stats.Count ? double(Stats.Hidden) / Stats.Count : 0.0));
	}
	AddInfo(FString::Printf(TEXT("%d layouts have levels below ground, %d above"), Below, Above));
	TestTrue(TEXT("few layouts need a bigger map"), Grown * 20 <= Layouts);
	TestTrue(TEXT("some layouts go underground"), Below * 4 >= Layouts);
	TestTrue(TEXT("some layouts have upper floors"), Above * 10 >= Layouts);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimZoneCombatGridTest, "Adventuring.Sim.Zone.CombatGrid", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimZoneCombatGridTest::RunTest(const FString& Parameters)
{
	FZoneTestData Data;
	if (!ZoneTestLoad(*this, Data))
	{
		return false;
	}
	FSimWorld World;
	TArray<FString> Errors;
	SimWorld::Generate(Data.WorldRules, 3, World, Errors);
	const int32 Town = World.Zones.IndexOfByPredicate([](const FSimWorldZone& Zone) { return Zone.bSettlement; });
	FSimArea Area;
	if (!TestTrue(TEXT("a settlement"), Town != INDEX_NONE) || !TestTrue(TEXT("area"), SimArea::Generate(Data.AreaRules, Data.WorldRules, World, Town, Area, Errors)))
	{
		return false;
	}
	FSimZoneLayout Layout;
	TestTrue(TEXT("layout"), SimZoneLayout::Generate(Data.Buildings, World, Area, ZoneTestRequests(Area), Layout, Errors));
	const int32 InnLot = Layout.LotOf(Area.Find(FName(TEXT("inn"))));
	if (!TestTrue(TEXT("an inn"), InnLot != INDEX_NONE))
	{
		return false;
	}
	// A fight in the inn: its walls block, its tables are cover, its floor is open.
	const FSimZoneLot& Inn = Layout.Lots[InnLot];
	FSimGrid Grid;
	FIntPoint Origin;
	const FIntPoint Middle = Inn.Min + Inn.Size / 2;
	SimZoneLayout::ToCombatGrid(Layout, FIntVector(Middle.X, Middle.Y, 0), 8, 8, Grid, Origin);
	TestTrue(TEXT("field size: 9 to 17 cells of 1.5 m each way"), Grid.WidthMetres() >= SimGeo::Tiles(9) - SimGeo::Epsilon
		&& Grid.WidthMetres() <= SimGeo::Tiles(17) + SimGeo::Epsilon && Grid.HeightMetres() >= SimGeo::Tiles(9) - SimGeo::Epsilon
		&& Grid.HeightMetres() <= SimGeo::Tiles(17) + SimGeo::Epsilon);
	int32 Walls = 0;
	int32 Cover = 0;
	int32 Open = 0;
	bool bMatches = true;
	for (const FIntVector& Cell : Inn.Cells)
	{
		// Gridless and warped: the cell's middle where it lies on the ground, in the cut's own metres.
		const FSimPos CellMiddle = Layout.PointOf(Cell) - FSimPos(Origin.X * SimGeo::TileSize, Origin.Y * SimGeo::TileSize);
		if (Cell.Z != 0 || !Grid.IsInBounds(CellMiddle))
		{
			continue;
		}
		// What stands in a cell is a wall segment or a solid through its middle, not the tile.
		const int32 Prop = Layout.PropAt[Layout.ToIndex(Cell)];
		const int32 Block = Grid.BlockAt(CellMiddle, 0.3);
		const bool bWalk = Grid.IsCircleClear(CellMiddle, 0.3);
		Walls += Layout.At(Cell) == ESimZoneCell::Wall && Block == 2 ? 1 : 0;
		Cover += Prop != INDEX_NONE && Layout.Props[Prop].bCover && Block == 1 ? 1 : 0;
		Open += bWalk ? 1 : 0;
		bMatches = bMatches && (Layout.IsWalkable(Cell) == bWalk);
		bMatches = bMatches && (Prop == INDEX_NONE || !Layout.Props[Prop].bBlocks || Block == (Layout.Props[Prop].bCover ? 1 : 2));
	}
	TestTrue(TEXT("inn walls block"), Walls > 10);
	TestTrue(TEXT("inn tables and bar are cover"), Cover > 3);
	TestTrue(TEXT("inn floor is open"), Open > 10);
	TestTrue(TEXT("grid matches the layout"), bMatches);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimZoneWalkTest, "Adventuring.Sim.Zone.Walk", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimZoneWalkTest::RunTest(const FString& Parameters)
{
	FZoneTestData Data;
	if (!ZoneTestLoad(*this, Data))
	{
		return false;
	}
	int32 Places = 0;
	FZoneTestWalked Walked;
	int32 Talks = 0;
	int32 Roads = 0;
	for (uint64 Seed = 1; Seed <= 8; ++Seed)
	{
		const FString Tag = FString::Printf(TEXT("seed %llu"), Seed);
		FSimWorldCampaign Campaign;
		TArray<FString> Errors;
		if (!TestTrue(*(Tag + TEXT(": starts walkable")), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, Seed, Errors)))
		{
			continue;
		}
		Campaign.SetSenses(SimArea::Senses(Data.Utility, Data.Sheets, Data.Party));
		const FSimZoneLayout* Layout = Campaign.CurrentLayout();
		if (!TestNotNull(*(Tag + TEXT(": a layout")), Layout))
		{
			continue;
		}
		const FSimZoneEntry* Main = Layout->Entries.FindByPredicate([](const FSimZoneEntry& Entry) { return Entry.bMain; });
		TestTrue(*(Tag + TEXT(": starts on the main road in")), Main && Main->Cells.Contains(Campaign.PartyCell));
		TestFalse(*(Tag + TEXT(": a walk off the map is refused")), Campaign.WalkTo(FSimPos(-5.0, -5.0)).bMoved);

		// Walk to every place: walking in arrives there, and the time goes by the metres.
		for (const FSimZoneLot& Lot : Layout->Lots)
		{
			if (Lot.Location <= 0 || Lot.Front.X == INDEX_NONE)
			{
				continue;
			}
			++Places;
			const FSimWorldClock Before = Campaign.Clock;
			int32 Entry = INDEX_NONE;
			if (TestTrue(*(Tag + TEXT(": walks to ") + Lot.Template.ToString()), ZoneTestWalk(*this, Campaign, Data, Lot.Front, Walked, Entry)))
			{
				TestEqual(*(Tag + TEXT(": at the place walked into")), Campaign.Location, Lot.Location);
				const bool bTimePassed = Campaign.Clock.Day > Before.Day || Campaign.Clock.Hour > Before.Hour;
				TestTrue(*(Tag + TEXT(": walking takes time")), bTimePassed);
			}
		}
		// Walk up to each NPC: they're "here" within reach, and will talk unless hostile.
		for (int32 Index = 0; Index < Campaign.Npcs.Num(); ++Index)
		{
			if (Campaign.Npcs[Index].Zone != Campaign.Zone)
			{
				continue;
			}
			const FIntVector Cell = Campaign.NpcCell(Index);
			if (!TestTrue(*(Tag + TEXT(": NPC placed")), Layout->InBounds(Cell)))
			{
				continue;
			}
			TestEqual(*(Tag + TEXT(": NPC stands in their place")), Layout->LocationAt(Cell), Campaign.Npcs[Index].Location);
			if (Campaign.Npcs[Index].Role == TEXT("innkeeper"))
			{
				const FSimZoneNpcPlacement* Placement = Layout->FindNpc(Index);
				TestTrue(*(Tag + TEXT(": the innkeeper is behind the bar")), Placement && Placement->Spot != INDEX_NONE
					&& Layout->Spots[Placement->Spot].Tags.Contains(FName(TEXT("innkeeper"))));
			}
			int32 Entry = INDEX_NONE;
			if (!ZoneTestWalk(*this, Campaign, Data, Cell, Walked, Entry))
			{
				AddError(Tag + TEXT(": couldn't walk up to ") + Campaign.Npcs[Index].Name);
				continue;
			}
			TestTrue(*(Tag + TEXT(": NPC is here")), Campaign.NpcsHere().Contains(Index));
			FString Message;
			const bool bHostile = Campaign.Npcs[Index].Attitude <= -60;
			if (!bHostile)
			{
				Talks += Campaign.Talk(Index, Message) ? 1 : 0;
				Campaign.EndTalk();
			}
		}
		// Search mode doubles the time a walk takes (back to the main road, say).
		const double Normal = Main ? Campaign.PlannedWalkHours(Layout->PointOf(Main->Cell), Main->Cell.Z) : -1.0;
		FString Message;
		Campaign.SetSearchMode(true, Message);
		TestTrue(*(Tag + TEXT(": search mode walks at half speed")), Normal > 0.0
			&& FMath::Abs(Campaign.PlannedWalkHours(Layout->PointOf(Main->Cell), Main->Cell.Z) - 2.0 * Normal) < 1e-9);
		Campaign.SetSearchMode(false, Message);

		// Leave by another road: walking onto it offers it, leaving takes the party onto the map, and it arrives in the
		// next zone on the road from this one.
		const int32 From = Campaign.Zone;
		const int32 Road = Layout->Entries.IndexOfByPredicate([](const FSimZoneEntry& Entry) { return !Entry.bMain && !Entry.bHidden && Entry.To != INDEX_NONE; });
		if (Road == INDEX_NONE)
		{
			continue;
		}
		const FSimZoneEntry Way = Layout->Entries[Road];
		int32 Entry = INDEX_NONE;
		if (!TestTrue(*(Tag + TEXT(": walks to the road out")), ZoneTestWalk(*this, Campaign, Data, Way.Cell, Walked, Entry)))
		{
			continue;
		}
		TestEqual(*(Tag + TEXT(": stepping on the road offers it")), Entry, Road);
		TestTrue(*(Tag + TEXT(": leaves by it")), Campaign.LeaveBy(Road, Message));
		TestTrue(*(Tag + TEXT(": onto the map")), Campaign.Phase == ESimCampaignPhase::OnMap);
		Campaign.RevealAll();
		if (!TestTrue(*(Tag + TEXT(": sets out")), Campaign.SetOut(Way.To, Message)))
		{
			continue;
		}
		ZoneTestSettle(Campaign, Data);
		if (!TestEqual(*(Tag + TEXT(": arrives")), Campaign.Zone, Way.To))
		{
			continue;
		}
		++Roads;
		const FSimZoneLayout* Next = Campaign.CurrentLayout();
		const int32 Back = Next ? Next->EntryFor(Campaign.World.FindRoute(Way.To, From)) : INDEX_NONE;
		TestTrue(*(Tag + TEXT(": arrives on the road from where it came")), Back != INDEX_NONE && Next->Entries[Back].Cells.Contains(Campaign.PartyCell));
	}
	TestTrue(TEXT("places walked into"), Places > 20 && Walked.Arrivals >= Places);
	TestTrue(TEXT("talked to people"), Talks > 10);
	TestTrue(TEXT("left by the roads"), Roads >= 4);
	AddInfo(FString::Printf(TEXT("%d places walked to, %d arrivals, %d talks, %d roads taken, %d climbs, %d falls, %d hidden links noticed"), Places,
		Walked.Arrivals, Talks, Roads, Walked.Climbs, Walked.Falls, Walked.Found));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimZoneLevelsTest, "Adventuring.Sim.Zone.Levels", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimZoneLevelsTest::RunTest(const FString& Parameters)
{
	FZoneTestData Data;
	if (!ZoneTestLoad(*this, Data))
	{
		return false;
	}
	int32 Upstairs = 0;
	int32 Cellars = 0;
	int32 Climbs = 0;
	int32 Blocked = 0;
	int32 Opened = 0;
	int32 Falls = 0;
	int32 Noticed = 0;
	int32 Searched = 0;
	int32 Looked = 0;
	for (uint64 Seed = 1; Seed <= 6; ++Seed)
	{
		const FString Tag = FString::Printf(TEXT("seed %llu"), Seed);
		FSimWorldCampaign Campaign;
		TArray<FString> Errors;
		if (!TestTrue(*(Tag + TEXT(": starts")), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, Seed, Errors)))
		{
			continue;
		}
		Campaign.SetSenses(SimArea::Senses(Data.Utility, Data.Sheets, Data.Party));
		TestEqual(*(Tag + TEXT(": every zone baked")), Campaign.Layouts.Num(), Campaign.World.Zones.Num());

		// Up the stairs to the inn's rooms and down to its cellar, in the first settlement with an inn that has them.
		for (const FSimWorldZone& Zone : Campaign.World.Zones)
		{
			const FSimZoneLayout* Layout = Campaign.Layouts.Find(Zone.Index);
			const int32 Inn = Layout ? Layout->Lots.IndexOfByPredicate([](const FSimZoneLot& Lot) { return Lot.Template == FName(TEXT("inn")) && Lot.HighestLevel > 0; }) : INDEX_NONE;
			if (Inn == INDEX_NONE || !ZoneTestTravel(Campaign, Data, Zone.Index))
			{
				continue;
			}
			Layout = Campaign.CurrentLayout();
			const FSimZoneLot& Lot = Layout->Lots[Inn];
			for (const int32 Level : { 1, Lot.LowestLevel })
			{
				const FIntVector* Target = Lot.Cells.FindByPredicate([Layout, Level](const FIntVector& P)
				{
					return P.Z == Level && Layout->At(P) == ESimZoneCell::Floor && Layout->IsWalkable(P) && Layout->LinkAtCell(P) == INDEX_NONE;
				});
				if (Level == 0 || !Target)
				{
					continue;
				}
				FZoneTestWalked Walked;
				int32 Entry = INDEX_NONE;
				if (TestTrue(*(Tag + FString::Printf(TEXT(": walks to the inn's level %d"), Level)), ZoneTestWalk(*this, Campaign, Data, *Target, Walked, Entry)))
				{
					TestEqual(*(Tag + TEXT(": on that level")), Campaign.PartyCell.Z, Level);
					TestTrue(*(Tag + TEXT(": by the stairs")), Walked.Climbs > 0);
					TestEqual(*(Tag + TEXT(": still at the inn")), Layout->LocationAt(Campaign.PartyCell), Lot.Location);
					Climbs += Walked.Climbs;
					Upstairs += Level > 0 ? 1 : 0;
					Cellars += Level < 0 ? 1 : 0;
				}
			}
			break;
		}

		// A secret door: no way through until it's found, then a way.
		for (const TPair<int32, FSimZoneLayout>& Pair : Campaign.Layouts)
		{
			const int32 Door = Pair.Value.Links.IndexOfByPredicate([](const FSimZoneLink& Link) { return Link.Kind == ESimZoneLinkKind::SecretDoor; });
			if (Door == INDEX_NONE)
			{
				continue;
			}
			FSimZoneLayout Layout = Pair.Value;
			const FIntVector Cell = Layout.Links[Door].A;
			TestFalse(*(Tag + TEXT(": a secret door is a wall until found")), Layout.IsWalkable(Cell));
			const FSimZoneEntry* Main = Layout.Entries.FindByPredicate([](const FSimZoneEntry& Entry) { return Entry.bMain; });
			TArray<FIntVector> Path;
			Blocked += Main && !SimZoneLayout::FindPath(Layout, Main->Cell, Cell, Path) ? 1 : 0;
			Layout.Links[Door].bFound = true;
			Opened += Main && SimZoneLayout::FindPath(Layout, Main->Cell, Cell, Path) && Layout.IsWalkable(Cell) ? 1 : 0;
			break;
		}

		// A sinkhole in the wilds: step on it unawares and fall to the caves below, then climb back out by the way up.
		for (const FSimWorldZone& Zone : Campaign.World.Zones)
		{
			const FSimZoneLayout* Layout = Campaign.Layouts.Find(Zone.Index);
			const int32 Hole = Layout ? Layout->Links.IndexOfByPredicate([](const FSimZoneLink& Link) { return Link.Kind == ESimZoneLinkKind::Sinkhole && Link.A.Z == 0; })
				: INDEX_NONE;
			if (Hole == INDEX_NONE || Zone.bSecret || !ZoneTestTravel(Campaign, Data, Zone.Index))
			{
				continue;
			}
			Layout = Campaign.CurrentLayout();
			const FSimZoneLink Link = Layout->Links[Hole];
			// To a cell beside it, then onto it.
			FIntVector Beside = FIntVector::NoneValue;
			for (int32 DY = -1; DY <= 1 && Beside.X == INDEX_NONE; ++DY)
			{
				for (int32 DX = -1; DX <= 1 && Beside.X == INDEX_NONE; ++DX)
				{
					const FIntVector P(Link.A.X + DX, Link.A.Y + DY, 0);
					Beside = (DX != 0 || DY != 0) && SimZoneLayout::CanStep(*Layout, P, Link.A) && Layout->IsWalkable(P) ? P : Beside;
				}
			}
			FZoneTestWalked Walked;
			int32 Entry = INDEX_NONE;
			if (Beside.X == INDEX_NONE || !ZoneTestWalk(*this, Campaign, Data, Beside, Walked, Entry))
			{
				AddError(Tag + TEXT(": couldn't walk beside the sinkhole"));
				break;
			}
			if (Campaign.CurrentLayout()->Links[Hole].bFound)
			{
				// Noticed on the way: climbing down on purpose works too.
				++Noticed;
			}
			const FSimWalkStep Step = Campaign.WalkTo(Campaign.CurrentLayout()->PointOf(Link.A));
			TestTrue(*(Tag + TEXT(": steps onto the sinkhole")), Step.bMoved);
			TestEqual(*(Tag + TEXT(": ends up below")), Campaign.PartyCell, Link.B);
			TestTrue(*(Tag + TEXT(": the sinkhole is known now")), Campaign.IsLinkFound(Hole));
			Falls += Step.bFell ? 1 : 0;
			const FSimZoneEntry* Main = Campaign.CurrentLayout()->Entries.FindByPredicate([](const FSimZoneEntry& Each) { return Each.bMain; });
			TestTrue(*(Tag + TEXT(": a way back up and out")), Main && ZoneTestWalk(*this, Campaign, Data, Main->Cell, Walked, Entry));
			break;
		}

		// Search mode: walking up to hidden trap doors and secret doors with a careful look finds some.
		FString Message;
		for (const FSimWorldZone& Zone : Campaign.World.Zones)
		{
			const FSimZoneLayout* Layout = Campaign.Layouts.Find(Zone.Index);
			const bool bHasHidden = Layout && Layout->Links.ContainsByPredicate([](const FSimZoneLink& Link)
			{
				return Link.bHidden && !Link.bFound && Link.Kind != ESimZoneLinkKind::Sinkhole;
			});
			if (!bHasHidden || Zone.bSecret || !ZoneTestTravel(Campaign, Data, Zone.Index))
			{
				continue;
			}
			Campaign.SetSearchMode(true, Message);
			Layout = Campaign.CurrentLayout();
			for (int32 LinkIndex = 0; LinkIndex < Layout->Links.Num(); ++LinkIndex)
			{
				const FSimZoneLink Link = Layout->Links[LinkIndex];
				if (!Link.bHidden || Link.bFound || Link.Kind == ESimZoneLinkKind::Sinkhole)
				{
					continue;
				}
				// The nearest cell the party can stand on, within reach of it.
				const FIntVector Near = SimZoneLayout::NearestWalkable(*Layout, Link.A);
				FZoneTestWalked Walked;
				int32 Entry = INDEX_NONE;
				if (ZoneTestWalk(*this, Campaign, Data, Near, Walked, Entry))
				{
					++Looked;
					Searched += Campaign.IsLinkFound(LinkIndex) ? 1 : 0;
				}
			}
			break;
		}
		Campaign.SetSearchMode(false, Message);
	}
	TestTrue(TEXT("climbed to inn rooms"), Upstairs >= 3);
	TestTrue(TEXT("went down to cellars"), Cellars >= 2);
	TestTrue(TEXT("secret doors block until found"), Blocked >= 2 && Opened == Blocked);
	TestTrue(TEXT("fell through sinkholes"), Falls + Noticed >= 2);
	TestTrue(TEXT("searching finds hidden links"), Looked >= 4 && Searched * 3 >= Looked);
	AddInfo(FString::Printf(TEXT("%d inn rooms and %d cellars reached (%d climbs), %d secret doors opened, %d falls, %d sinkholes noticed first, %d of %d hidden links found searching"),
		Upstairs, Cellars, Climbs, Opened, Falls, Noticed, Searched, Looked));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimZoneTransitionTest, "Adventuring.Sim.Zone.Transition", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimZoneTransitionTest::RunTest(const FString& Parameters)
{
	FZoneTestData Data;
	if (!ZoneTestLoad(*this, Data))
	{
		return false;
	}
	int32 Through = 0;
	int32 Back = 0;
	for (uint64 Seed = 1; Seed <= 8; ++Seed)
	{
		const FString Tag = FString::Printf(TEXT("seed %llu"), Seed);
		FSimWorldCampaign Campaign;
		TArray<FString> Errors;
		if (!TestTrue(*(Tag + TEXT(": starts")), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, Seed, Errors)))
		{
			continue;
		}
		Campaign.SetSenses(SimArea::Senses(Data.Utility, Data.Sheets, Data.Party));
		// A host zone and its hidden way.
		const FSimWorldZone* Secret = Campaign.World.Zones.FindByPredicate([](const FSimWorldZone& Zone) { return Zone.bSecret; });
		if (!Secret || !ZoneTestTravel(Campaign, Data, Secret->Host))
		{
			continue;
		}
		const int32 SecretZone = Secret->Index;
		const int32 Host = Secret->Host;
		const FSimZoneLayout* Layout = Campaign.CurrentLayout();
		const int32 Way = Layout->Entries.IndexOfByPredicate([SecretZone](const FSimZoneEntry& Entry) { return Entry.bHidden && Entry.To == SecretZone; });
		if (!TestTrue(*(Tag + TEXT(": the hidden way is laid out")), Way != INDEX_NONE))
		{
			continue;
		}
		const FSimZoneEntry Hidden = Layout->Entries[Way];
		TestTrue(*(Tag + TEXT(": a hidden way is a transition")), Hidden.bTransition);
		FString Message;
		SimWorld::Discover(Campaign.World, Campaign.Knowledge, SecretZone);
		FZoneTestWalked Walked;
		int32 Entry = INDEX_NONE;
		if (!TestTrue(*(Tag + TEXT(": walks to the hidden way")), ZoneTestWalk(*this, Campaign, Data, Hidden.Cell, Walked, Entry)))
		{
			continue;
		}
		TestEqual(*(Tag + TEXT(": stepping on it offers it")), Entry, Way);
		// Straight through: no world map, into the secret zone at its way back.
		if (!TestTrue(*(Tag + TEXT(": goes through")), Campaign.LeaveBy(Way, Message)))
		{
			continue;
		}
		TestTrue(*(Tag + TEXT(": in the hidden zone's area")), Campaign.Phase == ESimCampaignPhase::InArea && Campaign.Zone == SecretZone);
		const FSimZoneLayout* Inside = Campaign.CurrentLayout();
		const int32 WayBack = Inside ? Inside->EntryFor(Campaign.World.FindRoute(SecretZone, Host)) : INDEX_NONE;
		if (!TestTrue(*(Tag + TEXT(": at the way back")), WayBack != INDEX_NONE && Inside->Entries[WayBack].Cells.Contains(Campaign.PartyCell)))
		{
			continue;
		}
		TestTrue(*(Tag + TEXT(": the way back is a transition")), Inside->Entries[WayBack].bTransition);
		++Through;
		// And back, to the same hidden way in the host.
		if (TestTrue(*(Tag + TEXT(": goes back through")), Campaign.LeaveBy(WayBack, Message)))
		{
			TestEqual(*(Tag + TEXT(": back in the host")), Campaign.Zone, Host);
			TestEqual(*(Tag + TEXT(": at the hidden way")), Campaign.PartyCell, Hidden.Cell);
			Back += Campaign.Zone == Host && Campaign.PartyCell == Hidden.Cell ? 1 : 0;
		}
	}
	// A city's districts: through the city's gate into a district, no journey on the map, and back.
	int32 Gates = 0;
	double Baked = 0.0;
	for (uint64 Seed = 1; Seed <= 30 && Gates < 3; ++Seed)
	{
		const FString Tag = FString::Printf(TEXT("seed %llu"), Seed);
		FSimWorld Probe;
		TArray<FString> Errors;
		SimWorld::Generate(Data.WorldRules, Seed, Probe, Errors);
		const FSimWorldZone* District = Probe.Zones.FindByPredicate([](const FSimWorldZone& Zone) { return Zone.City != INDEX_NONE && Zone.City != Zone.Index; });
		if (!District)
		{
			continue;
		}
		const int32 CityIndex = District->City;
		const int32 DistrictIndex = District->Index;
		FSimWorldCampaign Campaign;
		if (!TestTrue(*(Tag + TEXT(": starts")), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, Seed, Errors))
			|| !TestTrue(*(Tag + TEXT(": travels to the city")), ZoneTestTravel(Campaign, Data, CityIndex)))
		{
			continue;
		}
		const int32 Route = Campaign.World.FindRoute(CityIndex, DistrictIndex);
		TestTrue(*(Tag + TEXT(": a gate route")), Campaign.World.Routes.IsValidIndex(Route) && Campaign.World.Routes[Route].Kind == ESimRouteKind::Gate);
		const FSimZoneLayout* Layout = Campaign.CurrentLayout();
		const int32 Gate = Layout ? Layout->EntryFor(Route) : INDEX_NONE;
		if (!TestTrue(*(Tag + TEXT(": the gate is laid out as a walk-through")), Gate != INDEX_NONE && Layout->Entries[Gate].bTransition))
		{
			continue;
		}
		const FIntVector GateCell = Layout->Entries[Gate].Cell;
		FZoneTestWalked Walked;
		int32 Entry = INDEX_NONE;
		FString Message;
		if (!TestTrue(*(Tag + TEXT(": walks to the gate")), ZoneTestWalk(*this, Campaign, Data, GateCell, Walked, Entry))
			|| !TestTrue(*(Tag + TEXT(": through the gate")), Campaign.LeaveBy(Gate, Message)))
		{
			continue;
		}
		TestTrue(*(Tag + TEXT(": in the district")), Campaign.Phase == ESimCampaignPhase::InArea && Campaign.Zone == DistrictIndex);
		const FSimZoneLayout* Inside = Campaign.CurrentLayout();
		const int32 OtherGate = Inside ? Inside->EntryFor(Route) : INDEX_NONE;
		Baked = FMath::Max(Baked, Campaign.BakeSeconds);
		if (TestTrue(*(Tag + TEXT(": at the district's gate")), OtherGate != INDEX_NONE && Inside->Entries[OtherGate].Cells.Contains(Campaign.PartyCell))
			&& TestTrue(*(Tag + TEXT(": back through")), Campaign.LeaveBy(OtherGate, Message)))
		{
			TestEqual(*(Tag + TEXT(": back in the city")), Campaign.Zone, CityIndex);
			TestTrue(*(Tag + TEXT(": at the city's gate")), Layout->Entries[Gate].Cells.Contains(Campaign.PartyCell));
			++Gates;
		}
	}
	TestTrue(TEXT("went through hidden ways"), Through >= 4 && Back == Through);
	TestTrue(TEXT("walked between a city and its districts"), Gates >= 2);
	AddInfo(FString::Printf(TEXT("%d hidden ways walked through and back, %d city gates; baking a world with a city took up to %.1f s"), Through, Gates, Baked));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimZoneGridlessTest, "Adventuring.Sim.Zone.Gridless", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimZoneGridlessTest::RunTest(const FString& Parameters)
{
	// Sam, 2026-12-01: the zone map moves off the grid with the fights. Walls are thin segments, the party stands in metres
	// and walks straight legs; the cells stay as the plan.
	FZoneTestData Data;
	if (!ZoneTestLoad(*this, Data))
	{
		return false;
	}
	int32 Places = 0;
	int32 Legs = 0;
	int32 Cells = 0;
	int32 Besides = 0;
	int32 Returns = 0;
	for (uint64 Seed = 1; Seed <= 4; ++Seed)
	{
		const FString Tag = FString::Printf(TEXT("seed %llu"), Seed);
		FSimWorldCampaign Campaign;
		TArray<FString> Errors;
		if (!TestTrue(*(Tag + TEXT(": starts walkable")), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, Seed, Errors)))
		{
			continue;
		}
		Campaign.SetSenses(SimArea::Senses(Data.Utility, Data.Sheets, Data.Party));
		const FSimZoneLayout* Layout = Campaign.CurrentLayout();
		if (!TestNotNull(*(Tag + TEXT(": a layout")), Layout))
		{
			continue;
		}
		const FSimGrid* Ground = Layout->GroundOf(0);
		if (!TestNotNull(*(Tag + TEXT(": the surface has ground")), Ground))
		{
			continue;
		}
		TestEqual(*(Tag + TEXT(": the ground is 1.5 m a cell")), Ground->WidthMetres(), SimGeo::Tiles(Layout->GroundWidth()), SimGeo::Epsilon);
		TestTrue(*(Tag + TEXT(": walls are thin segments")), Ground->Walls.Num() > 0 && Ground->Walls[0].Thickness < 0.5);
		TestTrue(*(Tag + TEXT(": the party stands in the middle of its cell")), Campaign.PartyPos.IsSet()
			&& SimGeo::Distance(Campaign.PartyPos, Layout->PointOf(Campaign.PartyCell)) < 0.01);
		TestTrue(*(Tag + TEXT(": and can stand there")), SimZoneLayout::CanStand(*Layout, Campaign.PartyCell.Z, Campaign.PartyPos));

		// Every wall cell has its wall: a walker can't stand on a wall cell's middle, but can in a door's.
		int32 WallsChecked = 0;
		for (int32 Y = 0; Y < Layout->Height && WallsChecked < 200; ++Y)
		{
			for (int32 X = 0; X < Layout->Width && WallsChecked < 200; ++X)
			{
				const FIntVector P(X, Y, 0);
				if (Layout->At(P) == ESimZoneCell::Wall)
				{
					++WallsChecked;
					TestFalse(*(Tag + TEXT(": no standing in a wall")), SimZoneLayout::CanStand(*Layout, 0, Layout->PointOf(P)));
				}
				else if (Layout->At(P) == ESimZoneCell::Door && Layout->PropAt[Layout->ToIndex(P)] == INDEX_NONE)
				{
					TestTrue(*(Tag + TEXT(": room in a doorway")), SimZoneLayout::CanStand(*Layout, 0, Layout->PointOf(P)));
				}
			}
		}

		// Walk to every place's front in straight legs: far fewer legs than cells, and walking in arrives there.
		for (const FSimZoneLot& Lot : Layout->Lots)
		{
			if (Lot.Location <= 0 || Lot.Front.X == INDEX_NONE)
			{
				continue;
			}
			TArray<FIntVector> CellPath;
			if (SimZoneLayout::FindPath(*Layout, Campaign.PartyCell, Lot.Front, CellPath))
			{
				Cells += CellPath.Num() - 1;
			}
			const FSimWorldClock Before = Campaign.Clock;
			if (TestTrue(*(Tag + TEXT(": walks to ") + Lot.Template.ToString()), ZoneTestWalkTo(*this, Campaign, Data, Layout->PointOf(Lot.Front), Lot.Front.Z, Legs)))
			{
				++Places;
				TestEqual(*(Tag + TEXT(": at the place walked into")), Campaign.Location, Lot.Location);
				TestTrue(*(Tag + TEXT(": walking takes time")), Campaign.Clock.Day > Before.Day || Campaign.Clock.Hour > Before.Hour);
			}
		}

		// Off the cell middles: a point a little way into a cell is a fine place to walk to and stand (on the main road out).
		const FSimZoneEntry* Main = Layout->Entries.FindByPredicate([](const FSimZoneEntry& Entry) { return Entry.bMain; });
		if (Main)
		{
			int32 BackLegs = 0;
			ZoneTestWalkTo(*this, Campaign, Data, Layout->PointOf(Main->Cell), Main->Cell.Z, BackLegs);
		}
		const FSimPos Off = Campaign.PartyPos + FSimPos(0.3, -0.2);
		if (SimZoneLayout::CanWalk(*Layout, Campaign.PartyCell.Z, Campaign.PartyPos, Off))
		{
			TestTrue(*(Tag + TEXT(": steps a little way off the middle")), Campaign.WalkTo(Off).bMoved && SimGeo::Distance(Campaign.PartyPos, Off) < 0.01);
			// Out onto the map from there (still on the road out) and back in: the very spot, not the cell's middle.
			FString Message;
			if (Layout->EntryAt(Campaign.PartyCell) != INDEX_NONE && Campaign.LeaveArea(Message))
			{
				++Returns;
				TestTrue(*(Tag + TEXT(": back into the area")), Campaign.ReturnToArea(Message));
				TestTrue(*(Tag + TEXT(": back where it stood")), SimGeo::Distance(Campaign.PartyPos, Off) < 0.01);
			}
		}
		// Through a wall: refused.
		bool bTriedWall = false;
		for (const FSimWall& Wall : Ground->Walls)
		{
			const FSimPos Mid = (Wall.A + Wall.B) * 0.5;
			if (!Wall.bLow && SimGeo::Distance(Mid, Campaign.PartyPos) < 12.0)
			{
				bTriedWall = true;
				TestFalse(*(Tag + TEXT(": can't walk into a wall")), Campaign.WalkTo(Mid).bMoved);
				// A click on the wall: the nearest spot beside it to stand, off the grid (not a cell's middle).
				const FSimPos Beside = SimZoneLayout::NearestStand(*Layout, Campaign.PartyCell.Z, Mid);
				if (TestTrue(*(Tag + TEXT(": room to stand beside a wall")), Beside.IsSet()))
				{
					TestTrue(*(Tag + TEXT(": and standing there")), SimZoneLayout::CanStand(*Layout, Campaign.PartyCell.Z, Beside));
					TestTrue(*(Tag + TEXT(": just beside it")), SimGeo::Distance(Beside, Mid) < SimZoneLayout::WalkerRadius + 0.25);
					++Besides;
				}
				break;
			}
		}
		TestTrue(*(Tag + TEXT(": a wall nearby to try")), bTriedWall || Ground->Walls.Num() > 0);
	}
	TestTrue(FString::Printf(TEXT("Walked to places (%d)"), Places), Places >= 8);
	TestTrue(FString::Printf(TEXT("Straight legs (%d) are far fewer than cells (%d)"), Legs, Cells), Legs * 3 < Cells);
	TestTrue(FString::Printf(TEXT("Stood beside walls (%d)"), Besides), Besides >= 2);
	TestTrue(FString::Printf(TEXT("Came back to the very spot (%d)"), Returns), Returns >= 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimZoneOrganicTest, "Adventuring.Sim.Zone.Organic", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimZoneOrganicTest::RunTest(const FString& Parameters)
{
	// Sam, 2026-12-01: "full organic rewrite". The wilds' square plan is bent onto the ground (lots with room turned stiff);
	// a settlement's buildings are pieces laid down turned along their streets. Going back from the ground to the plan lands
	// on the same cell.
	FZoneTestData Data;
	if (!ZoneTestLoad(*this, Data))
	{
		return false;
	}
	int32 Bent = 0;
	int32 Framed = 0;
	int32 StiffChecked = 0;
	int32 Turned = 0;
	double LowPiece = 10.0;
	double HighPiece = -10.0;
	double WidestTurn = 0.0;
	for (uint64 Seed = 1; Seed <= 3; ++Seed)
	{
		const FString Tag = FString::Printf(TEXT("seed %llu"), Seed);
		FSimWorldCampaign Campaign;
		TArray<FString> Errors;
		if (!TestTrue(*(Tag + TEXT(": starts")), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, Seed, Errors)))
		{
			continue;
		}
		for (const TPair<int32, FSimZoneLayout>& Pair : Campaign.Layouts)
		{
			const FSimZoneLayout& Layout = Pair.Value;
			if (Layout.Warp.IsIdentity())
			{
				continue;
			}
			++Bent;
			Framed += Layout.Warp.Frames.Num();
			// There and back: every cell's middle (a sample of them) comes back to its own cell, to a millimetre. (Not the
			// atlas's empty cells between the pieces, nor ground under a building, which is the building's there.)
			double Low = 10.0;
			double High = -10.0;
			bool bRoundTrip = true;
			for (int32 Y = 0; Y < Layout.Height; Y += 3)
			{
				for (int32 X = 0; X < Layout.Width; X += 3)
				{
					const FIntVector Cell(X, Y, 0);
					const ESimZoneCell Kind = Layout.At(Cell);
					if (Kind == ESimZoneCell::Void || Kind == ESimZoneCell::Covered)
					{
						continue;
					}
					const FSimPos Plan = SimZoneLayout::PlanCentre(Cell);
					const FSimPos World = Layout.PointOf(Cell);
					bRoundTrip = bRoundTrip && Layout.CellOf(World, 0) == Cell && SimGeo::Distance(Layout.PlanOf(World, 0), Plan) < 0.001;
					const double Turn = Layout.AngleOf(Cell);
					Low = FMath::Min(Low, Turn);
					High = FMath::Max(High, Turn);
					// Never folded, never squashed flat.
					if (!Layout.IsAtlas(Cell))
					{
						const double Stretch = Layout.Warp.StretchAt(Plan);
						bRoundTrip = bRoundTrip && Stretch > 0.4 && Stretch < 2.0;
					}
				}
			}
			TestTrue(*(Tag + FString::Printf(TEXT(": zone %d goes there and back"), Pair.Key)), bRoundTrip);
			WidestTurn = FMath::Max(WidestTurn, High - Low);
			// The edge stays put (the ways in are where the map says).
			const FSimPos Corner = Layout.Warp.ToWorld(FSimPos(0.0, 0.0));
			TestTrue(*(Tag + TEXT(": the map's edge stays put")), SimGeo::Distance(Corner, FSimPos(0.0, 0.0)) < 0.01);
			// A framed lot is stiff: its cells keep their distances apart.
			for (const FSimZoneFrame& Frame : Layout.Warp.Frames)
			{
				const FSimZoneLot& Lot = Layout.Lots[Frame.Lot];
				const FIntVector A(Lot.Min.X, Lot.Min.Y, 0);
				const FIntVector B(Lot.Min.X + Lot.Size.X - 1, Lot.Min.Y + Lot.Size.Y - 1, 0);
				const double Plan = SimGeo::Distance(SimZoneLayout::PlanCentre(A), SimZoneLayout::PlanCentre(B));
				TestTrue(*(Tag + TEXT(": a framed lot is stiff")), FMath::Abs(SimGeo::Distance(Layout.PointOf(A), Layout.PointOf(B)) - Plan) < 0.01);
				++StiffChecked;
			}
			// So is a turned building, and it stands where its piece says.
			for (const FSimZonePiece& Piece : Layout.Warp.Pieces)
			{
				const FIntVector A(Piece.Min.X, Piece.Min.Y, 0);
				const FIntVector B(Piece.Min.X + Piece.Size.X - 1, Piece.Min.Y + Piece.Size.Y - 1, 0);
				const double Plan = SimGeo::Distance(SimZoneLayout::PlanCentre(A), SimZoneLayout::PlanCentre(B));
				const FSimPos Middle = (Layout.PointOf(A) + Layout.PointOf(B)) * 0.5;
				TestTrue(*(Tag + TEXT(": a turned building is stiff")), FMath::Abs(SimGeo::Distance(Layout.PointOf(A), Layout.PointOf(B)) - Plan) < 0.01
					&& SimGeo::Distance(Middle, Piece.WorldCentre) < 0.01);
				++Turned;
				LowPiece = FMath::Min(LowPiece, Piece.Angle);
				HighPiece = FMath::Max(HighPiece, Piece.Angle);
			}
		}
	}
	TestTrue(FString::Printf(TEXT("Zones bent (%d)"), Bent), Bent > 20);
	TestTrue(FString::Printf(TEXT("Lots laid down stiff and turned (%d)"), Framed), Framed > 5 && StiffChecked == Framed);
	TestTrue(FString::Printf(TEXT("Buildings turned along their streets (%d)"), Turned), Turned > 200);
	TestTrue(FString::Printf(TEXT("... every way round (%.0f to %.0f degrees)"), LowPiece * 180.0 / UE_DOUBLE_PI, HighPiece * 180.0 / UE_DOUBLE_PI),
		HighPiece - LowPiece > 5.0);
	TestTrue(FString::Printf(TEXT("The ground turns across a zone (widest %.0f degrees)"), WidestTurn * 180.0 / UE_DOUBLE_PI), WidestTurn > 0.3);
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimZoneStreetsTest, "Adventuring.Sim.Zone.Streets", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimZoneStreetsTest::RunTest(const FString& Parameters)
{
	// Sam, 2026-12-01: "we will need a robust town and city generator". Streets grow from the gates to the square and
	// branch off at any angle; every building is turned to face its street, its door one step from the paving, none on
	// top of another; in through the door is a walk like any other.
	FZoneTestData Data;
	if (!ZoneTestLoad(*this, Data))
	{
		return false;
	}
	int32 Settlements = 0;
	int32 Buildings = 0;
	int32 Doors = 0;
	int32 OnStreet = 0;
	int32 WalkedIn = 0;
	int32 WalksTried = 0;
	TSet<int32> Headings;
	for (uint64 Seed = 1; Seed <= 3; ++Seed)
	{
		const FString Tag = FString::Printf(TEXT("seed %llu"), Seed);
		FSimWorldCampaign Campaign;
		TArray<FString> Errors;
		if (!TestTrue(*(Tag + TEXT(": starts")), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, Seed, Errors)))
		{
			continue;
		}
		for (const TPair<int32, FSimZoneLayout>& Pair : Campaign.Layouts)
		{
			const FSimZoneLayout& Layout = Pair.Value;
			const FSimLayoutKindDef* KindDef = Data.Buildings.FindKind(Layout.Kind);
			if (!KindDef || !KindDef->bSettlement)
			{
				continue;
			}
			++Settlements;
			const FString Where = Tag + FString::Printf(TEXT(" zone %d (%s)"), Pair.Key, *Layout.Kind.ToString());
			const double Tile = SimGeo::TileSize;
			const int32 GroundWidth = Layout.GroundWidth();
			TestTrue(*(Where + TEXT(": the buildings stand in an atlas past the ground")), GroundWidth > 0 && GroundWidth < Layout.Width);
			// Nobody on top of anybody: the footprints don't overlap (separating axes).
			struct FFoot
			{
				FSimPos Centre;
				FSimPos AxisX;
				FSimPos AxisY;
				double HalfX = 0.0;
				double HalfY = 0.0;
			};
			TArray<FFoot> Feet;
			for (const FSimZonePiece& Piece : Layout.Warp.Pieces)
			{
				FFoot Foot;
				Foot.Centre = Piece.WorldCentre;
				Foot.AxisX = FSimPos(FMath::Cos(Piece.Angle), FMath::Sin(Piece.Angle));
				Foot.AxisY = FSimPos(-Foot.AxisX.Y, Foot.AxisX.X);
				// (Row houses may share a wall's width: the walls stand half a cell in from a footprint's edge.)
				Foot.HalfX = Piece.Size.X * Tile * 0.5 - 0.15;
				Foot.HalfY = Piece.Size.Y * Tile * 0.5 - 0.15;
				Feet.Add(Foot);
				Headings.Add(FMath::FloorToInt((Piece.Angle + UE_DOUBLE_PI) / (UE_DOUBLE_PI / 6.0)));
			}
			int32 Overlaps = 0;
			for (int32 A = 0; A < Feet.Num(); ++A)
			{
				for (int32 B = A + 1; B < Feet.Num(); ++B)
				{
					const FFoot& FA = Feet[A];
					const FFoot& FB = Feet[B];
					const FSimPos D = FB.Centre - FA.Centre;
					const double Reach = FSimPos(FA.HalfX, FA.HalfY).Size() + FSimPos(FB.HalfX, FB.HalfY).Size();
					if (D.Size() >= Reach)
					{
						continue;
					}
					bool bApart = false;
					for (const FSimPos& Axis : { FA.AxisX, FA.AxisY, FB.AxisX, FB.AxisY })
					{
						const double RA = FA.HalfX * FMath::Abs(FA.AxisX.Dot(Axis)) + FA.HalfY * FMath::Abs(FA.AxisY.Dot(Axis));
						const double RB = FB.HalfX * FMath::Abs(FB.AxisX.Dot(Axis)) + FB.HalfY * FMath::Abs(FB.AxisY.Dot(Axis));
						bApart = bApart || FMath::Abs(D.Dot(Axis)) > RA + RB;
					}
					Overlaps += bApart ? 0 : 1;
				}
			}
			TestEqual(*(Where + TEXT(": no building on top of another")), Overlaps, 0);

			// Every turned building's front door has its threshold, onto open ground a step from a street or lane.
			int32 Tries = 0;
			for (int32 LotIndex = 0; LotIndex < Layout.Lots.Num(); ++LotIndex)
			{
				const FSimZoneLot& Lot = Layout.Lots[LotIndex];
				if (Lot.Piece == INDEX_NONE || Lot.Front.X == INDEX_NONE)
				{
					continue;
				}
				++Buildings;
				const int32 LinkIndex = Layout.LinkAtCell(Lot.Front);
				const bool bDoor = Layout.Links.IsValidIndex(LinkIndex) && Layout.Links[LinkIndex].Kind == ESimZoneLinkKind::Threshold
					&& Layout.Links[LinkIndex].OtherEnd(Lot.Front) == Lot.FrontOutside && Lot.FrontOutside.X < GroundWidth && Layout.IsWalkable(Lot.FrontOutside);
				if (!TestTrue(*(Where + TEXT(": a threshold at the door of ") + Lot.Template.ToString()), bDoor))
				{
					continue;
				}
				++Doors;
				// The paving within a few metres of the door step (the setback, at most).
				bool bNear = false;
				for (int32 DY = -3; DY <= 3 && !bNear; ++DY)
				{
					for (int32 DX = -3; DX <= 3 && !bNear; ++DX)
					{
						const FIntVector Q = Lot.FrontOutside + FIntVector(DX, DY, 0);
						bNear = Q.X >= 0 && Q.X < GroundWidth && Layout.InBounds(Q) && (Layout.At(Q) == ESimZoneCell::Road || Layout.At(Q) == ESimZoneCell::Path);
					}
				}
				OnStreet += bNear ? 1 : 0;
				// From the step outside to the middle of the first room: a walk over the threshold, like any other.
				FIntVector Inside = FIntVector::NoneValue;
				for (const FIntVector& Cell : Lot.Interior)
				{
					if (Cell.Z == 0 && Cell != Lot.Front && Layout.At(Cell) == ESimZoneCell::Floor && SimZoneLayout::CanStand(Layout, 0, Layout.PointOf(Cell)))
					{
						Inside = Cell;
						break;
					}
				}
				if (Tries < 3 && Inside != FIntVector::NoneValue)
				{
					++Tries;
					++WalksTried;
					TArray<FSimZoneWaypoint> Walk;
					const bool bWalked = SimZoneLayout::FindWalk(Layout, Layout.PointOf(Lot.FrontOutside), 0, Layout.PointOf(Inside), Inside.Z, Walk);
					WalkedIn += bWalked ? 1 : 0;
					TestTrue(*(Where + TEXT(": walks in at the door of ") + Lot.Template.ToString()), bWalked);
				}
			}
		}
	}
	TestTrue(FString::Printf(TEXT("Settlements laid out (%d)"), Settlements), Settlements >= 20);
	TestTrue(FString::Printf(TEXT("Buildings with a door to the street (%d of %d)"), Doors, Buildings), Buildings > 300 && Doors == Buildings);
	TestTrue(FString::Printf(TEXT("Doors a step from the paving (%d of %d)"), OnStreet, Doors), OnStreet * 100 >= Doors * 97);
	TestTrue(FString::Printf(TEXT("Walked in at the door (%d of %d)"), WalkedIn, WalksTried), WalksTried > 20 && WalkedIn == WalksTried);
	TestTrue(FString::Printf(TEXT("Buildings face every way (%d of 12 headings)"), Headings.Num()), Headings.Num() >= 11);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimZoneQuartersTest, "Adventuring.Sim.Zone.Quarters", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimZoneQuartersTest::RunTest(const FString& Parameters)
{
	// Sam, 2026-12-01: quarters with character. A town or city is split into quarters (market, rich, poor, craftsmen's;
	// a village's green and farms), each with its own name, streets and buildings; the places stand in the quarter they
	// belong to, the market quarters have squares of their own, and the poor quarters are packed tighter than the rich.
	FZoneTestData Data;
	if (!ZoneTestLoad(*this, Data))
	{
		return false;
	}
	int32 Settlements = 0;
	int32 Quartered = 0;
	int32 Squares = 0;
	int32 Belong = 0;
	int32 InTheirQuarter = 0;
	TMap<FName, int32> Buildings;
	TMap<FName, int32> Cells;
	for (uint64 Seed = 1; Seed <= 3; ++Seed)
	{
		const FString Tag = FString::Printf(TEXT("seed %llu"), Seed);
		FSimWorldCampaign Campaign;
		TArray<FString> Errors;
		if (!TestTrue(*(Tag + TEXT(": starts")), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, Seed, Errors)))
		{
			continue;
		}
		for (const TPair<int32, FSimZoneLayout>& Pair : Campaign.Layouts)
		{
			const FSimZoneLayout& Layout = Pair.Value;
			const FSimLayoutKindDef* KindDef = Data.Buildings.FindKind(Layout.Kind);
			if (!KindDef || !KindDef->bSettlement)
			{
				continue;
			}
			++Settlements;
			const FString Where = Tag + FString::Printf(TEXT(" zone %d (%s)"), Pair.Key, *Layout.Kind.ToString());
			if (KindDef->Quarters.Num() == 0)
			{
				TestEqual(*(Where + TEXT(": no quarters where the kind has none")), Layout.Quarters.Num(), 0);
				continue;
			}
			++Quartered;
			const int32 GroundWidth = Layout.GroundWidth();
			TestTrue(*(Where + TEXT(": two quarters or more")), Layout.Quarters.Num() >= 2);
			TestEqual(*(Where + TEXT(": every ground cell has its quarter")), Layout.QuarterAt.Num(), GroundWidth * Layout.Height);
			// Each has a name of its own, some ground and a street in it.
			TSet<FString> Names;
			TArray<int32> Ground;
			TArray<int32> Paved;
			Ground.Init(0, Layout.Quarters.Num());
			Paved.Init(0, Layout.Quarters.Num());
			for (int32 Y = 0; Y < Layout.Height; ++Y)
			{
				for (int32 X = 0; X < GroundWidth; ++X)
				{
					const int32 Quarter = Layout.QuarterAt[Y * GroundWidth + X];
					if (Layout.Quarters.IsValidIndex(Quarter))
					{
						++Ground[Quarter];
						Paved[Quarter] += Layout.At(FIntPoint(X, Y)) == ESimZoneCell::Road ? 1 : 0;
						Cells.FindOrAdd(Layout.Quarters[Quarter].Kind) += 1;
					}
				}
			}
			for (int32 Quarter = 0; Quarter < Layout.Quarters.Num(); ++Quarter)
			{
				const FSimZoneQuarter& Info = Layout.Quarters[Quarter];
				TestFalse(*(Where + TEXT(": a quarter has a name")), Info.Name.IsEmpty());
				TestFalse(*(Where + TEXT(": no two quarters share a name: ") + Info.Name), Names.Contains(Info.Name));
				Names.Add(Info.Name);
				TestTrue(*(Where + TEXT(": a street runs into ") + Info.Name), Ground[Quarter] > 0 && Paved[Quarter] > 0);
				Squares += Info.SquareRadius > 0.0 ? 1 : 0;
			}
			// Its buildings, by the kind of quarter they stand in; the places that belong to a kind of quarter there is, in one.
			for (const FSimZoneLot& Lot : Layout.Lots)
			{
				if (Lot.Piece == INDEX_NONE)
				{
					continue;
				}
				const int32 Quarter = Layout.QuarterOf(Layout.Warp.Pieces[Lot.Piece].WorldCentre);
				if (!Layout.Quarters.IsValidIndex(Quarter))
				{
					continue;
				}
				Buildings.FindOrAdd(Layout.Quarters[Quarter].Kind) += 1;
				const FSimArea* Area = Campaign.Areas.Find(Pair.Key);
				if (Lot.Location <= 0 || !Area || !Area->Locations.IsValidIndex(Lot.Location))
				{
					continue;
				}
				const FName PlaceId = Area->Locations[Lot.Location].Id;
				for (const FSimQuarterDef& Def : KindDef->Quarters)
				{
					const bool bThere = Layout.Quarters.ContainsByPredicate([&Def](const FSimZoneQuarter& Info) { return Info.Kind == Def.Quarter; });
					if (bThere && Def.Places.Contains(PlaceId))
					{
						++Belong;
						InTheirQuarter += Layout.Quarters[Quarter].Kind == Def.Quarter ? 1 : 0;
						break;
					}
				}
			}
		}
	}
	TestTrue(FString::Printf(TEXT("Settlements split into quarters (%d of %d)"), Quartered, Settlements), Quartered >= 15);
	TestTrue(FString::Printf(TEXT("Market quarters with a square of their own (%d)"), Squares), Squares >= 10);
	TestTrue(FString::Printf(TEXT("Places in the quarter they belong to (%d of %d)"), InTheirQuarter, Belong), Belong >= 30 && InTheirQuarter * 100 >= Belong * 75);
	// Packed tighter where the poor live: buildings per thousand cells of ground.
	const auto Density = [&Buildings, &Cells](const TCHAR* Kind)
	{
		const int32* Count = Buildings.Find(FName(Kind));
		const int32* Area = Cells.Find(FName(Kind));
		return Count && Area && *Area > 0 ? 1000.0 * *Count / *Area : 0.0;
	};
	TestTrue(FString::Printf(TEXT("The poor quarters (%.1f a thousand cells) packed tighter than the rich (%.1f)"), Density(TEXT("poor")), Density(TEXT("rich"))),
		Density(TEXT("poor")) > Density(TEXT("rich")) * 1.3 && Density(TEXT("rich")) > 0.0);
	return true;
}

#endif
