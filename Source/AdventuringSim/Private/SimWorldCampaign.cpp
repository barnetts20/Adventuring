// Adventuring - headless rules core.

#include "SimWorldCampaign.h"

#include "SimContent.h"
#include "SimFormulas.h"
#include "SimSite.h"

namespace
{
	constexpr uint64 CampaignTravelStream = 302;
	constexpr uint64 CampaignAreaStream = 404;
	constexpr uint64 CampaignRestStream = 405;
	/** Named NPC placement; each zone's NPCs use this + 1 + the zone index, so visiting order never changes who lives where. */
	constexpr uint64 CampaignNpcStream = 5000;

	/** Hours a step in an area takes: walking to a location, an event, a search. A dungeon room takes DungeonRoomHours. */
	constexpr double AreaStepHours = 0.5;
	constexpr double DungeonRoomHours = 1.0;

	FString CampaignOutcomeText(const FSimAreaStep& Step, const FSimWorld& World)
	{
		switch (Step.Outcome)
		{
		case ESimAreaOutcome::Loot: return TEXT("something worth having comes of it");
		case ESimAreaOutcome::Rumor:
			return World.Zones.IsValidIndex(Step.Zone) ? FString::Printf(TEXT("you hear of %s"), *World.Zones[Step.Zone].Name)
				: FString(TEXT("you hear nothing you didn't know"));
		case ESimAreaOutcome::Blessing: return TEXT("a blessing: the party heals a little");
		case ESimAreaOutcome::Fight: return TEXT("it comes to blows");
		case ESimAreaOutcome::Harm: return TEXT("someone gets hurt");
		default: return TEXT("nothing comes of it");
		}
	}
}

const TCHAR* FSimWorldCampaign::SourceText(ESimFightSource Source)
{
	switch (Source)
	{
	case ESimFightSource::Travel: return TEXT("on the road");
	case ESimFightSource::CampAmbush: return TEXT("ambush at camp");
	case ESimFightSource::AreaEvent: return TEXT("trouble");
	case ESimFightSource::Wandering: return TEXT("wandering foes");
	case ESimFightSource::Dungeon: return TEXT("dungeon");
	case ESimFightSource::Npc: return TEXT("a talk gone wrong");
	default: return TEXT("fight");
	}
}

void FSimWorldCampaign::AddLog(const FString& Text, bool bHidden)
{
	FSimWorldLogEntry& Entry = Log.AddDefaulted_GetRef();
	Entry.Day = Clock.Day;
	Entry.Hour = Clock.Hour;
	Entry.Zone = Zone;
	Entry.Text = Text;
	Entry.bHidden = bHidden;
	++Revision;
}

void FSimWorldCampaign::SetSenses(const FSimPartySenses& InSenses)
{
	Senses = InSenses;
	PerceiveHere(false);
}

double FSimWorldCampaign::WalkHours() const
{
	return bSearchMode ? 2.0 * AreaStepHours : AreaStepHours;
}

FString FSimWorldCampaign::PerceiveHere(bool bSearch)
{
	const FSimArea* Area = CurrentArea();
	FSimZoneState* State = ZoneStates.Find(Zone);
	if (Phase == ESimCampaignPhase::Over || !Area || !State || !State->bEntered || !State->Locations.IsValidIndex(Location) || !Senses.IsSet())
	{
		return FString();
	}
	FSimLocationState& Here = State->Locations[Location];
	const FString& Where = Area->Locations[Location].Name;
	FString Found;
	int32 Spotted = 0;
	const auto Roll = [&](bool bAdvantage)
	{
		for (const FSimAreaStep& Step : SimArea::Perceive(World, Knowledge, *Area, Location, Senses, bAdvantage, AreaRng))
		{
			const FSimSense* Sense = Senses.Skills.Find(Step.Skill);
			const FString Who = Sense ? Sense->Name : FString(TEXT("Someone"));
			const int32 Modifier = Sense ? Sense->Modifier : 0;
			const FString Dice = FString::Printf(TEXT("%s, %d%% chance%s"), *Step.Skill.ToString(), SimFormulas::CheckPercent(Modifier, Step.DC),
				bAdvantage ? TEXT(", with advantage") : TEXT(""));
			const FString& Secret = World.Zones[Step.Zone].Name;
			if (Step.Kind == ESimAreaStepKind::SecretSpotted)
			{
				State->SecretsMissed.Remove(Step.Zone);
				State->SecretsSpotted.AddUnique(Step.Zone);
				const FString Line = FString::Printf(TEXT("%s %s a hidden way %s, at %s. It leads to %s"), *Who,
					bAdvantage ? TEXT("searches carefully and finds") : TEXT("notices"), *Step.Text, *Where, *Secret);
				AddLog(FString::Printf(TEXT("%s (%s)"), *Line, *Dice));
				AddStoryEvent(ESimStoryEventType::SecretFound, Line, NAME_None, INDEX_NONE, Step.Zone, { Who });
				Found += (Found.IsEmpty() ? TEXT("") : TEXT(". ")) + Line;
				++Spotted;
			}
			else
			{
				State->SecretsMissed.AddUnique(Step.Zone);
				AddLog(FString::Printf(TEXT("Missed%s: the hidden way %s, at %s, to %s (%s's %s)"), bAdvantage ? TEXT(" in a search") : TEXT(""),
					*Step.Text, *Where, *Secret, *Who, *Dice), true);
			}
		}
	};
	if (!Here.bPerceived)
	{
		Here.bPerceived = true;
		Roll(false);
	}
	if (bSearch && bSearchMode && !Here.bActiveSearched)
	{
		Here.bActiveSearched = true;
		const int32 Before = Spotted;
		Roll(true);
		// A careful search of the right place turns up a quest's clue, no roll needed (the Three Clue Rule: clues aren't gated on luck).
		TArray<FString> ClueLines;
		StoryOnSearch(ClueLines);
		for (const FString& Line : ClueLines)
		{
			AddLog(Line);
			Found += (Found.IsEmpty() ? TEXT("") : TEXT(". ")) + Line;
		}
		if (Spotted == Before && ClueLines.Num() == 0)
		{
			// The same words whether or not something was missed: a failed search gives nothing away.
			const FString Line = FString::Printf(TEXT("You search %s carefully and find nothing new"), *Where);
			AddLog(Line);
			Found += (Found.IsEmpty() ? TEXT("") : TEXT(". ")) + Line;
		}
	}
	return Found;
}

bool FSimWorldCampaign::SetSearchMode(bool bOn, FString& OutMessage)
{
	if (bSearchMode == bOn)
	{
		OutMessage = bOn ? TEXT("Already searching") : TEXT("Not searching");
		return false;
	}
	bSearchMode = bOn;
	++Revision;
	if (!bOn)
	{
		OutMessage = TEXT("Search mode off: back to a normal pace");
		return true;
	}
	OutMessage = TEXT("Search mode on: half pace, and a careful look at each place");
	const FSimZoneState* State = ZoneStates.Find(Zone);
	if (Phase == ESimCampaignPhase::InArea && State && State->Locations.IsValidIndex(Location) && !State->Locations[Location].bActiveSearched)
	{
		AdvanceHours(AreaStepHours);
		OutMessage += TEXT(". ") + PerceiveHere(true);
	}
	return true;
}

void FSimWorldCampaign::AdvanceHours(double Hours)
{
	const int32 DayBefore = Clock.Day;
	Clock.Hour += Hours;
	while (Clock.Hour >= 24.0)
	{
		Clock.Hour -= 24.0;
		Clock.Day++;
		StoryNewDay();
	}
	if (Clock.Day != DayBefore)
	{
		UpdateQuests();
	}
}

bool FSimWorldCampaign::Start(const FSimWorldRules& InRules, const FSimAreaRules& InAreaRules, uint64 Seed, TArray<FString>& OutErrors)
{
	return Start(InRules, InAreaRules, FSimNpcRules(), Seed, OutErrors);
}

bool FSimWorldCampaign::Start(const FSimWorldRules& InRules, const FSimAreaRules& InAreaRules, const FSimNpcRules& InNpcRules, uint64 Seed,
	TArray<FString>& OutErrors)
{
	return Start(InRules, InAreaRules, InNpcRules, FSimBuildingRules(), Seed, OutErrors);
}

bool FSimWorldCampaign::Start(const FSimWorldRules& InRules, const FSimAreaRules& InAreaRules, const FSimNpcRules& InNpcRules,
	const FSimBuildingRules& InBuildings, uint64 Seed, TArray<FString>& OutErrors)
{
	// The quests set before the start stay (the rest of the campaign starts fresh).
	FSimStoryRules KeptStory = MoveTemp(StoryRules);
	*this = FSimWorldCampaign();
	StoryRules = MoveTemp(KeptStory);
	Rules = InRules;
	AreaRules = InAreaRules;
	NpcRules = InNpcRules;
	Buildings = InBuildings;
	CampaignSeed = Seed;
	if (!SimWorld::Generate(Rules, Seed, World, OutErrors))
	{
		return false;
	}
	TravelRng.Seed(Seed, CampaignTravelStream);
	AreaRng.Seed(Seed, CampaignAreaStream);
	RestRng.Seed(Seed, CampaignRestStream);
	Knowledge = SimWorld::StartKnowledge(World);
	Clock.Day = 1;
	Clock.Hour = Rules.DayStartHour;
	if (NpcRules.IsLoaded())
	{
		// Named NPCs first: each in a zone of one of its kinds, at its place once that zone's area is built.
		FSimRng PlaceRng(Seed, CampaignNpcStream);
		for (const FSimNamedNpcDef& Def : NpcRules.Named)
		{
			TArray<int32> Candidates;
			for (const FSimWorldZone& Each : World.Zones)
			{
				if (!Each.bSecret && Def.Kinds.Contains(Each.Kind))
				{
					Candidates.Add(Each.Index);
				}
			}
			FSimNpc Npc = SimNpc::MakeNamed(NpcRules, Def, PlaceRng);
			if (Candidates.Num() == 0)
			{
				AddLog(FString::Printf(TEXT("%s has nowhere to live in this world"), *Def.Name), true);
				continue;
			}
			Npc.Zone = Candidates[PlaceRng.RangeInclusive(0, Candidates.Num() - 1)];
			// The generator's NPCs live where it cast them (the roll above still happens, so nobody else moves).
			Npc.Zone = World.Zones.IsValidIndex(Def.Zone) && Candidates.Contains(Def.Zone) ? Def.Zone : Npc.Zone;
			AddLog(FString::Printf(TEXT("%s lives in %s"), *Npc.Name, *World.Zones[Npc.Zone].Name), true);
			Npcs.Add(Npc);
		}
	}
	if (IsWalkable())
	{
		TArray<FString> BakeErrors;
		BakeLayouts(BakeErrors);
		for (const FString& Error : BakeErrors)
		{
			AddLog(TEXT("Error: ") + Error, true);
		}
	}
	StartStory();
	EnterZone(World.Start);
	return Areas.Contains(World.Start);
}

