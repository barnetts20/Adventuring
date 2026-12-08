// Adventuring - automation tests for campaign and profile saves (narrative foundations step 1).

#include "Misc/AutomationTest.h"
#include "Misc/Paths.h"
#include "SimArea.h"
#include "SimCampaign.h"
#include "SimChecks.h"
#include "SimContent.h"
#include "SimContentLoader.h"
#include "SimNpc.h"
#include "SimSave.h"
#include "SimWorld.h"
#include "SimWorldCampaign.h"
#include "SimZoneLayout.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
	struct FSaveTestData
	{
		FSimContent Content;
		FSimUtilityContent Utility;
		FSimWorldRules WorldRules;
		FSimAreaRules AreaRules;
		FSimNpcRules NpcRules;
		FSimStoryRules StoryRules;
		FSimBuildingRules Buildings;
		FSimCampaignRules PartyRules;
		FSimPartyState Party;
		TArray<FSimHeroSheet> Sheets;
	};

	bool SaveTestLoad(FAutomationTestBase& Test, FSaveTestData& Out, bool bBuildings)
	{
		TArray<FString> Errors;
		const FString Dir = FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData"));
		FSimContentLoader::LoadFromDirectory(Dir, Out.Content, Errors);
		FSimUtilityContent::LoadFromDirectory(Dir, Out.Utility, Errors);
		FSimWorldRules::LoadFromDirectory(Dir, Out.WorldRules, Errors);
		FSimAreaRules::LoadFromDirectory(Dir, Out.AreaRules, Errors);
		FSimNpcRules::LoadFromDirectory(Dir, Out.NpcRules, Errors);
		FSimStoryRules::LoadFromDirectory(Dir, Out.StoryRules, Errors);
		if (bBuildings)
		{
			FSimBuildingRules::LoadFromDirectory(Dir, Out.Buildings, Errors);
		}
		const TArray<FName> Lineup = { FName(TEXT("guardian_warrior")), FName(TEXT("mender_cleric")), FName(TEXT("assassin_rogue")), FName(TEXT("evoker_magus")) };
		SimCampaign::CreateParty(Out.Content, Lineup, 1, 7, 0, Out.PartyRules, Out.Party, Errors);
		SimChecks::GiveUtilityDecks(Out.Content, Out.Utility, Out.Party, Out.PartyRules);
		SimNpc::RollHeroPersonalities(Out.NpcRules, Out.Party);
		SimNpc::RollHeroBackgrounds(Out.NpcRules, Out.Party, &Out.Content);
		SimChecks::BuildSheets(Out.Content, Out.Utility, Out.Party, 1, Out.Sheets, Errors);
		for (const FString& Error : Errors)
		{
			Test.AddError(Error);
		}
		return Errors.Num() == 0;
	}

	/** Plays out travel and wins every fight until the party stands somewhere it can act. */
	void SaveTestSettle(FSimWorldCampaign& Campaign, FSimPartyState& Party, const FSimCampaignRules& Rules)
	{
		for (int32 Guard = 0; Guard < 200; ++Guard)
		{
			if (Campaign.Phase == ESimCampaignPhase::Travelling)
			{
				Campaign.CommitTravel(Party, Rules);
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

	/**
	 * A fixed run of play from wherever the campaign stands: every place of the area (talking to and asking everyone
	 * there), a long rest, then out and on to the next known zone. Two campaigns in the same state play it the same.
	 */
	void SaveTestPlay(FSimWorldCampaign& Campaign, FSimPartyState& Party, const FSaveTestData& Data, int32 Rounds)
	{
		FString Message;
		const FName AskNews(TEXT("ask_news"));
		for (int32 Round = 0; Round < Rounds && Campaign.Phase != ESimCampaignPhase::Over; ++Round)
		{
			SaveTestSettle(Campaign, Party, Data.PartyRules);
			if (Campaign.Phase == ESimCampaignPhase::OnMap)
			{
				Campaign.ReturnToArea(Message);
			}
			if (const FSimArea* Area = Campaign.CurrentArea())
			{
				for (int32 Place = 0; Place < Area->Locations.Num(); ++Place)
				{
					if (Campaign.IsWalkable())
					{
						// Walk up to each person of the zone in turn.
						for (int32 NpcIndex = 0; NpcIndex < Campaign.Npcs.Num(); ++NpcIndex)
						{
							if (Campaign.Npcs[NpcIndex].Zone == Campaign.Zone && Campaign.Npcs[NpcIndex].Location == Place)
							{
								const FSimPos Where = Campaign.NpcPos(NpcIndex);
								if (Where.IsSet())
								{
									Campaign.WalkTo(Where);
									SaveTestSettle(Campaign, Party, Data.PartyRules);
								}
							}
						}
					}
					else if (!Campaign.GoTo(Place, Message))
					{
						continue;
					}
					SaveTestSettle(Campaign, Party, Data.PartyRules);
					if (Campaign.Phase != ESimCampaignPhase::InArea)
					{
						break;
					}
					for (const int32 NpcIndex : Campaign.NpcsHere())
					{
						if (Campaign.Talk(NpcIndex, Message))
						{
							const TArray<int32> Options = Campaign.TalkOptions();
							if (Options.Num() > 0)
							{
								Campaign.ChooseOption(Options[0], Data.Utility, Data.Sheets, Party, Data.PartyRules, Message);
							}
							Campaign.EndTalk();
						}
						if (Campaign.VerbBlocked(NpcIndex, AskNews).IsEmpty())
						{
							Campaign.Interact(NpcIndex, AskNews, Data.Utility, Data.Sheets, Party, Data.PartyRules, Message);
						}
						SaveTestSettle(Campaign, Party, Data.PartyRules);
						if (Campaign.Phase != ESimCampaignPhase::InArea)
						{
							break;
						}
					}
				}
			}
			SaveTestSettle(Campaign, Party, Data.PartyRules);
			Campaign.LongRest(Party, Data.PartyRules, Message);
			SaveTestSettle(Campaign, Party, Data.PartyRules);
			// On to the nearest known zone the party hasn't visited (else any neighbour).
			Campaign.LeaveArea(Message);
			int32 Target = INDEX_NONE;
			for (const int32 Route : Campaign.World.RoutesOf(Campaign.Zone))
			{
				const int32 Other = Campaign.World.Routes[Route].Other(Campaign.Zone);
				if (Target == INDEX_NONE || (!Campaign.Knowledge.IsVisited(Other) && Campaign.Knowledge.IsVisited(Target)))
				{
					Target = Campaign.Knowledge.IsKnown(Other) ? Other : Target;
				}
			}
			if (Target != INDEX_NONE && Campaign.SetOut(Target, Message))
			{
				SaveTestSettle(Campaign, Party, Data.PartyRules);
			}
		}
		SaveTestSettle(Campaign, Party, Data.PartyRules);
	}

	/** Saves, loads, and checks the loaded campaign saves to the same text. Returns the save. */
	bool SaveTestRoundTrip(FAutomationTestBase& Test, const FSaveTestData& Data, const FSimWorldCampaign& Campaign, const FSimPartyState& Party,
		FSimWorldCampaign& OutLoaded, FSimPartyState& OutParty, FString& OutJson)
	{
		FString Error;
		if (!Test.TestTrue(TEXT("saves"), SimSave::WriteCampaign(Campaign, &Party, 3, OutJson, Error)))
		{
			Test.AddError(Error);
			return false;
		}
		TArray<FString> Errors;
		FSimCampaignSaveInfo Info;
		OutLoaded.StoryRules = Data.StoryRules;
		const bool bLoaded = SimSave::ReadCampaign(OutJson, Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, OutLoaded, OutParty, Info, Errors);
		for (const FString& Each : Errors)
		{
			Test.AddError(Each);
		}
		if (!Test.TestTrue(TEXT("loads"), bLoaded))
		{
			return false;
		}
		Test.TestEqual(TEXT("party level kept"), Info.PartyLevel, 3);
		Test.TestTrue(TEXT("party kept"), Info.bHasParty && OutParty.Heroes.Num() == Party.Heroes.Num());
		FString Again;
		Test.TestTrue(TEXT("the loaded campaign saves"), SimSave::WriteCampaign(OutLoaded, &OutParty, 3, Again, Error));
		if (!Test.TestTrue(TEXT("a loaded campaign saves to the same text"), Again == OutJson))
		{
			// Point at the first difference, so a missing field is easy to find.
			int32 At = 0;
			while (At < Again.Len() && At < OutJson.Len() && Again[At] == OutJson[At])
			{
				++At;
			}
			Test.AddError(FString::Printf(TEXT("first difference at %d: saved \"%s\" / reloaded \"%s\""), At, *OutJson.Mid(FMath::Max(0, At - 60), 120),
				*Again.Mid(FMath::Max(0, At - 60), 120)));
			return false;
		}
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSaveCampaignTest, "Adventuring.Sim.Save.Campaign", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSaveCampaignTest::RunTest(const FString& Parameters)
{
	FSaveTestData Data;
	if (!SaveTestLoad(*this, Data, false)) { return false; }
	int32 StoryEvents = 0;
	int32 Quests = 0;
	int32 Fronts = 0;
	for (uint64 Seed = 1; Seed <= 4; ++Seed)
	{
		FSimWorldCampaign Campaign;
		TArray<FString> Errors;
		Campaign.StoryRules = Data.StoryRules;
		if (!TestTrue(TEXT("starts"), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Seed, Errors))) { return false; }
		Campaign.SetSenses(SimArea::Senses(Data.Utility, Data.Sheets, Data.Party));
		FSimPartyState Party = Data.Party;
		SaveTestPlay(Campaign, Party, Data, 2);
		if (Campaign.Phase == ESimCampaignPhase::Over)
		{
			continue;
		}

		// Story step 2 state: reputation, a clock moved past two portents (rooms shut, prices up, danger up), revealed; a hook.
		const FName WellClock(TEXT("the_well_hungers"));
		TArray<FString> Lines;
		Campaign.ChangeReputation(FName(TEXT("garrison")), 25, Lines);
		const bool bClock = Campaign.AdvanceClock(WellClock, 4, Lines);
		Campaign.RevealClock(WellClock, Lines);
		Campaign.AdvanceHook(FName(TEXT("cult_debt")), 1, Lines);
		Fronts += bClock ? 1 : 0;

		FSimWorldCampaign Loaded;
		FSimPartyState LoadedParty;
		FString Json;
		if (!SaveTestRoundTrip(*this, Data, Campaign, Party, Loaded, LoadedParty, Json)) { return false; }
		TestTrue(TEXT("reputation came back"), Loaded.Story.Reputation.OrderIndependentCompareEqual(Campaign.Story.Reputation) && Loaded.Story.ReputationWith(FName(TEXT("garrison"))) == 25);
		TestTrue(TEXT("hooks came back"), Loaded.Story.Hooks.OrderIndependentCompareEqual(Campaign.Story.Hooks) && Loaded.Story.HookStage(FName(TEXT("cult_debt"))) == 1);
		if (TestEqual(TEXT("clocks came back"), Loaded.Story.Clocks.Num(), Campaign.Story.Clocks.Num()))
		{
			for (int32 Index = 0; Index < Campaign.Story.Clocks.Num(); ++Index)
			{
				const FSimClockState& Was = Campaign.Story.Clocks[Index];
				const FSimClockState& Now = Loaded.Story.Clocks[Index];
				TestTrue(TEXT("a clock came back the same"), Was.Clock == Now.Clock && Was.Filled == Now.Filled && Was.bRevealed == Now.bRevealed
					&& Was.PortentsFired == Now.PortentsFired && Was.bDoom == Now.bDoom && Was.bStopped == Now.bStopped
					&& Was.RestsSinceTick == Now.RestsSinceTick && Was.Bindings.OrderIndependentCompareEqual(Now.Bindings));
			}
		}
		if (TestEqual(TEXT("world changes came back"), Loaded.Story.ZoneChanges.Num(), Campaign.Story.ZoneChanges.Num()))
		{
			for (int32 Index = 0; Index < Campaign.Story.ZoneChanges.Num(); ++Index)
			{
				const FSimZoneChange& Was = Campaign.Story.ZoneChanges[Index];
				const FSimZoneChange& Now = Loaded.Story.ZoneChanges[Index];
				TestTrue(TEXT("a world change came back the same"), Was.Zone == Now.Zone && Was.Kind == Now.Kind && Was.Name == Now.Name && Was.Amount == Now.Amount);
			}
		}
		bool bDanger = Loaded.World.Zones.Num() == Campaign.World.Zones.Num();
		for (int32 Zone = 0; bDanger && Zone < Campaign.World.Zones.Num(); ++Zone)
		{
			bDanger = Loaded.World.Zones[Zone].Danger == Campaign.World.Zones[Zone].Danger;
		}
		TestTrue(TEXT("zone danger, raised by the omens, came back"), bDanger);
		if (bClock)
		{
			const int32 Place = Campaign.ClockRoleZone(WellClock, FName(TEXT("place")));
			TestTrue(TEXT("the omen's danger is in the save"), Loaded.Story.DangerShift(Place) >= 1 && Loaded.Story.DangerShift(Place) == Campaign.Story.DangerShift(Place));
		}
		TestTrue(TEXT("the world log came back"), Loaded.Log.Num() == Campaign.Log.Num() && Loaded.Log.Num() > 0);
		TestEqual(TEXT("same NPCs"), Loaded.Npcs.Num(), Campaign.Npcs.Num());
		TestEqual(TEXT("same day"), Loaded.Clock.Day, Campaign.Clock.Day);
		TestTrue(TEXT("the typed history came back"), Loaded.Story.Events.Num() == Campaign.Story.Events.Num() && Loaded.Story.Events.Num() > 0);
		TestEqual(TEXT("the quests came back"), Loaded.Story.Quests.Num(), Campaign.Story.Quests.Num());
		StoryEvents += Campaign.Story.Events.Num();
		Quests += Campaign.Story.Quests.Num();
		TestTrue(TEXT("hero personalities came back"), LoadedParty.Heroes.Num() > 0 && LoadedParty.Heroes[0].Personality.Num() == Data.NpcRules.Axes.Num()
			&& LoadedParty.Heroes[0].Personality.OrderIndependentCompareEqual(Party.Heroes[0].Personality));
		TestTrue(TEXT("hero backgrounds came back"), LoadedParty.Heroes.Num() == Party.Heroes.Num() && !Party.Heroes[0].Background.IsNone()
			&& LoadedParty.Heroes[0].Background == Party.Heroes[0].Background && LoadedParty.Heroes.Last().Background == Party.Heroes.Last().Background);

		// The saved run and the loaded one play on exactly alike: same rolls, same fights, same log.
		SaveTestPlay(Campaign, Party, Data, 2);
		SaveTestPlay(Loaded, LoadedParty, Data, 2);
		FString A;
		FString B;
		FString Error;
		const bool bA = SimSave::WriteCampaign(Campaign, &Party, 3, A, Error);
		const bool bB = SimSave::WriteCampaign(Loaded, &LoadedParty, 3, B, Error);
		TestTrue(TEXT("both still save"), bA && bB);
		TestTrue(FString::Printf(TEXT("seed %llu: a loaded run plays on like the saved one"), Seed), A == B);
		TestTrue(TEXT("and it went somewhere"), Campaign.Clock.Day > 2);
		AddInfo(FString::Printf(TEXT("seed %llu: day %d, %d log lines, %d NPCs, %d history events, %d quests, %d bytes saved"), Seed, Campaign.Clock.Day,
			Campaign.Log.Num(), Campaign.Npcs.Num(), Campaign.Story.Events.Num(), Campaign.Story.Quests.Num(), Json.Len()));
	}
	TestTrue(TEXT("the runs made history to save"), StoryEvents > 0);
	TestTrue(TEXT("at least one run moved the well clock"), Fronts > 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSaveWalkableTest, "Adventuring.Sim.Save.Walkable", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSaveWalkableTest::RunTest(const FString& Parameters)
{
	FSaveTestData Data;
	if (!SaveTestLoad(*this, Data, true)) { return false; }
	FSimWorldCampaign Campaign;
	TArray<FString> Errors;
	Campaign.StoryRules = Data.StoryRules;
	if (!TestTrue(TEXT("starts walkable"), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, 5, Errors) && Campaign.IsWalkable()))
	{
		return false;
	}
	Campaign.SetSenses(SimArea::Senses(Data.Utility, Data.Sheets, Data.Party));
	FSimPartyState Party = Data.Party;
	SaveTestPlay(Campaign, Party, Data, 2);

	// Find a hidden link somewhere, so the load has a found link to put back into a rebuilt layout.
	int32 FoundZone = INDEX_NONE;
	int32 FoundLink = INDEX_NONE;
	for (const TPair<int32, FSimZoneState>& Pair : Campaign.ZoneStates)
	{
		if (Pair.Value.LinksFound.Num() > 0)
		{
			FoundZone = Pair.Key;
			FoundLink = Pair.Value.LinksFound[0];
			break;
		}
	}

	if (FoundZone == INDEX_NONE)
	{
		// None turned up in play: find one by hand (as a perception roll would), preferring a secret door.
		for (TPair<int32, FSimZoneLayout>& Pair : Campaign.Layouts)
		{
			for (int32 Link = 0; Link < Pair.Value.Links.Num(); ++Link)
			{
				FSimZoneLink& Each = Pair.Value.Links[Link];
				const bool bBetter = FoundZone == INDEX_NONE || Each.Kind == ESimZoneLinkKind::SecretDoor;
				if (Each.bHidden && !Each.bFound && bBetter)
				{
					FoundZone = Pair.Key;
					FoundLink = Link;
				}
			}
		}
		if (FoundZone != INDEX_NONE)
		{
			Campaign.Layouts[FoundZone].Links[FoundLink].bFound = true;
			Campaign.ZoneStates.FindOrAdd(FoundZone).LinksFound.Add(FoundLink);
		}
	}

	FSimWorldCampaign Loaded;
	FSimPartyState LoadedParty;
	FString Json;
	if (!SaveTestRoundTrip(*this, Data, Campaign, Party, Loaded, LoadedParty, Json)) { return false; }
	TestTrue(TEXT("stands where it stood"), Loaded.PartyCell == Campaign.PartyCell && Loaded.PartyPos.X == Campaign.PartyPos.X && Loaded.PartyPos.Y == Campaign.PartyPos.Y);
	AddInfo(FString::Printf(TEXT("walkable: day %d, zone %d, found link %d/%d, %d bytes saved"), Campaign.Clock.Day, Campaign.Zone, FoundZone, FoundLink, Json.Len()));
	if (FoundZone != INDEX_NONE)
	{
		const FSimZoneLayout* Layout = Loaded.Layouts.Find(FoundZone);
		TestTrue(TEXT("a found hidden link is found again after loading"), Layout && Layout->Links.IsValidIndex(FoundLink) && Layout->Links[FoundLink].bFound);
		FSimWorldCampaign Fresh;
		Fresh.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, 5, Errors);
		const FSimZoneLayout* FreshLayout = Fresh.Layouts.Find(FoundZone);
		TestTrue(TEXT("and it was hidden in a fresh world"), FreshLayout && FreshLayout->Links.IsValidIndex(FoundLink) && !FreshLayout->Links[FoundLink].bFound);
	}
	else
	{
		AddError(TEXT("this world has no hidden link at all to check the layout restore with; pick another seed"));
	}
	for (int32 Index = 0; Index < Campaign.Npcs.Num(); ++Index)
	{
		if (Campaign.Npcs[Index].Zone == Campaign.Zone)
		{
			TestTrue(TEXT("people stand where they stood"), Loaded.NpcCell(Index) == Campaign.NpcCell(Index));
		}
	}

	SaveTestPlay(Campaign, Party, Data, 1);
	SaveTestPlay(Loaded, LoadedParty, Data, 1);
	FString A;
	FString B;
	FString Error;
	SimSave::WriteCampaign(Campaign, &Party, 3, A, Error);
	SimSave::WriteCampaign(Loaded, &LoadedParty, 3, B, Error);
	TestTrue(TEXT("a loaded walkable run plays on like the saved one"), !A.IsEmpty() && A == B);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSaveRefusalsTest, "Adventuring.Sim.Save.Refusals", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSaveRefusalsTest::RunTest(const FString& Parameters)
{
	FSaveTestData Data;
	if (!SaveTestLoad(*this, Data, false)) { return false; }
	FSimWorldCampaign Campaign;
	TArray<FString> Errors;
	if (!TestTrue(TEXT("starts"), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, 2, Errors))) { return false; }
	FString Json;
	FString Error;
	TestTrue(TEXT("saves in an area"), SimSave::WriteCampaign(Campaign, &Data.Party, 1, Json, Error));

	// Not halfway through a journey.
	FString Message;
	Campaign.RevealAll();
	Campaign.LeaveArea(Message);
	TestTrue(TEXT("saves on the map"), SimSave::WriteCampaign(Campaign, nullptr, 1, Json, Error));
	const int32 Target = Campaign.World.Routes[Campaign.World.RoutesOf(Campaign.Zone)[0]].Other(Campaign.Zone);
	if (Campaign.SetOut(Target, Message) && Campaign.Phase == ESimCampaignPhase::Travelling)
	{
		FString Refused;
		TestFalse(TEXT("won't save on the road"), SimSave::WriteCampaign(Campaign, nullptr, 1, Refused, Error));
		TestFalse(TEXT("says why"), Error.IsEmpty());
	}

	// A save of no party loads with an empty party.
	FSimWorldCampaign Loaded;
	FSimPartyState LoadedParty;
	FSimCampaignSaveInfo Info;
	Errors.Reset();
	TestTrue(TEXT("a save without a party loads"), SimSave::ReadCampaign(Json, Data.WorldRules, Data.AreaRules, Data.NpcRules, Data.Buildings, Loaded, LoadedParty, Info, Errors));
	TestTrue(TEXT("with no party"), !Info.bHasParty && LoadedParty.Heroes.Num() == 0);
	TestTrue(TEXT("on the map"), Loaded.Phase == ESimCampaignPhase::OnMap);

	// Garbage, other formats, newer versions and a different world are refused, with a reason.
	const auto Refuses = [&](const TCHAR* What, const FString& Text, const FSimWorldRules& Rules)
	{
		TArray<FString> LoadErrors;
		FSimWorldCampaign Into;
		FSimPartyState IntoParty;
		FSimCampaignSaveInfo IntoInfo;
		TestFalse(What, SimSave::ReadCampaign(Text, Rules, Data.AreaRules, Data.NpcRules, Data.Buildings, Into, IntoParty, IntoInfo, LoadErrors));
		TestTrue(FString::Printf(TEXT("%s: says why"), What), LoadErrors.Num() > 0);
	};
	Refuses(TEXT("not JSON"), TEXT("{ this is not"), Data.WorldRules);
	Refuses(TEXT("another format"), TEXT("{\"format\": \"adventuring-profile\", \"version\": 1}"), Data.WorldRules);
	Refuses(TEXT("a newer version"), Json.Replace(TEXT("\"version\": 1,"), TEXT("\"version\": 99,")), Data.WorldRules);
	Refuses(TEXT("another seed's world"), Json.Replace(*FString::Printf(TEXT("\"seed\": \"%016llx\""), 2ull), *FString::Printf(TEXT("\"seed\": \"%016llx\""), 3ull)),
		Data.WorldRules);
	FSaveTestData Walkable;
	if (SaveTestLoad(*this, Walkable, true))
	{
		FSimWorldCampaign Walked;
		Walked.Start(Walkable.WorldRules, Walkable.AreaRules, Walkable.NpcRules, Walkable.Buildings, 2, Errors);
		FString WalkJson;
		SimSave::WriteCampaign(Walked, nullptr, 1, WalkJson, Error);
		TArray<FString> LoadErrors;
		FSimCampaignSaveInfo WalkInfo;
		TestFalse(TEXT("a walkable save needs the building rules"),
			SimSave::ReadCampaign(WalkJson, Data.WorldRules, Data.AreaRules, Data.NpcRules, FSimBuildingRules(), Loaded, LoadedParty, WalkInfo, LoadErrors));
		TestTrue(TEXT("peek tells walkable saves apart"), SimSave::PeekCampaign(WalkJson, WalkInfo, LoadErrors) && WalkInfo.bWalkable);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimSaveProfileTest, "Adventuring.Sim.Save.Profile", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimSaveProfileTest::RunTest(const FString& Parameters)
{
	FSaveTestData Data;
	if (!SaveTestLoad(*this, Data, false)) { return false; }

	FSimProfile Empty;
	TArray<FString> Errors;
	TestTrue(TEXT("no profile yet is an empty one"), SimSave::ReadProfile(FString(), Empty, Errors) && Empty.History.Num() == 0);

	// A campaign's record goes in mid-run, then is replaced when the run ends.
	FSimWorldCampaign Campaign;
	Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, 11, Errors);
	FSimProfile Profile;
	FSimCampaignRecord Record = SimSave::MakeRecord(Campaign, &Data.Party, 2);
	TestTrue(TEXT("a running campaign is ongoing"), Record.Outcome == ESimCampaignOutcome::Ongoing);
	TestEqual(TEXT("its heroes"), Record.Heroes.Num(), Data.Party.Heroes.Num());
	Profile.SetRecord(Record);
	Record.Outcome = ESimCampaignOutcome::Won;
	Record.Days = 40;
	Record.Heroes[1].bDied = true;
	Record.Heroes[1].DiedOnDay = 33;
	Record.Deeds.Add(TEXT("Broke the cult beneath \"Thornwick\"\nand burned its book"));
	Profile.SetRecord(Record);
	TestEqual(TEXT("one record per campaign"), Profile.History.Num(), 1);

	TestTrue(TEXT("unlocks once"), Profile.Unlock(TEXT("spine_hunt")) && !Profile.Unlock(TEXT("spine_hunt")));
	FSimLegacyItem& Item = Profile.Legacy.AddDefaulted_GetRef();
	Item.ItemId = TEXT("longsword");
	Item.Name = TEXT("Hollis's Blade");
	Item.Bearer = Record.Heroes[0].Name;
	Item.CampaignId = Record.Id;
	Item.Story = TEXT("Carried out of the barrow");

	// The party is kept when the campaign ends: heroes as they ended, level, decks; a second campaign keeps its id.
	TMap<FName, TArray<FName>> Decks;
	Decks.Add(Data.Party.Heroes[0].TemplateId, { FName(TEXT("strike")), FName(TEXT("guard")) });
	Decks.Add(TEXT("nobody_in_the_party"), { FName(TEXT("strike")) });
	FSimPartyState Ended = Data.Party;
	Ended.Heroes[1].bDead = true;
	Ended.Heroes[0].Injuries = 2;
	const FSimSavedParty Kept = SimSave::MakeSavedParty(Record, Ended, 3, Decks);
	TestEqual(TEXT("a new party takes its campaign's id"), Kept.Id, Record.Id);
	TestEqual(TEXT("only its own heroes' decks"), Kept.CombatDecks.Num(), 1);
	TestTrue(TEXT("named for its heroes"), Kept.Name.Contains(Ended.Heroes[0].Name) && Kept.Name.Contains(TEXT(" and ")));
	TestTrue(TEXT("someone left to field"), Kept.CanReuse());
	Profile.SetParty(Kept);
	FSimCampaignRecord Second = Record;
	Second.Id = TEXT("00000000000000ff");
	Second.Outcome = ESimCampaignOutcome::Abandoned;
	const FSimSavedParty Later = SimSave::MakeSavedParty(Second, Ended, 4, Decks, Profile.FindParty(Kept.Id));
	TestTrue(TEXT("a reused party keeps its id and adds the campaign"), Later.Id == Kept.Id && Later.Campaigns.Num() == 2 && Later.Level == 4);
	Profile.SetParty(Later);
	TestEqual(TEXT("one party, not two"), Profile.Parties.Num(), 1);

	FString Json;
	SimSave::WriteProfile(Profile, Json);
	FSimProfile Read;
	Errors.Reset();
	TestTrue(TEXT("reads back"), SimSave::ReadProfile(Json, Read, Errors));
	FString Again;
	SimSave::WriteProfile(Read, Again);
	TestTrue(TEXT("round trip is exact"), Again == Json);
	const FSimCampaignRecord* Back = Read.FindRecord(Record.Id);
	TestTrue(TEXT("the record came back"), Back && Back->Outcome == ESimCampaignOutcome::Won && Back->Seed == 11 && Back->Heroes[1].DiedOnDay == 33
		&& Back->Deeds.Num() == 1 && Back->Deeds[0] == Record.Deeds[0]);
	TestTrue(TEXT("the legacy item came back"), Read.Legacy.Num() == 1 && Read.Legacy[0].Name == Item.Name && Read.Legacy[0].ItemId == Item.ItemId);
	TestTrue(TEXT("the unlock came back"), Read.IsUnlocked(TEXT("spine_hunt")));
	const FSimSavedParty* KeptBack = Read.FindParty(Kept.Id);
	TestTrue(TEXT("the kept party came back"), KeptBack && KeptBack->Party.Heroes.Num() == Ended.Heroes.Num() && KeptBack->Party.Heroes[1].bDead
		&& KeptBack->Party.Heroes[0].Injuries == 2 && KeptBack->Level == 4 && KeptBack->LastOutcome == ESimCampaignOutcome::Abandoned
		&& KeptBack->Party.Heroes[0].Personality.OrderIndependentCompareEqual(Ended.Heroes[0].Personality)
		&& KeptBack->Party.Heroes[0].Background == Ended.Heroes[0].Background && KeptBack->Party.Heroes[0].UtilityDeck == Ended.Heroes[0].UtilityDeck
		&& KeptBack->CombatDecks.FindRef(Ended.Heroes[0].TemplateId).Num() == 2);

	// A campaign save is not a profile.
	FString CampaignJson;
	FString Error;
	SimSave::WriteCampaign(Campaign, nullptr, 1, CampaignJson, Error);
	TArray<FString> WrongErrors;
	FSimProfile Wrong;
	TestFalse(TEXT("a campaign save is not a profile"), SimSave::ReadProfile(CampaignJson, Wrong, WrongErrors));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSimWorldDangerScaleTest, "Adventuring.Sim.World.DangerScale", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FSimWorldDangerScaleTest::RunTest(const FString& Parameters)
{
	FSaveTestData Data;
	if (!SaveTestLoad(*this, Data, false)) { return false; }
	const FSimWorldRules& Rules = Data.WorldRules;

	// Two tiers a level band, L1 to L20; the party's level adds danger everywhere.
	const int32 Expected[] = { 1, 1, 5, 5, 11, 11, 16, 16, 20, 20 };
	for (int32 Tier = 1; Tier <= 10; ++Tier)
	{
		TestEqual(FString::Printf(TEXT("tier %d's level"), Tier), Rules.LevelFor(Tier), Expected[Tier - 1]);
	}
	TestEqual(TEXT("L1 party adds nothing"), Rules.PartyDanger(1), 0);
	TestEqual(TEXT("L4 party adds nothing"), Rules.PartyDanger(4), 0);
	TestEqual(TEXT("L5 party: a band"), Rules.PartyDanger(5), 2);
	TestEqual(TEXT("L10 party: a band"), Rules.PartyDanger(10), 2);
	TestEqual(TEXT("L11 party: two bands"), Rules.PartyDanger(11), 4);
	TestEqual(TEXT("L16 party: three bands"), Rules.PartyDanger(16), 6);
	TestEqual(TEXT("L20 party: four bands"), Rules.PartyDanger(20), 8);
	TestTrue(TEXT("the doom drawing near adds danger"), Rules.DangerFromDoom > 0);

	// Every tier fields fights at its level, and every one is a real scenario.
	FSimRng Rng(77, 1);
	for (int32 Tier = 1; Tier <= Rules.MaxDanger; ++Tier)
	{
		for (int32 Draw = 0; Draw < 40; ++Draw)
		{
			const FName Scenario = SimWorld::PickHostile(Rules, Tier, Rng);
			if (!TestTrue(FString::Printf(TEXT("tier %d: '%s' is a scenario"), Tier, *Scenario.ToString()), Data.Content.FindScenario(Scenario) != nullptr)
				|| !TestEqual(FString::Printf(TEXT("tier %d: '%s' is at the tier's level"), Tier, *Scenario.ToString()),
					SimArea::ScenarioAtLevel(Scenario, Rules.LevelFor(Tier)), Scenario))
			{
				return false;
			}
		}
	}
	TestEqual(TEXT("a suffix swaps"), SimArea::ScenarioAtLevel(FName(TEXT("beast_pack_l5")), 20), FName(TEXT("beast_pack_l20")));
	TestEqual(TEXT("no suffix: as it was"), SimArea::ScenarioAtLevel(FName(TEXT("arena")), 20), FName(TEXT("arena")));

	int32 Rescaled = 0;
	for (uint64 Seed = 1; Seed <= 3; ++Seed)
	{
		FSimWorldCampaign Campaign;
		TArray<FString> Errors;
		Campaign.StoryRules = Data.StoryRules;
		if (!TestTrue(TEXT("starts"), Campaign.Start(Data.WorldRules, Data.AreaRules, Data.NpcRules, Seed, Errors))) { return false; }
		Campaign.SetSenses(SimArea::Senses(Data.Utility, Data.Sheets, Data.Party));
		FSimPartyState Party = Data.Party;

		// At the start: near zones L1, the far ones L5 at most (distance only).
		TestEqual(TEXT("the start zone is level 1"), Campaign.ZoneLevel(Campaign.World.Start), 1);
		int32 Highest = 0;
		for (const FSimWorldZone& Zone : Campaign.World.Zones)
		{
			Highest = FMath::Max(Highest, Campaign.ZoneLevel(Zone.Index));
		}
		TestTrue(TEXT("a new campaign tops out at level 5"), Highest <= 5);

		// Distance still counts as the party grows: at each band, near zones meet the party's band and far ones the next.
		const int32 Bands[] = { 5, 11, 16, 20 };
		for (const int32 Level : Bands)
		{
			Campaign.SetPartyLevel(Level);
			TestEqual(FString::Printf(TEXT("L%d party: the start zone is at the party's band"), Level), Campaign.ZoneLevel(Campaign.World.Start), Level);
			for (const FSimWorldZone& Zone : Campaign.World.Zones)
			{
				TestTrue(FString::Printf(TEXT("L%d party: %s is at or above it"), Level, *Zone.Name), Campaign.ZoneLevel(Zone.Index) >= Level);
			}
		}
		Campaign.SetPartyLevel(1);
		SaveTestPlay(Campaign, Party, Data, 1);
		if (Campaign.Phase == ESimCampaignPhase::Over)
		{
			continue;
		}

		// Level 11: areas the party comes back into or reaches are rescaled; their fights are real scenarios at the level.
		Campaign.SetPartyLevel(11);
		SaveTestPlay(Campaign, Party, Data, 2);
		for (const TPair<int32, FSimArea>& Pair : Campaign.Areas)
		{
			Rescaled += Pair.Value.Level >= 11 ? 1 : 0;
			for (const FSimAreaLocation& Location : Pair.Value.Locations)
			{
				for (const FName Scenario : { Location.WanderScenario, Location.FailScenario })
				{
					TestTrue(FString::Printf(TEXT("'%s' is a scenario"), *Scenario.ToString()), Scenario.IsNone() || Data.Content.FindScenario(Scenario) != nullptr);
					TestTrue(FString::Printf(TEXT("'%s' is at its area's level"), *Scenario.ToString()), Scenario.IsNone()
						|| SimArea::ScenarioAtLevel(Scenario, Pair.Value.Level) == Scenario);
				}
			}
		}
		const FSimArea* Here = Campaign.CurrentArea();
		TestTrue(TEXT("the area the party stands in is at its zone's level"), !Here || Campaign.Phase != ESimCampaignPhase::InArea
			|| Here->Level == Campaign.ZoneLevel(Campaign.Zone));

		// The danger level and each area's level come back from a save, and play goes on alike.
		FSimWorldCampaign Loaded;
		FSimPartyState LoadedParty;
		FString Json;
		if (!SaveTestRoundTrip(*this, Data, Campaign, Party, Loaded, LoadedParty, Json)) { return false; }
		TestEqual(TEXT("the danger level came back"), Loaded.DangerPartyLevel, 11);
		TestEqual(TEXT("progress danger came back"), Loaded.ProgressDanger(), Campaign.ProgressDanger());
		for (const TPair<int32, FSimArea>& Pair : Campaign.Areas)
		{
			const FSimArea* Other = Loaded.Areas.Find(Pair.Key);
			TestTrue(FString::Printf(TEXT("%s came back at level %d"), *Pair.Value.Name, Pair.Value.Level), Other && Other->Level == Pair.Value.Level);
		}
		SaveTestPlay(Campaign, Party, Data, 1);
		SaveTestPlay(Loaded, LoadedParty, Data, 1);
		FString A;
		FString B;
		FString Error;
		SimSave::WriteCampaign(Campaign, &Party, 3, A, Error);
		SimSave::WriteCampaign(Loaded, &LoadedParty, 3, B, Error);
		TestTrue(FString::Printf(TEXT("seed %llu: a loaded run plays on like the saved one"), Seed), A == B);
	}
	TestTrue(TEXT("some area was rescaled to level 11 or more"), Rescaled > 0);
	return true;
}

#endif