bool FSimWorldCampaign::BakeLayouts(TArray<FString>& OutErrors)
{
	if (!IsWalkable())
	{
		return false;
	}
	const double Began = FPlatformTime::Seconds();
	const int32 StartErrors = OutErrors.Num();
	int32 Cells = 0;
	for (const FSimWorldZone& Each : World.Zones)
	{
		if (const FSimZoneLayout* Built = LayoutOf(Each.Index, OutErrors))
		{
			Cells += Built->Cells.Num();
		}
	}
	BakeSeconds = FPlatformTime::Seconds() - Began;
	AddLog(FString::Printf(TEXT("Laid out %d zones (%d cells) in %.2fs"), Layouts.Num(), Cells, BakeSeconds), true);
	return OutErrors.Num() == StartErrors;
}

const FSimArea* FSimWorldCampaign::AreaOf(int32 ZoneIndex, TArray<FString>& OutErrors)
{
	if (const FSimArea* Found = Areas.Find(ZoneIndex))
	{
		return Found;
	}
	// Built at the zone's own danger (its distance, without warning signs: the same area whenever it's built), then
	// rescaled to the level of the moment, so a save rebuilds the same area and rescales it to the level it was at.
	FSimArea Area;
	if (!SimArea::Generate(AreaRules, Rules, World, ZoneIndex, Area, OutErrors, -Story.DangerShift(ZoneIndex)))
	{
		return nullptr;
	}
	SimArea::Rescale(AreaRules, Area, ZoneLevel(ZoneIndex));
	FSimZoneState& State = ZoneStates.FindOrAdd(ZoneIndex);
	State.Locations.SetNum(Area.Locations.Num());
	PopulateArea(ZoneIndex, Area);
	return &Areas.Add(ZoneIndex, Area);
}

int32 FSimWorldCampaign::ProgressDanger() const
{
	int32 Danger = Rules.PartyDanger(DangerPartyLevel);
	if (Rules.DangerFromDoom != 0)
	{
		for (const FSimClockState& State : Story.Clocks)
		{
			const FSimClockDef* Def = StoryRules.FindClock(State.Clock);
			if (Def && Def->bPrimary && !State.bStopped && Def->Segments > 0 && State.Filled * 2 >= Def->Segments)
			{
				Danger += Rules.DangerFromDoom;
				break;
			}
		}
	}
	return Danger;
}

int32 FSimWorldCampaign::ZoneDanger(int32 ZoneIndex) const
{
	const int32 Base = World.Zones.IsValidIndex(ZoneIndex) ? World.Zones[ZoneIndex].Danger : 1;
	return FMath::Clamp(Base + ProgressDanger(), 1, FMath::Max(1, Rules.MaxDanger));
}

int32 FSimWorldCampaign::ZoneLevel(int32 ZoneIndex) const
{
	return Rules.LevelFor(ZoneDanger(ZoneIndex));
}

bool FSimWorldCampaign::SetAreaLevel(int32 ZoneIndex, int32 Level)
{
	FSimArea* Area = Areas.Find(ZoneIndex);
	if (!Area)
	{
		return false;
	}
	SimArea::Rescale(AreaRules, *Area, Level);
	return true;
}

const FSimZoneLayout* FSimWorldCampaign::LayoutOf(int32 ZoneIndex, TArray<FString>& OutErrors)
{
	if (!IsWalkable())
	{
		return nullptr;
	}
	const FSimArea* Area = AreaOf(ZoneIndex, OutErrors);
	if (!Area)
	{
		return nullptr;
	}
	// Everyone in the zone at their place, tagged by role then archetype, so they find the spots drawn for them.
	TArray<FSimZoneNpcRequest> Requests;
	for (int32 Index = 0; Index < Npcs.Num(); ++Index)
	{
		const FSimNpc& Npc = Npcs[Index];
		if (Npc.Zone != ZoneIndex || Npc.Location == INDEX_NONE)
		{
			continue;
		}
		FSimZoneNpcRequest& Request = Requests.AddDefaulted_GetRef();
		Request.Key = Index;
		Request.Location = Npc.Location;
		if (!Npc.Role.IsEmpty())
		{
			Request.Tags.Add(FName(*Npc.Role));
		}
		if (!Npc.Archetype.IsNone())
		{
			Request.Tags.Add(Npc.Archetype);
		}
	}
	if (FSimZoneLayout* Found = Layouts.Find(ZoneIndex))
	{
		SimZoneLayout::PlaceNpcs(*Found, Requests, OutErrors);
		return Found;
	}
	// A layout that hit trouble is still kept (and the trouble logged), so the zone can be walked.
	FSimZoneLayout Built;
	SimZoneLayout::Generate(Buildings, World, *Area, Requests, Built, OutErrors);
	return &Layouts.Add(ZoneIndex, Built);
}

FIntVector FSimWorldCampaign::NpcCell(int32 NpcIndex) const
{
	const FSimZoneLayout* Found = Npcs.IsValidIndex(NpcIndex) ? Layouts.Find(Npcs[NpcIndex].Zone) : nullptr;
	const FSimZoneNpcPlacement* Placement = Found ? Found->FindNpc(NpcIndex) : nullptr;
	return Placement ? Placement->Cell : FIntVector::NoneValue;
}

FSimPos FSimWorldCampaign::NpcPos(int32 NpcIndex) const
{
	const FSimZoneLayout* Found = Npcs.IsValidIndex(NpcIndex) ? Layouts.Find(Npcs[NpcIndex].Zone) : nullptr;
	const FIntVector Cell = NpcCell(NpcIndex);
	return Cell == FIntVector::NoneValue || !Found ? FSimPos::Unset() : Found->PointOf(Cell);
}

double FSimWorldCampaign::PlannedWalkHours(const FSimPos& Point, int32 Level) const
{
	const FSimZoneLayout* Found = CurrentLayout();
	TArray<FSimZoneWaypoint> Walk;
	if (!Found || !PartyPos.IsSet() || !SimZoneLayout::FindWalk(*Found, PartyPos, PartyCell.Z, Point, Level, Walk))
	{
		return -1.0;
	}
	const double Search = bSearchMode ? 2.0 : 1.0;
	const double PerMetre = Buildings.HoursPerCell / SimGeo::TileSize;
	double Hours = 0.0;
	FSimPos At = PartyPos;
	int32 AtLevel = PartyCell.Z;
	for (const FSimZoneWaypoint& Way : Walk)
	{
		if (Way.Link != INDEX_NONE && Found->Links.IsValidIndex(Way.Link))
		{
			Hours += Buildings.HoursPerCell * Found->Links[Way.Link].Cost();
		}
		else
		{
			// The ground under each half metre of the leg.
			const FSimGrid* Ground = Found->GroundOf(AtLevel);
			const double Length = SimGeo::Distance(At, Way.Point);
			const int32 Stretches = FMath::Max(1, FMath::CeilToInt(Length / 0.5));
			for (int32 Index = 0; Index < Stretches; ++Index)
			{
				const FSimPos Mid = At + (Way.Point - At) * ((Index + 0.5) / Stretches);
				Hours += PerMetre * (Length / Stretches) * (Ground ? Ground->MoveMultiplierAt(Mid) : 1.0);
			}
		}
		At = Way.Point;
		AtLevel = Way.Level;
	}
	return Hours * Search;
}

double FSimWorldCampaign::LinkHours(int32 LinkIndex) const
{
	const FSimZoneLayout* Found = CurrentLayout();
	const double Climb = Found && Found->Links.IsValidIndex(LinkIndex) ? Found->Links[LinkIndex].Cost() : 2.0;
	return Buildings.HoursPerCell * Climb * (bSearchMode ? 2.0 : 1.0);
}

bool FSimWorldCampaign::IsLinkFound(int32 LinkIndex) const
{
	const FSimZoneLayout* Found = CurrentLayout();
	return Found && Found->Links.IsValidIndex(LinkIndex) && Found->Links[LinkIndex].IsUsable();
}

void FSimWorldCampaign::FindLink(int32 LinkIndex)
{
	FSimZoneLayout* Found = Layouts.Find(Zone);
	if (!Found || !Found->Links.IsValidIndex(LinkIndex))
	{
		return;
	}
	Found->Links[LinkIndex].bFound = true;
	ZoneStates.FindOrAdd(Zone).LinksFound.AddUnique(LinkIndex);
	if (Found->Links[LinkIndex].Kind == ESimZoneLinkKind::SecretDoor)
	{
		// A found secret door is a doorway now: its wall comes out of the ground.
		const int32 Level = Found->Links[LinkIndex].A.Z;
		SimZoneLayout::BuildGround(*Found, Level, Found->Grounds.FindOrAdd(Level));
	}
	++Revision;
}

bool FSimWorldCampaign::CanSave(FString& OutWhy) const
{
	switch (Phase)
	{
	case ESimCampaignPhase::Travelling:
		OutWhy = TEXT("The party is on the road; save once the journey stops");
		return false;
	case ESimCampaignPhase::InFight:
		OutWhy = TEXT("A fight is being played; save once it is over");
		return false;
	case ESimCampaignPhase::Over:
		OutWhy = TEXT("This campaign is over");
		return false;
	default:
		break;
	}
	if (World.Zones.Num() == 0)
	{
		OutWhy = TEXT("No campaign has started");
		return false;
	}
	OutWhy.Reset();
	return true;
}

void FSimWorldCampaign::RestoreFoundLinks()
{
	for (const TPair<int32, FSimZoneState>& Pair : ZoneStates)
	{
		FSimZoneLayout* Found = Layouts.Find(Pair.Key);
		if (!Found)
		{
			continue;
		}
		TSet<int32> Rebuild;
		for (const int32 LinkIndex : Pair.Value.LinksFound)
		{
			if (!Found->Links.IsValidIndex(LinkIndex) || Found->Links[LinkIndex].bFound)
			{
				continue;
			}
			Found->Links[LinkIndex].bFound = true;
			if (Found->Links[LinkIndex].Kind == ESimZoneLinkKind::SecretDoor)
			{
				Rebuild.Add(Found->Links[LinkIndex].A.Z);
			}
		}
		for (const int32 Level : Rebuild)
		{
			SimZoneLayout::BuildGround(*Found, Level, Found->Grounds.FindOrAdd(Level));
		}
	}
	++Revision;
}

FString FSimWorldCampaign::NoticeLinks(int32& OutFound)
{
	OutFound = 0;
	const FSimZoneLayout* Found = CurrentLayout();
	FSimZoneState* State = ZoneStates.Find(Zone);
	if (!Found || !State || !Senses.IsSet())
	{
		return FString();
	}
	static const TArray<FName> LookSkills = { FName(TEXT("perception")), FName(TEXT("investigation")) };
	static const TArray<FName> GroundSkills = { FName(TEXT("perception")), FName(TEXT("survival")) };
	FString Out;
	for (const int32 LinkIndex : Found->HiddenLinksNear(PartyPos, PartyCell.Z, Buildings.NoticeReach))
	{
		const FSimZoneLink& Link = Found->Links[LinkIndex];
		const bool bFirst = !State->LinksRolled.Contains(LinkIndex);
		const bool bSearch = bSearchMode && !State->LinksSearched.Contains(LinkIndex);
		if (Link.bFound || (!bFirst && !bSearch))
		{
			continue;
		}
		State->LinksRolled.AddUnique(LinkIndex);
		if (bSearch)
		{
			State->LinksSearched.AddUnique(LinkIndex);
		}
		FName Skill;
		const FSimSense Sense = Senses.BestFor(Link.Kind == ESimZoneLinkKind::Sinkhole ? GroundSkills : LookSkills, Skill);
		if (Sense.Hero == INDEX_NONE)
		{
			continue;
		}
		const int32 First = AreaRng.RollPercent();
		const int32 Roll = bSearch ? FMath::Max(First, AreaRng.RollPercent()) : First;
		const bool bSpotted = SimFormulas::CheckPasses(Roll, Sense.Modifier, Link.DC);
		const FString Dice = FString::Printf(TEXT("%s, %d%% chance%s"), *Skill.ToString(), SimFormulas::CheckPercent(Sense.Modifier, Link.DC), bSearch ? TEXT(", with advantage") : TEXT(""));
		const FString What = SimZoneEnums::ToString(Link.Kind);
		if (bSpotted)
		{
			FindLink(LinkIndex);
			++OutFound;
			AddStoryEvent(ESimStoryEventType::SecretFound, FString::Printf(TEXT("%s found a %s"), *Sense.Name, *What), NAME_None, INDEX_NONE, LinkIndex,
				{ Sense.Name });
			const FString Line = FString::Printf(TEXT("%s %s a %s%s"), *Sense.Name, bSearch ? TEXT("searches and finds") : TEXT("notices"), *What,
				Link.Kind == ESimZoneLinkKind::Sinkhole ? TEXT(": the ground here is hollow") : TEXT(""));
			AddLog(FString::Printf(TEXT("%s (%s)"), *Line, *Dice));
			Out += (Out.IsEmpty() ? TEXT("") : TEXT(". ")) + Line;
		}
		else
		{
			AddLog(FString::Printf(TEXT("Missed%s: a %s nearby (%s's %s)"), bSearch ? TEXT(" in a search") : TEXT(""), *What, *Sense.Name, *Dice), true);
		}
	}
	return Out;
}

void FSimWorldCampaign::PlaceParty(const FIntVector& Cell)
{
	PartyCell = Cell;
	const FSimZoneLayout* Found = Layouts.Find(Zone);
	PartyPos = Found ? Found->PointOf(Cell) : SimZoneLayout::PlanCentre(Cell);
}

void FSimWorldCampaign::RememberSpot()
{
	FSimZoneState& State = ZoneStates.FindOrAdd(Zone);
	State.LastCell = PartyCell;
	State.LastPos = PartyPos;
}

FSimWalkStep FSimWorldCampaign::TakeLink(int32 LinkIndex)
{
	FSimWalkStep Step;
	FSimZoneLayout* Found = Layouts.Find(Zone);
	if (Phase != ESimCampaignPhase::InArea || !Found || !Found->Links.IsValidIndex(LinkIndex))
	{
		Step.Message = TEXT("Can't go there");
		return Step;
	}
	const FSimZoneLink& Link = Found->Links[LinkIndex];
	const FIntVector Near = Link.A.Z == PartyCell.Z && SimGeo::Distance(PartyPos, Found->PointOf(Link.A)) <= SimZoneLayout::LinkReach ? Link.A
		: (Link.B.Z == PartyCell.Z && SimGeo::Distance(PartyPos, Found->PointOf(Link.B)) <= SimZoneLayout::LinkReach ? Link.B : FIntVector::NoneValue);
	const FIntVector Far = Near == FIntVector::NoneValue ? Near : Link.OtherEnd(Near);
	if (Far == FIntVector::NoneValue || !Link.IsUsable() || !SimZoneLayout::CanStep(*Found, Near, Far))
	{
		Step.Message = TEXT("Can't go there");
		return Step;
	}
	AdvanceHours(LinkHours(LinkIndex));
	Step.Link = LinkIndex;
	Step.Message = FString::Printf(TEXT("%s the %s"), Far.Z > Near.Z ? TEXT("Up") : TEXT("Down"), SimZoneEnums::ToString(Link.Kind));
	PlaceParty(Far);
	EnterCell(*Found, Step);
	return Step;
}

FSimWalkStep FSimWorldCampaign::WalkTo(const FSimPos& Point)
{
	FSimWalkStep Step;
	FSimZoneLayout* Found = Layouts.Find(Zone);
	const int32 Level = PartyCell.Z;
	if (Phase != ESimCampaignPhase::InArea || !Found || !PartyPos.IsSet() || !Found->InBounds(Found->CellOf(Point, Level))
		|| !SimZoneLayout::CanWalk(*Found, Level, PartyPos, Point))
	{
		Step.Message = TEXT("Can't go there");
		return Step;
	}
	// Along the line in short stretches: the time by the metres (and the ground), and each new cell as it is entered.
	const FSimPos From = PartyPos;
	const double Length = SimGeo::Distance(From, Point);
	const int32 Stretches = FMath::Max(1, FMath::CeilToInt(Length / 0.25));
	const FSimGrid* Ground = Found->GroundOf(Level);
	const double PerMetre = Buildings.HoursPerCell / SimGeo::TileSize * (bSearchMode ? 2.0 : 1.0);
	for (int32 Index = 1; Index <= Stretches; ++Index)
	{
		const FSimPos There = From + (Point - From) * (static_cast<double>(Index) / Stretches);
		const FSimPos Mid = (PartyPos + There) * 0.5;
		AdvanceHours(PerMetre * SimGeo::Distance(PartyPos, There) * (Ground ? Ground->MoveMultiplierAt(Mid) : 1.0));
		PartyPos = There;
		const FIntVector Cell = Found->CellOf(There, Level);
		if (Cell != PartyCell)
		{
			PartyCell = Cell;
			EnterCell(*Found, Step);
			if (Step.bStop || Step.bFell)
			{
				break;
			}
		}
	}
	Step.bMoved = true;
	RememberSpot();
	++Revision;
	return Step;
}

void FSimWorldCampaign::EnterCell(FSimZoneLayout& Layout, FSimWalkStep& Step)
{
	FSimZoneLayout* Found = &Layout;
	const FIntVector Cell = PartyCell;
	// A sinkhole underfoot: down the party goes (climbing down on purpose if it knew).
	const int32 Under = Found->LinkAtCell(Cell);
	if (Under != INDEX_NONE && Found->Links[Under].Kind == ESimZoneLinkKind::Sinkhole && Found->Links[Under].A == Cell)
	{
		const bool bKnew = Found->Links[Under].bFound;
		FindLink(Under);
		PlaceParty(Found->Links[Under].B);
		AdvanceHours(LinkHours(Under));
		Step.bFell = true;
		Step.Link = Under;
		Step.Message = bKnew ? FString(TEXT("You climb down into the sinkhole")) : FString(TEXT("The ground gives way: you fall through a sinkhole to the level below"));
		AddLog(Step.Message);
	}
	RememberSpot();
	Step.bMoved = true;
	++Revision;
	if (TalkNpc != INDEX_NONE && !NpcsHere().Contains(TalkNpc))
	{
		EndTalk();
	}
	const auto Add = [&Step](const FString& Text)
	{
		if (!Text.IsEmpty())
		{
			Step.Message += (Step.Message.IsEmpty() ? TEXT("") : TEXT(". ")) + Text;
		}
	};
	const int32 Place = Found->LocationAt(PartyCell);
	if (Place != INDEX_NONE && Place != Location)
	{
		EndTalk();
		FString Arrived;
		ArriveAt(Place, true, Arrived);
		Add(Arrived);
		Step.bArrived = true;
	}
	const int32 EntryIndex = Found->EntryAt(PartyCell);
	if (EntryIndex != INDEX_NONE)
	{
		const FSimZoneEntry& Way = Found->Entries[EntryIndex];
		if (!Way.bHidden || Knowledge.IsKnown(Way.To))
		{
			Step.Entry = EntryIndex;
			FString Words = DescribeWay(Way);
			Words[0] = FChar::ToUpper(Words[0]);
			Add(Words);
		}
	}
	Add(NoticeLinks(Step.Found));
	Step.bStop = Step.bStop || Phase != ESimCampaignPhase::InArea || Step.bFell;
}

bool FSimWorldCampaign::LeaveBy(int32 EntryIndex, FString& OutMessage)
{
	const FSimZoneLayout* Found = CurrentLayout();
	if (Phase != ESimCampaignPhase::InArea || !Found || !Found->Entries.IsValidIndex(EntryIndex))
	{
		OutMessage = TEXT("Not now");
		return false;
	}
	const FSimZoneEntry& Way = Found->Entries[EntryIndex];
	if (!Way.Cells.Contains(PartyCell))
	{
		OutMessage = TEXT("Walk to it first");
		return false;
	}
	if (Way.bHidden && !Knowledge.IsKnown(Way.To))
	{
		OutMessage = TEXT("There's no way out here");
		return false;
	}
	EndTalk();
	if (Way.bTransition && World.Zones.IsValidIndex(Way.To))
	{
		// Straight through into the other zone, at its matching way: no trip across the map.
		const int32 From = Zone;
		const int32 Route = Way.Route != INDEX_NONE ? Way.Route : World.FindRoute(Zone, Way.To);
		AdvanceHours(World.Routes.IsValidIndex(Route) ? FMath::Clamp(World.Routes[Route].Hours, 0.1, 1.0) : 0.25);
		if (Knowledge.Routes.IsValidIndex(Route))
		{
			Knowledge.Routes[Route] = true;
		}
		SimWorld::Visit(World, Knowledge, Way.To);
		OutMessage = TEXT("Through ") + DescribeWay(Way);
		AddLog(OutMessage);
		CameFrom = From;
		EnterZone(Way.To);
		return Phase == ESimCampaignPhase::InArea && Zone == Way.To;
	}
	SetPhase(ESimCampaignPhase::OnMap);
	OutMessage = FString::Printf(TEXT("Left %s by %s"), CurrentArea() ? *CurrentArea()->Name : TEXT("the area"), *DescribeWay(Way));
	AddLog(OutMessage);
	return true;
}

FString FSimWorldCampaign::DescribeWay(const FSimZoneEntry& Way) const
{
	const FString To = World.Zones.IsValidIndex(Way.To) ? World.Zones[Way.To].Name : FString(TEXT("the wider world"));
	const int32 Route = Way.Route != INDEX_NONE ? Way.Route : World.FindRoute(Zone, Way.To);
	if (World.Routes.IsValidIndex(Route) && World.Routes[Route].Kind == ESimRouteKind::Gate)
	{
		return TEXT("the gate to ") + To;
	}
	if (Way.bHidden)
	{
		return TEXT("the hidden way to ") + To;
	}
	return (Way.bTransition ? TEXT("the way back to ") : TEXT("the road to ")) + To;
}

void FSimWorldCampaign::EnterZone(int32 ZoneIndex)
{
	TArray<FString> Errors;
	if (!AreaOf(ZoneIndex, Errors))
	{
		for (const FString& Error : Errors)
		{
			AddLog(TEXT("Error: ") + Error);
		}
		return;
	}
	Zone = ZoneIndex;
	Location = 0;
	SetPhase(ESimCampaignPhase::InArea);
	FSimZoneState& State = ZoneStates.FindOrAdd(ZoneIndex);
	const bool bFirst = !State.bEntered;
	// Danger moves with the campaign: back in a zone, its fights are at its level now (a dungeon keeps the level it was built at).
	FSimArea& Here = Areas[ZoneIndex];
	const int32 WasLevel = Here.Level;
	if (SimArea::Rescale(AreaRules, Here, ZoneLevel(ZoneIndex)) && !bFirst)
	{
		AddLog(FString::Printf(TEXT("%s is %s than when you left it: level %d now (was %d)"), *Here.Name,
			Here.Level > WasLevel ? TEXT("more dangerous") : TEXT("quieter"), Here.Level, WasLevel));
	}
	State.bEntered = true;
	State.Locations[0].bVisited = true;
	const FSimArea& Area = Areas[ZoneIndex];
	AddLog(FString::Printf(TEXT("%s %s (%s, danger %d, level %d) by %s"), bFirst ? TEXT("Entered") : TEXT("Back in"), *Area.Name, *Area.Kind.ToString(),
		ZoneDanger(ZoneIndex), Area.Level, *Area.Locations[0].Name));
	if (bFirst)
	{
		AddStoryEvent(ESimStoryEventType::ZoneEntered, Area.Name, NAME_None, INDEX_NONE, ZoneIndex);
	}
	if (IsWalkable())
	{
		// On the road the party came in by, else where it last stood, else the main way in.
		TArray<FString> LayoutErrors;
		const FSimZoneLayout* Built = LayoutOf(ZoneIndex, LayoutErrors);
		for (const FString& Error : LayoutErrors)
		{
			AddLog(TEXT("Error: ") + Error, true);
		}
		FSimZoneState& Again = ZoneStates.FindOrAdd(ZoneIndex);
		if (Built && Built->Cells.Num() > 0)
		{
			FIntVector Arrive = Again.LastCell;
			const int32 RoadIn = CameFrom != INDEX_NONE ? Built->EntryFor(World.FindRoute(ZoneIndex, CameFrom)) : INDEX_NONE;
			if (RoadIn != INDEX_NONE)
			{
				Arrive = Built->Entries[RoadIn].Cell;
			}
			if (!Built->InBounds(Arrive))
			{
				const FSimZoneEntry* Main = Built->Entries.FindByPredicate([](const FSimZoneEntry& Entry) { return Entry.bMain; });
				Arrive = Main ? Main->Cell : FIntVector(Built->GroundWidth() / 2, Built->Height - 1, 0);
			}
			PlaceParty(Built->IsWalkable(Arrive) ? Arrive : SimZoneLayout::NearestWalkable(*Built, Arrive));
			// Back where it last stood: the very point, not just that cell's middle.
			if (RoadIn == INDEX_NONE && PartyCell == Again.LastCell && Again.LastPos.IsSet()
				&& Built->CellOf(Again.LastPos, PartyCell.Z) == PartyCell && SimZoneLayout::CanStand(*Built, PartyCell.Z, Again.LastPos))
			{
				PartyPos = Again.LastPos;
			}
			RememberSpot();
			const int32 ArrivalPlace = Built->LocationAt(PartyCell);
			if (ArrivalPlace > 0 && Again.Locations.IsValidIndex(ArrivalPlace))
			{
				Location = ArrivalPlace;
				Again.Locations[ArrivalPlace].bVisited = true;
			}
		}
	}
	CameFrom = INDEX_NONE;
	if (World.Zones[ZoneIndex].bSecret)
	{
		// Through a hidden way: whoever guards it is found out.
		for (const FSimNpc& Npc : Npcs)
		{
			if (Npc.bGuardsSecret && Npc.Zone == World.Zones[ZoneIndex].Host && !Npc.ExposedFlag.IsNone() && !StoryFlags.Contains(Npc.ExposedFlag))
			{
				AddLog(FString::Printf(TEXT("This is what %s has been hiding"), *Npc.Name));
				SetStoryFlag(Npc.ExposedFlag);
			}
		}
	}
	PerceiveHere(false);
	StoryNotify(ESimObjectiveKind::Reach, ZoneIndex);
	UpdateQuests();
}

// ---- In an area ----

bool FSimWorldCampaign::GoTo(int32 LocationIndex, FString& OutMessage)
{
	const FSimArea* Area = CurrentArea();
	FSimZoneState* State = ZoneStates.Find(Zone);
	if (Phase != ESimCampaignPhase::InArea || !Area || !State || !Area->Locations.IsValidIndex(LocationIndex))
	{
		OutMessage = TEXT("Not here");
		return false;
	}
	const bool bMoved = LocationIndex != Location;
	if (bMoved)
	{
		EndTalk();
		const FSimZoneLayout* Walked = IsWalkable() ? CurrentLayout() : nullptr;
		const int32 LotIndex = Walked ? Walked->LotOf(LocationIndex) : INDEX_NONE;
		if (LotIndex != INDEX_NONE)
		{
			// Walk there: the time goes by the metres walked, and the party stands at its door.
			const FSimZoneLot& Lot = Walked->Lots[LotIndex];
			const FIntPoint Middle = Lot.Min + Lot.Size / 2;
			const FIntVector Target = Lot.Front.X != INDEX_NONE ? Lot.Front : SimZoneLayout::NearestWalkable(*Walked, FIntVector(Middle.X, Middle.Y, 0));
			const double Hours = PlannedWalkHours(Walked->PointOf(Target), Target.Z);
			AdvanceHours(Hours >= 0.0 ? Hours : WalkHours());
			PlaceParty(Target);
			RememberSpot();
		}
		else
		{
			AdvanceHours(WalkHours());
		}
	}
	ArriveAt(LocationIndex, bMoved, OutMessage);
	return true;
}

void FSimWorldCampaign::ArriveAt(int32 LocationIndex, bool bMoved, FString& OutMessage)
{
	const FSimArea* Area = CurrentArea();
	FSimZoneState* State = ZoneStates.Find(Zone);
	if (!Area || !State || !Area->Locations.IsValidIndex(LocationIndex) || !State->Locations.IsValidIndex(LocationIndex))
	{
		return;
	}
	const FSimAreaLocation& Where = Area->Locations[LocationIndex];
	FSimLocationState& LocationState = State->Locations[LocationIndex];
	Location = LocationIndex;
	OutMessage = FString::Printf(TEXT("%s [%s]"), *Where.Name, SimAreaEnums::ToString(Where.Role));
	if (!LocationState.bVisited)
	{
		LocationState.bVisited = true;
		for (const FSimAreaNpc& Npc : Where.Npcs)
		{
			OutMessage += FString::Printf(TEXT(". %s the %s is here (%s)"), *Npc.Name, *Npc.Role, *Npc.Disposition.ToString());
		}
	}
	if (!Where.Event.IsNone() && !LocationState.bEventDone)
	{
		OutMessage += FString::Printf(TEXT(". %s"), *Where.EventText);
	}
	for (const FSimAreaSecret& Secret : Where.Secrets)
	{
		if (Knowledge.IsKnown(Secret.Zone))
		{
			OutMessage += FString::Printf(TEXT(". The hidden way to %s is here, %s"), *World.Zones[Secret.Zone].Name, *Secret.Text);
		}
	}
	if (Where.Role == ESimLocationRole::Site)
	{
		OutMessage += State->bDungeonDone ? FString(TEXT(". The dungeon lies quiet: cleared")) : FString::Printf(TEXT(". The way into %s"), *Where.SiteTemplate.ToString());
	}
	AddLog(OutMessage);
	// Perception: the free roll on the first visit; in search mode, a careful look when the party walks in.
	const FString Found = PerceiveHere(bMoved);
	if (!Found.IsEmpty())
	{
		OutMessage += TEXT(". ") + Found;
	}
	if (!Where.WanderScenario.IsNone() && !LocationState.bWanderDone)
	{
		LocationState.bWanderDone = true;
		SetPending(Where.WanderScenario, ESimFightSource::Wandering, FString::Printf(TEXT("Something finds you at %s"), *Where.Name));
	}
}

bool FSimWorldCampaign::TakeOnEvent(const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party,
	const FSimCampaignRules& PartyRules, FString& OutMessage)
{
	const FSimArea* Area = CurrentArea();
	FSimZoneState* State = ZoneStates.Find(Zone);
	if (Phase != ESimCampaignPhase::InArea || !Area || !State || State->Locations[Location].bEventDone || Area->Locations[Location].Event.IsNone())
	{
		OutMessage = TEXT("Nothing to take on here");
		return false;
	}
	FSimAreaExploreOptions Options;
	Options.Rules = PartyRules;
	FSimAreaStep Step;
	if (!SimArea::ResolveEvent(World, Knowledge, *Area, Location, Utility, Sheets, Party, Options, AreaRng, Step))
	{
		OutMessage = TEXT("Nothing to take on here");
		return false;
	}
	State->Locations[Location].bEventDone = true;
	AdvanceHours(AreaStepHours);
	OutMessage = FString::Printf(TEXT("%s: %s by %d, %s"), *Step.Text, Step.Kind == ESimAreaStepKind::EventPassed ? TEXT("passed") : TEXT("failed"),
		FMath::Abs(Step.Margin), *CampaignOutcomeText(Step, World));
	AddLog(OutMessage);
	if (Step.Kind != ESimAreaStepKind::EventPassed && FMath::Abs(Step.Margin) >= BadFailMargin)
	{
		AddStoryEvent(ESimStoryEventType::CheckFailedBadly, Step.Text, NAME_None, INDEX_NONE, -FMath::Abs(Step.Margin));
	}
	if (!Step.Scenario.IsNone())
	{
		SetPending(Step.Scenario, ESimFightSource::AreaEvent, Step.Text);
	}
	return true;
}

bool FSimWorldCampaign::EnterDungeon(const FSimContent& Content, const FSimSiteTemplates& Sites, FString& OutMessage)
{
	const FSimArea* Area = CurrentArea();
	FSimZoneState* State = ZoneStates.Find(Zone);
	if (Phase != ESimCampaignPhase::InArea || !Area || !State || Area->Locations[Location].Role != ESimLocationRole::Site)
	{
		OutMessage = TEXT("There's no dungeon here");
		return false;
	}
	if (State->bDungeonDone)
	{
		OutMessage = TEXT("The dungeon is cleared");
		return false;
	}
	if (!State->bDungeonBuilt)
	{
		const FSimAreaLocation& Site = Area->Locations[Location];
		const FSimSiteTemplate* Template = Sites.Find(Site.SiteTemplate);
		FSimSite Dungeon;
		TArray<FString> Errors;
		if (!Template || !SimSite::Generate(Content, *Template, Area->Level, Site.SiteSeed, Dungeon, Errors))
		{
			OutMessage = FString::Printf(TEXT("The dungeon '%s' failed to build%s"), *Site.SiteTemplate.ToString(), Errors.Num() > 0 ? *(TEXT(": ") + Errors[0]) : TEXT(""));
			return false;
		}
		// Its fights by depth, the boss last: the greybox plays a dungeon as its run of fights (doors, traps and loot are the sim's for now).
		TArray<FSimSiteRoom> Rooms;
		for (const FSimSiteRoom& Room : Dungeon.Rooms)
		{
			if (!Room.Scenario.IsNone())
			{
				Rooms.Add(Room);
			}
		}
		Rooms.StableSort([](const FSimSiteRoom& A, const FSimSiteRoom& B)
		{
			const bool bBossA = A.Role == ESimRoomRole::Boss;
			const bool bBossB = B.Role == ESimRoomRole::Boss;
			return bBossA != bBossB ? bBossB : A.Depth < B.Depth;
		});
		for (const FSimSiteRoom& Room : Rooms)
		{
			State->DungeonFights.Add(Room.Scenario);
			State->DungeonRooms.Add(FString::Printf(TEXT("%s room, depth %d"), SimSite::ToString(Room.Role), Room.Depth));
		}
		State->bDungeonBuilt = true;
		AddLog(FString::Printf(TEXT("Into %s: %d fights deep, the last a boss"), *Template->Name, State->DungeonFights.Num()));
	}
	if (State->DungeonCleared >= State->DungeonFights.Num())
	{
		State->bDungeonDone = true;
		OutMessage = TEXT("The dungeon is cleared");
		return false;
	}
	const int32 Room = State->DungeonCleared;
	AdvanceHours(DungeonRoomHours);
	OutMessage = FString::Printf(TEXT("Dungeon fight %d of %d: %s"), Room + 1, State->DungeonFights.Num(), *State->DungeonRooms[Room]);
	SetPending(State->DungeonFights[Room], ESimFightSource::Dungeon, OutMessage);
	return true;
}

bool FSimWorldCampaign::LeaveArea(FString& OutMessage)
{
	if (Phase != ESimCampaignPhase::InArea)
	{
		OutMessage = TEXT("Not now");
		return false;
	}
	const FSimArea* Area = CurrentArea();
	EndTalk();
	const FSimZoneLayout* Walked = IsWalkable() ? CurrentLayout() : nullptr;
	if (Walked)
	{
		// Walk out by the main road, unless already on a way out.
		const FSimZoneEntry* Main = Walked->Entries.FindByPredicate([](const FSimZoneEntry& Entry) { return Entry.bMain; });
		const double Hours = Main && Walked->EntryAt(PartyCell) == INDEX_NONE ? PlannedWalkHours(Walked->PointOf(Main->Cell), Main->Cell.Z) : -1.0;
		if (Hours >= 0.0)
		{
			AdvanceHours(Hours);
			PlaceParty(Main->Cell);
			RememberSpot();
		}
	}
	else if (Location != 0)
	{
		AdvanceHours(WalkHours());
	}
	Location = 0;
	SetPhase(ESimCampaignPhase::OnMap);
	OutMessage = FString::Printf(TEXT("Left %s by %s"), Area ? *Area->Name : TEXT("the area"), Area ? *Area->Locations[0].Name : TEXT("the exit"));
	AddLog(OutMessage);
	return true;
}

bool FSimWorldCampaign::ReturnToArea(FString& OutMessage)
{
	if (Phase != ESimCampaignPhase::OnMap)
	{
		OutMessage = TEXT("Not now");
		return false;
	}
	EnterZone(Zone);
	OutMessage = TEXT("Back into the area");
	return true;
}

bool FSimWorldCampaign::IsSafeRest() const
{
	const FSimArea* Area = CurrentArea();
	if (!Area || Phase != ESimCampaignPhase::InArea)
	{
		return false;
	}
	const ESimLocationRole Role = Area->Locations[Location].Role;
	return Role == ESimLocationRole::Rest || Role == ESimLocationRole::Temple || Area->Kind == FName(TEXT("camp"));
}

bool FSimWorldCampaign::LongRest(FSimPartyState& Party, const FSimCampaignRules& PartyRules, FString& OutMessage)
{
	if (Phase != ESimCampaignPhase::InArea && Phase != ESimCampaignPhase::OnMap)
	{
		OutMessage = TEXT("Not now");
		return false;
	}
	EndTalk();
	RestTheNight(Party, PartyRules, IsSafeRest(), OutMessage);
	return true;
}

void FSimWorldCampaign::RestTheNight(FSimPartyState& Party, const FSimCampaignRules& PartyRules, bool bSafe, FString& OutMessage)
{
	const bool bNewDay = Clock.Hour >= Rules.DayStartHour;
	if (bNewDay)
	{
		Clock.Day++;
	}
	Clock.Hour = Rules.DayStartHour;
	SimCampaign::Camp(Party, PartyRules);
	OutMessage = FString::Printf(TEXT("A night's rest%s: day %d begins, HP and cards restored"), bSafe ? TEXT(" in safety") : TEXT(" in the open"), Clock.Day);
	AddLog(OutMessage);
	AddStoryEvent(ESimStoryEventType::LongRest, OutMessage, NAME_None, INDEX_NONE, bSafe ? 1 : 0);
	if (bNewDay)
	{
		StoryNewDay();
	}
	StoryOnRest();
	UpdateQuests();
	if (!bSafe && RestRng.RangeInclusive(1, 100) <= Rules.CampAmbushPercent)
	{
		const FName Scenario = SimWorld::PickHostile(Rules, ZoneDanger(Zone), RestRng);
		if (!Scenario.IsNone())
		{
			SetPending(Scenario, ESimFightSource::CampAmbush, TEXT("Attacked in the night"));
		}
	}
}

// ---- Travel ----

FSimTravelPlan FSimWorldCampaign::PlanTo(int32 Destination) const
{
	if (Destination == Zone)
	{
		FSimTravelPlan Here;
		Here.Error = TEXT("The party is already here");
		return Here;
	}
	return SimWorld::PlanTravel(World, Knowledge, Zone, Destination);
}

bool FSimWorldCampaign::SetOut(int32 Destination, FString& OutMessage)
{
	if (Phase != ESimCampaignPhase::OnMap)
	{
		OutMessage = Phase == ESimCampaignPhase::InArea ? TEXT("Leave the area first") : TEXT("Not now");
		return false;
	}
	Plan = PlanTo(Destination);
	if (Plan.Path.Num() == 0)
	{
		OutMessage = Plan.Error;
		return false;
	}
	double Hours = 0.0;
	for (int32 Step = 0; Step + 1 < Plan.Path.Num(); ++Step)
	{
		Hours += World.Routes[World.FindRoute(Plan.Path[Step], Plan.Path[Step + 1])].Hours;
	}
	OutMessage = FString::Printf(TEXT("Set out for %s: %.1f hours on the road"), *World.Zones[Destination].Name, Hours);
	AddLog(OutMessage);
	PlayChunk();
	return true;
}

void FSimWorldCampaign::PlayChunk()
{
	Chunk = FSimTravelChunk();
	Chunk.StartPlan = Plan;
	Chunk.KnowledgeBefore = Knowledge;
	Chunk.ClockBefore = Clock;
	Chunk.Result = SimWorld::ContinueTravel(Rules, World, Knowledge, Clock, Plan, TravelRng, true, ProgressDanger());

	// Where each event sits in the chunk's hours: the legs before its route, plus how far along its route it is.
	const TArray<int32>& Path = Chunk.StartPlan.Path;
	int32 Leg = Chunk.StartPlan.Leg;
	double LegStart = -Chunk.StartPlan.LegHoursDone;
	double Last = 0.0;
	for (const FSimTravelEvent& Event : Chunk.Result.Events)
	{
		while (Leg + 1 < Path.Num() - 1 && World.FindRoute(Path[Leg], Path[Leg + 1]) != Event.Route)
		{
			LegStart += World.Routes[World.FindRoute(Path[Leg], Path[Leg + 1])].Hours;
			++Leg;
		}
		const double RouteHours = World.Routes.IsValidIndex(Event.Route) ? World.Routes[Event.Route].Hours : 0.0;
		Last = FMath::Max(Last, LegStart + Event.Along * RouteHours);
		Chunk.EventHours.Add(Last);
	}
	SetPhase(ESimCampaignPhase::Travelling);
	bJourneyPaused = false;
	++Revision;
}

FSimWorldPoint FSimWorldCampaign::RoutePoint(int32 RouteIndex, int32 FromZone, double Fraction) const
{
	if (!World.Routes.IsValidIndex(RouteIndex))
	{
		return World.Zones.IsValidIndex(FromZone) ? World.Zones[FromZone].Position : FSimWorldPoint();
	}
	const FSimWorldRoute& Route = World.Routes[RouteIndex];
	const double T = FMath::Clamp(FromZone == Route.A ? Fraction : 1.0 - Fraction, 0.0, 1.0);
	double Total = 0.0;
	for (int32 Index = 0; Index + 1 < Route.Points.Num(); ++Index)
	{
		Total += FMath::Sqrt(FMath::Square(Route.Points[Index + 1].X - Route.Points[Index].X) + FMath::Square(Route.Points[Index + 1].Y - Route.Points[Index].Y));
	}
	double Left = T * Total;
	for (int32 Index = 0; Index + 1 < Route.Points.Num(); ++Index)
	{
		const FSimWorldPoint& P = Route.Points[Index];
		const FSimWorldPoint& Q = Route.Points[Index + 1];
		const double Length = FMath::Sqrt(FMath::Square(Q.X - P.X) + FMath::Square(Q.Y - P.Y));
		if (Left <= Length || Index + 2 == Route.Points.Num())
		{
			const double U = Length > 0.0 ? FMath::Clamp(Left / Length, 0.0, 1.0) : 1.0;
			FSimWorldPoint Out;
			Out.X = P.X + (Q.X - P.X) * U;
			Out.Y = P.Y + (Q.Y - P.Y) * U;
			return Out;
		}
		Left -= Length;
	}
	return Route.Points.Num() > 0 ? Route.Points.Last() : FSimWorldPoint();
}

FSimWorldPoint FSimWorldCampaign::TokenAt(double ChunkHours) const
{
	const TArray<int32>& Path = Chunk.StartPlan.Path;
	if (Path.Num() < 2)
	{
		return PartyPosition();
	}
	double Hours = FMath::Max(0.0, ChunkHours) + Chunk.StartPlan.LegHoursDone;
	for (int32 Leg = Chunk.StartPlan.Leg; Leg + 1 < Path.Num(); ++Leg)
	{
		const int32 RouteIndex = World.FindRoute(Path[Leg], Path[Leg + 1]);
		const double LegHours = World.Routes.IsValidIndex(RouteIndex) ? World.Routes[RouteIndex].Hours : 0.0;
		if (Hours <= LegHours || Leg + 2 == Path.Num())
		{
			return RoutePoint(RouteIndex, Path[Leg], LegHours > 0.0 ? FMath::Min(1.0, Hours / LegHours) : 1.0);
		}
		Hours -= LegHours;
	}
	return World.Zones[Path.Last()].Position;
}

FSimWorldPoint FSimWorldCampaign::PartyPosition() const
{
	return World.Zones.IsValidIndex(Zone) ? World.Zones[Zone].Position : FSimWorldPoint();
}

void FSimWorldCampaign::CommitTravel(FSimPartyState& Party, const FSimCampaignRules& PartyRules)
{
	if (Phase != ESimCampaignPhase::Travelling)
	{
		return;
	}
	const FSimTravelResult& Result = Chunk.Result;
	for (const FSimTravelEvent& Event : Result.Events)
	{
		FSimWorldLogEntry& Entry = Log.AddDefaulted_GetRef();
		Entry.Day = Event.Day;
		Entry.Hour = Event.Hour;
		Entry.Zone = Event.From;
		const FString Where = World.Routes.IsValidIndex(Event.Route)
			? FString::Printf(TEXT(" on the %s out of %s"), SimWorldEnums::ToString(World.Routes[Event.Route].Kind), *World.Zones[Event.From].Name) : FString();
		switch (Event.Kind)
		{
		case ESimTravelEventKind::Camp:
			SimCampaign::Camp(Party, PartyRules);
			Entry.Text = TEXT("Camped for the night") + Where;
			break;
		case ESimTravelEventKind::Friendly:
			Entry.Text = FString::Printf(TEXT("Met %s%s%s"), *Event.Text, *Where,
				Event.RevealedZone != INDEX_NONE ? *FString::Printf(TEXT(", who tell of %s"), *World.Zones[Event.RevealedZone].Name) : TEXT(""));
			break;
		case ESimTravelEventKind::Hostile:
			Entry.Text = FString::Printf(TEXT("Attacked%s: %s"), *Where, *Event.Scenario.ToString());
			break;
		case ESimTravelEventKind::CampAmbush:
			Entry.Text = FString::Printf(TEXT("Ambushed at camp%s: %s"), *Where, *Event.Scenario.ToString());
			break;
		case ESimTravelEventKind::Arrive:
			Entry.Text = FString::Printf(TEXT("Reached %s"), *World.Zones[Event.From].Name);
			break;
		default:
			Entry.Text = TEXT("Set out") + Where;
			break;
		}
	}
	++Revision;
	if (!Result.Error.IsEmpty())
	{
		AddLog(TEXT("Travel error: ") + Result.Error);
		SetPhase(ESimCampaignPhase::OnMap);
		return;
	}
	if (Result.bStoppedForFight && Result.Events.Num() > 0)
	{
		const FSimTravelEvent& Fight = Result.Events.Last();
		// Where the party stands on the map while it fights: the zone it left (it is between zones).
		Zone = Plan.Path.IsValidIndex(Plan.Leg) ? Plan.Path[Plan.Leg] : Zone;
		bJourneyPaused = true;
		SetPending(Fight.Scenario, Fight.Kind == ESimTravelEventKind::CampAmbush ? ESimFightSource::CampAmbush : ESimFightSource::Travel,
			Fight.Kind == ESimTravelEventKind::CampAmbush ? TEXT("Ambushed at camp") : TEXT("Attacked on the road"));
		return;
	}
	if (Result.bArrived && Plan.Path.Num() > 0)
	{
		CameFrom = Plan.Path.Num() >= 2 ? Plan.Path[Plan.Path.Num() - 2] : INDEX_NONE;
		EnterZone(Plan.Path.Last());
		Plan = FSimTravelPlan();
	}
}

// ---- Fights ----

void FSimWorldCampaign::SetPending(FName Scenario, ESimFightSource Source, const FString& Text)
{
	PendingFight = Scenario;
	PendingSource = Source;
	PendingText = Text;
	PendingNpc = INDEX_NONE;
	SetPhase(ESimCampaignPhase::FightPending);
	AddLog(FString::Printf(TEXT("Fight (%s): %s"), SourceText(Source), *Scenario.ToString()));
}

bool FSimWorldCampaign::TakePendingFight(FName& OutScenario)
{
	if (Phase != ESimCampaignPhase::FightPending || PendingFight.IsNone())
	{
		return false;
	}
	OutScenario = PendingFight;
	SetPhase(ESimCampaignPhase::InFight);
	++Revision;
	return true;
}

void FSimWorldCampaign::SkipPendingFight()
{
	FName Scenario;
	if (TakePendingFight(Scenario))
	{
		AddLog(FString::Printf(TEXT("Skipped %s (debug)"), *Scenario.ToString()));
		FightFinished(true, false);
	}
}

void FSimWorldCampaign::FightFinished(bool bWon, bool bPartyWiped, const FSimFightSummary* Summary)
{
	if (Phase != ESimCampaignPhase::InFight)
	{
		return;
	}
	const ESimFightSource Source = PendingSource;
	const FName Scenario = PendingFight;
	const int32 FoughtNpc = PendingNpc;
	PendingFight = NAME_None;
	PendingSource = ESimFightSource::None;
	PendingNpc = INDEX_NONE;
	// The history: how it went, and what it did to the heroes.
	const FString Against = Npcs.IsValidIndex(FoughtNpc) ? Npcs[FoughtNpc].Name : Scenario.ToString();
	const bool bLastRoom = Source == ESimFightSource::Dungeon && ZoneStates.Contains(Zone)
		&& ZoneStates[Zone].DungeonCleared + 1 >= ZoneStates[Zone].DungeonFights.Num();
	{
		const ESimStoryEventType Type = bWon ? ESimStoryEventType::FightWon : (bPartyWiped ? ESimStoryEventType::FightLost : ESimStoryEventType::FightFled);
		AddStoryEvent(Type, FString::Printf(TEXT("%s (%s)"), *Against, SourceText(Source)), NAME_None, FoughtNpc, 0,
			Summary && !Summary->TopHero.IsEmpty() ? TArray<FString>{ Summary->TopHero } : TArray<FString>());
		FSimStoryEvent& Fight = Story.Events.Last();
		Fight.Unit = Scenario;
		Fight.Value = Summary ? Summary->TopDowns : 0;
	}
	if (Summary)
	{
		for (const FString& Hero : Summary->Downed)
		{
			AddStoryEvent(ESimStoryEventType::HeroDowned, FString::Printf(TEXT("%s went down against %s"), *Hero, *Against), NAME_None, FoughtNpc, 0, { Hero });
		}
		for (const FString& Hero : Summary->NearDeath)
		{
			AddStoryEvent(ESimStoryEventType::HeroNearDeath, FString::Printf(TEXT("%s barely survived %s"), *Hero, *Against), NAME_None, FoughtNpc, 0, { Hero });
		}
	}
	if (bWon && ((Summary && Summary->bBoss) || bLastRoom))
	{
		AddStoryEvent(ESimStoryEventType::BossDefeated, Against, NAME_None, FoughtNpc);
		Story.Events.Last().Unit = Scenario;
	}
	if (bWon && Npcs.IsValidIndex(FoughtNpc))
	{
		AddStoryEvent(ESimStoryEventType::NpcDefeated, FString::Printf(TEXT("%s was beaten"), *Against), NAME_None, FoughtNpc);
	}
	if (bPartyWiped)
	{
		Phase = ESimCampaignPhase::Over;
		AddLog(FString::Printf(TEXT("The party fell to %s. The campaign is over."), *Scenario.ToString()));
		return;
	}
	AddLog(FString::Printf(TEXT("%s %s"), bWon ? TEXT("Won against") : TEXT("Driven off by"), *Scenario.ToString()));
	if (!bWon)
	{
		// Threats gain while the party runs.
		StoryOnFlee();
	}
	if (bWon)
	{
		StoryNotifyWin(Scenario);
		if (Npcs.IsValidIndex(FoughtNpc))
		{
			StoryNotify(ESimObjectiveKind::Defeat, FoughtNpc);
		}
	}
	switch (Source)
	{
	case ESimFightSource::Travel:
	case ESimFightSource::CampAmbush:
		if (bJourneyPaused)
		{
			// Win or flee, the party pushes on.
			PlayChunk();
			return;
		}
		SetPhase(ESimCampaignPhase::InArea);
		return;
	case ESimFightSource::Dungeon:
		if (FSimZoneState* State = ZoneStates.Find(Zone))
		{
			if (bWon)
			{
				State->DungeonCleared++;
				if (State->DungeonCleared >= State->DungeonFights.Num())
				{
					State->bDungeonDone = true;
					AddLog(FString::Printf(TEXT("Cleared the dungeon of %s"), *World.Zones[Zone].Name));
					AddStoryEvent(ESimStoryEventType::DungeonCleared, World.Zones[Zone].Name, NAME_None, INDEX_NONE, Zone);
					UpdateQuests();
				}
			}
			else
			{
				AddLog(TEXT("Thrown back out of the dungeon"));
			}
		}
		SetPhase(ESimCampaignPhase::InArea);
		return;
	default:
		SetPhase(ESimCampaignPhase::InArea);
		return;
	}
}

void FSimWorldCampaign::RevealAll()
{
	for (ESimZoneKnowledge& Known : Knowledge.Zones)
	{
		Known = Known == ESimZoneKnowledge::Visited ? Known : ESimZoneKnowledge::Seen;
	}
	for (bool& Known : Knowledge.Routes)
	{
		Known = true;
	}
	AddLog(TEXT("The whole map revealed (debug)"));
}

// ---- NPCs ----

void FSimWorldCampaign::PopulateArea(int32 ZoneIndex, const FSimArea& Area)
{
	if (!NpcRules.IsLoaded())
	{
		return;
	}
	const int32 FirstNew = Npcs.Num();
	FSimRng Rng(CampaignSeed, CampaignNpcStream + 1 + static_cast<uint64>(ZoneIndex));
	for (const FSimAreaLocation& Place : Area.Locations)
	{
		for (int32 Slot = 0; Slot < Place.Npcs.Num(); ++Slot)
		{
			const FSimAreaNpc& Person = Place.Npcs[Slot];
			FSimNpc Npc = SimNpc::Make(NpcRules, Person.Name, Person.Role, Person.Disposition, Rng);
			Npc.Id = FName(*FString::Printf(TEXT("z%d_%s_%d"), ZoneIndex, *Place.Id.ToString(), Slot));
			Npc.Zone = ZoneIndex;
			Npc.Location = Place.Index;
			Npcs.Add(Npc);
		}
	}
	for (FSimNpc& Npc : Npcs)
	{
		if (!Npc.bNamed || Npc.Zone != ZoneIndex || Npc.Location != INDEX_NONE)
		{
			continue;
		}
		// Their own place, else a place of the same kind (a temple for a chapel), else somewhere people gather.
		int32 Where = Area.Find(Npc.HomeLocation);
		const FSimLocationDef* Home = AreaRules.FindLocation(Npc.HomeLocation);
		for (const FSimAreaLocation& Place : Area.Locations)
		{
			Where = Where == INDEX_NONE && Home && Place.Role == Home->Role ? Place.Index : Where;
		}
		for (const FSimAreaLocation& Place : Area.Locations)
		{
			const bool bGathering = Place.Role == ESimLocationRole::Social || Place.Role == ESimLocationRole::Rest || Place.Role == ESimLocationRole::Temple;
			Where = Where == INDEX_NONE && bGathering ? Place.Index : Where;
		}
		Npc.Location = Where != INDEX_NONE ? Where : FMath::Min(1, Area.Locations.Num() - 1);
	}
	// People who turn up after a portent find the zone as it has become (services closed, prices up).
	StoryOnPopulate(ZoneIndex, FirstNew);
}

TArray<int32> FSimWorldCampaign::NpcsHere() const
{
	TArray<int32> Out;
	if (Phase != ESimCampaignPhase::InArea)
	{
		return Out;
	}
	const FSimZoneLayout* Walked = IsWalkable() ? CurrentLayout() : nullptr;
	for (int32 Index = 0; Index < Npcs.Num(); ++Index)
	{
		if (Npcs[Index].Zone != Zone)
		{
			continue;
		}
		if (Walked)
		{
			const FSimZoneNpcPlacement* Placement = Walked->FindNpc(Index);
			if (Placement && Placement->Cell.Z == PartyCell.Z && PartyPos.IsSet()
				&& SimGeo::Distance(Walked->PointOf(Placement->Cell), PartyPos) <= TalkReach)
			{
				Out.Add(Index);
			}
		}
		else if (Npcs[Index].Location == Location)
		{
			Out.Add(Index);
		}
	}
	return Out;
}

bool FSimWorldCampaign::Talk(int32 NpcIndex, FString& OutMessage)
{
	if (!NpcsHere().Contains(NpcIndex))
	{
		OutMessage = TEXT("They aren't here");
		return false;
	}
	FSimNpc& Npc = Npcs[NpcIndex];
	if (NpcRules.BandIndexFor(Npc.Attitude) == 0)
	{
		OutMessage = FString::Printf(TEXT("%s won't speak to you"), *Npc.Name);
		return false;
	}
	if (!Npc.bMet)
	{
		AddStoryEvent(ESimStoryEventType::NpcMet, FString::Printf(TEXT("%s the %s"), *Npc.Name, *Npc.Role), NAME_None, NpcIndex);
	}
	Npc.bMet = true;
	TalkNpc = NpcIndex;
	const FSimDialogueTree* Tree = NpcRules.FindTree(Npc.Dialogue);
	TalkNode = Tree ? Tree->Start : NAME_None;
	if (const FSimDialogueNode* Node = TalkNodeDef())
	{
		OutMessage = FString::Printf(TEXT("%s: \"%s\""), *Npc.Name, *Node->Line);
	}
	else
	{
		OutMessage = FString::Printf(TEXT("%s the %s is %s towards you"), *Npc.Name, *Npc.Role, *NpcRules.BandFor(Npc.Attitude).ToString());
	}
	AddLog(OutMessage);
	StoryNotify(ESimObjectiveKind::Talk, NpcIndex);
	return true;
}

const FSimDialogueNode* FSimWorldCampaign::TalkNodeDef() const
{
	if (!Npcs.IsValidIndex(TalkNpc))
	{
		return nullptr;
	}
	const FSimDialogueTree* Tree = NpcRules.FindTree(Npcs[TalkNpc].Dialogue);
	return Tree ? Tree->FindNode(TalkNode) : nullptr;
}

TArray<int32> FSimWorldCampaign::TalkOptions() const
{
	const FSimDialogueNode* Node = TalkNodeDef();
	return Node ? SimNpc::AvailableOptions(NpcRules, Npcs[TalkNpc], *Node, StoryFlags, &Story, &PartyBackgrounds) : TArray<int32>();
}

void FSimWorldCampaign::EndTalk()
{
	if (TalkNpc != INDEX_NONE)
	{
		TalkNpc = INDEX_NONE;
		TalkNode = NAME_None;
		++Revision;
	}
}

bool FSimWorldCampaign::ChooseOption(int32 OptionIndex, const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party,
	const FSimCampaignRules& PartyRules, FString& OutMessage)
{
	// The party is here, so its backgrounds are current whoever forgot to set them.
	PartyBackgrounds = SimNpc::PartyBackgrounds(Party);
	const FSimDialogueNode* Node = TalkNodeDef();
	if (Phase != ESimCampaignPhase::InArea || !Node || !TalkOptions().Contains(OptionIndex))
	{
		OutMessage = TEXT("Not an option now");
		return false;
	}
	FSimNpc& Npc = Npcs[TalkNpc];
	const FSimDialogueOption& Option = Node->Options[OptionIndex];
	if (Option.Cost > Coin)
	{
		OutMessage = FString::Printf(TEXT("You can't pay %d silver"), Option.Cost);
		return false;
	}
	TArray<FString> Lines;
	Lines.Add(FString::Printf(TEXT("You: \"%s\""), *Option.Text));
	if (Option.Cost > 0)
	{
		Coin -= Option.Cost;
		Lines.Add(FString::Printf(TEXT("Paid %d silver"), Option.Cost));
	}
	if (Option.bOnce)
	{
		Npc.OptionsUsed.AddUnique(FString::Printf(TEXT("%s:%d"), *Node->Id.ToString(), OptionIndex));
	}
	ApplyNpcEffects(Npc, Option.Effects, Party, PartyRules, Lines);
	bool bPassed = true;
	if (Option.Check.IsSet())
	{
		FString Roll;
		bPassed = RollNpcCheck(Npc, Option.Check, true, Utility, Sheets, Party, Roll);
		Lines.Add(Roll);
		ApplyNpcEffects(Npc, bPassed ? Option.Success : Option.Failure, Party, PartyRules, Lines);
	}
	const FName Next = !bPassed && !Option.FailNext.IsNone() ? Option.FailNext : Option.Next;
	// A fight, a turn to hostility or the end of the tree all close the talk.
	if (Phase != ESimCampaignPhase::InArea || SimNpc::IsEnd(Next) || NpcRules.BandIndexFor(Npc.Attitude) == 0)
	{
		Lines.Add(TEXT("The talk ends"));
		EndTalk();
	}
	else
	{
		TalkNode = Next;
		if (const FSimDialogueNode* NextNode = TalkNodeDef())
		{
			Lines.Add(FString::Printf(TEXT("%s: \"%s\""), *Npc.Name, *NextNode->Line));
		}
	}
	OutMessage = FString::Join(Lines, TEXT(". "));
	AddLog(OutMessage);
	return true;
}

FString FSimWorldCampaign::VerbBlocked(int32 NpcIndex, FName Verb) const
{
	const FSimNpcVerbDef* Def = NpcRules.FindVerb(Verb);
	if (!Def || !NpcsHere().Contains(NpcIndex))
	{
		return TEXT("Not here");
	}
	return SimNpc::VerbBlocked(NpcRules, Npcs[NpcIndex], *Def, Clock.Day, Coin);
}

int32 FSimWorldCampaign::VerbDC(int32 NpcIndex, FName Verb) const
{
	const FSimNpcVerbDef* Def = NpcRules.FindVerb(Verb);
	return Def && Def->Check.IsSet() && Npcs.IsValidIndex(NpcIndex) ? SimNpc::CheckDC(NpcRules, Npcs[NpcIndex], Def->Check, Def->bAttitudeCounts) : 0;
}

bool FSimWorldCampaign::Interact(int32 NpcIndex, FName Verb, const FSimUtilityContent& Utility, const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party,
	const FSimCampaignRules& PartyRules, FString& OutMessage)
{
	const FString Blocked = VerbBlocked(NpcIndex, Verb);
	if (!Blocked.IsEmpty())
	{
		OutMessage = Blocked;
		return false;
	}
	const FSimNpcVerbDef& Def = *NpcRules.FindVerb(Verb);
	FSimNpc& Npc = Npcs[NpcIndex];
	if (!Npc.bMet)
	{
		AddStoryEvent(ESimStoryEventType::NpcMet, FString::Printf(TEXT("%s the %s"), *Npc.Name, *Npc.Role), NAME_None, NpcIndex);
	}
	Npc.bMet = true;
	const int32 Cost = SimNpc::VerbCost(Npc, Def);
	Coin -= Cost;
	if (Def.Limit == ESimVerbLimit::Once)
	{
		Npc.VerbsUsed.AddUnique(Def.Id);
	}
	else if (Def.Limit == ESimVerbLimit::Daily)
	{
		Npc.VerbDay.Add(Def.Id, Clock.Day);
	}
	TArray<FString> Lines;
	Lines.Add(Cost > 0 ? FString::Printf(TEXT("%s (%d silver)"), *Def.Name, Cost) : Def.Name);
	bool bPassed = true;
	if (Def.Check.IsSet())
	{
		FString Roll;
		bPassed = RollNpcCheck(Npc, Def.Check, Def.bAttitudeCounts, Utility, Sheets, Party, Roll);
		Lines.Add(Roll);
	}
	ApplyNpcEffects(Npc, bPassed ? Def.Success : Def.Failure, Party, PartyRules, Lines);
	if (TalkNpc == NpcIndex && (Phase != ESimCampaignPhase::InArea || NpcRules.BandIndexFor(Npc.Attitude) == 0))
	{
		EndTalk();
	}
	OutMessage = FString::Printf(TEXT("%s: %s"), *Npc.Name, *FString::Join(Lines, TEXT(". ")));
	AddLog(OutMessage);
	return true;
}

bool FSimWorldCampaign::RollNpcCheck(const FSimNpc& Npc, const FSimNpcCheck& NpcCheck, bool bAttitudeCounts, const FSimUtilityContent& Utility,
	const TArray<FSimHeroSheet>& Sheets, FSimPartyState& Party, FString& OutLine)
{
	FSimCheck Check;
	Check.Kind = NpcCheck.Kind;
	Check.Skills = NpcCheck.Skills;
	Check.DC = SimNpc::CheckDC(NpcRules, Npc, NpcCheck, bAttitudeCounts);
	Check.Stakes = 1;
	const FSimCheckResult Result = SimChecks::Resolve(Utility, Sheets, Party, Check, FSimCheckPolicy(), AreaRng);
	FString Skills;
	for (const FName Skill : NpcCheck.Skills)
	{
		Skills += (Skills.IsEmpty() ? TEXT("") : TEXT(" or ")) + Skill.ToString();
	}
	const FString Who = Party.Heroes.IsValidIndex(Result.HeroIndex) ? Party.Heroes[Result.HeroIndex].Name : FString(TEXT("Nobody"));
	OutLine = FString::Printf(TEXT("%s tries (%s, DC %d) and %s by %d"), *Who, *Skills, Check.DC, Result.bPassed ? TEXT("succeeds") : TEXT("fails"),
		FMath::Abs(Result.Margin));
	if (!Result.bPassed && FMath::Abs(Result.Margin) >= BadFailMargin)
	{
		AddStoryEvent(ESimStoryEventType::CheckFailedBadly, FString::Printf(TEXT("%s with %s (%s)"), *Who, *Npc.Name, *Skills), NAME_None,
			static_cast<int32>(&Npc - Npcs.GetData()), -FMath::Abs(Result.Margin), { Who });
	}
	return Result.bPassed;
}

void FSimWorldCampaign::ApplyNpcEffects(FSimNpc& Npc, const TArray<FSimNpcEffect>& Effects, FSimPartyState& Party, const FSimCampaignRules& PartyRules,
	TArray<FString>& OutLines)
{
	const FSimArea* Area = Areas.Find(Npc.Zone);
	FSimZoneState* State = ZoneStates.Find(Npc.Zone);
	for (const FSimNpcEffect& Effect : Effects)
	{
		switch (Effect.Kind)
		{
		case ESimNpcEffectKind::Attitude:
		{
			const FName Before = NpcRules.BandFor(Npc.Attitude);
			Npc.Attitude = FMath::Clamp(Npc.Attitude + Effect.Amount, -100, 100);
			const FName After = NpcRules.BandFor(Npc.Attitude);
			if (Before != After)
			{
				AddStoryEvent(ESimStoryEventType::AttitudeBand, FString::Printf(TEXT("%s is now %s"), *Npc.Name, *After.ToString()), NAME_None,
					static_cast<int32>(&Npc - Npcs.GetData()), Npc.Attitude);
			}
			OutLines.Add(Before != After ? FString::Printf(TEXT("%s is now %s"), *Npc.Name, *After.ToString())
				: FString::Printf(TEXT("%s %s"), *Npc.Name, Effect.Amount >= 0 ? TEXT("warms a little") : TEXT("cools a little")));
			break;
		}
		case ESimNpcEffectKind::Coin:
			Coin = FMath::Max(0, Coin + Effect.Amount);
			OutLines.Add(Effect.Amount >= 0 ? FString::Printf(TEXT("+%d silver"), Effect.Amount) : FString::Printf(TEXT("%d silver"), Effect.Amount));
			break;
		case ESimNpcEffectKind::Rumor:
			for (int32 Told = 0; Told < Effect.Amount; ++Told)
			{
				const int32 Revealed = Npc.Rumours > 0 ? SimWorld::RevealRumor(World, Knowledge, AreaRng) : INDEX_NONE;
				if (Revealed == INDEX_NONE)
				{
					OutLines.Add(TEXT("They've no news you haven't heard"));
					break;
				}
				Npc.Rumours--;
				OutLines.Add(FString::Printf(TEXT("They tell you of %s (on your map)"), *World.Zones[Revealed].Name));
			}
			// Talk of the roads may carry a quest's clue, whether or not there was news for the map.
			if (Effect.Amount > 0)
			{
				StoryOnRumor(Npc, OutLines);
			}
			break;
		case ESimNpcEffectKind::SecretHere:
		{
			int32 Shown = 0;
			if (Npc.bKnowsSecrets && Area && State)
			{
				for (const FSimAreaLocation& Place : Area->Locations)
				{
					for (const FSimAreaSecret& Secret : Place.Secrets)
					{
						if (Shown < Effect.Amount && !Knowledge.IsKnown(Secret.Zone))
						{
							SimWorld::Discover(World, Knowledge, Secret.Zone);
							State->SecretsMissed.Remove(Secret.Zone);
							State->SecretsSpotted.AddUnique(Secret.Zone);
							OutLines.Add(FString::Printf(TEXT("They point you to a hidden way %s, at %s. It leads to %s"), *Secret.Text, *Place.Name,
								*World.Zones[Secret.Zone].Name));
							AddStoryEvent(ESimStoryEventType::SecretFound, FString::Printf(TEXT("%s pointed out the hidden way to %s"), *Npc.Name,
								*World.Zones[Secret.Zone].Name), NAME_None, static_cast<int32>(&Npc - Npcs.GetData()), Secret.Zone);
							++Shown;
						}
					}
				}
			}
			if (Shown == 0)
			{
				OutLines.Add(TEXT("They know of nothing hidden here that you haven't found"));
			}
			break;
		}
		case ESimNpcEffectKind::Personality:
			Npc.bPersonalityKnown = true;
			OutLines.Add(FString::Printf(TEXT("You read %s: %s"), *Npc.Name, *SimNpc::DescribePersonality(NpcRules, Npc)));
			break;
		case ESimNpcEffectKind::Flag:
			SetStoryFlag(Effect.Name);
			break;
		case ESimNpcEffectKind::Quest:
			QuestAction(Effect.Name, Effect.Arg, OutLines);
			break;
		case ESimNpcEffectKind::Clue:
			FindClue(Effect.Name, OutLines);
			break;
		case ESimNpcEffectKind::Reward:
			GrantReward(Effect.Reward, NAME_None, Npc.Name, OutLines);
			break;
		case ESimNpcEffectKind::Clock:
			AdvanceClock(Effect.Name, Effect.Amount, OutLines);
			break;
		case ESimNpcEffectKind::Reputation:
			ChangeReputation(Effect.Name, Effect.Amount, OutLines);
			break;
		case ESimNpcEffectKind::Reveal:
			RevealClock(Effect.Name, OutLines);
			break;
		case ESimNpcEffectKind::Hook:
			AdvanceHook(Effect.Name, Effect.Amount, OutLines);
			break;
		case ESimNpcEffectKind::Remember:
			Npc.Memory.AddUnique(Effect.Name);
			break;
		case ESimNpcEffectKind::FightIf:
			if (Npc.Trait(Effect.Name) >= Effect.Threshold)
			{
				if (NpcRules.BandIndexFor(Npc.Attitude) != 0)
				{
					AddStoryEvent(ESimStoryEventType::AttitudeBand, FString::Printf(TEXT("%s turned on you"), *Npc.Name), NAME_None,
						static_cast<int32>(&Npc - Npcs.GetData()), -100);
				}
				Npc.Attitude = -100;
				if (!Npc.Fight.IsNone() && Phase == ESimCampaignPhase::InArea)
				{
					const int32 Level = Area ? Area->Level : 1;
					SetPending(FName(*FString::Printf(TEXT("%s_l%d"), *Npc.Fight.ToString(), Level)), ESimFightSource::Npc,
						FString::Printf(TEXT("%s attacks"), *Npc.Name));
					PendingNpc = static_cast<int32>(&Npc - Npcs.GetData());
					OutLines.Add(FString::Printf(TEXT("%s attacks"), *Npc.Name));
				}
				else
				{
					OutLines.Add(FString::Printf(TEXT("%s wants nothing more to do with you"), *Npc.Name));
				}
			}
			break;
		case ESimNpcEffectKind::StealCoin:
			Coin += Npc.Coin;
			OutLines.Add(Npc.Coin > 0 ? FString::Printf(TEXT("+%d silver lifted"), Npc.Coin) : FString(TEXT("Their purse is empty")));
			Npc.Coin = 0;
			break;
		case ESimNpcEffectKind::Rest:
		{
			FString Rest;
			RestTheNight(Party, PartyRules, true, Rest);
			OutLines.Add(Rest);
			break;
		}
		case ESimNpcEffectKind::Heal:
			for (FSimHeroState& Hero : Party.Heroes)
			{
				if (Hero.IsAlive())
				{
					Hero.HP = Hero.MaxHP(PartyRules);
				}
			}
			OutLines.Add(TEXT("The party's wounds are tended: HP restored"));
			break;
		default:
			break;
		}
	}
	++Revision;
	UpdateQuests();
}
