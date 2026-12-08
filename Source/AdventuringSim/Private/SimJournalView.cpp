// Adventuring - the journal screen's text (narrative foundations step 6: journal and history UI).

#include "SimJournalView.h"

#include "SimCampaign.h"
#include "SimNpc.h"
#include "SimSaga.h"
#include "SimSave.h"
#include "SimStory.h"
#include "SimWorldCampaign.h"

namespace
{
	const TCHAR* const JournalTabNames[] = { TEXT("Quests"), TEXT("Threats"), TEXT("History"), TEXT("Party"), TEXT("Legacy") };
	static_assert(UE_ARRAY_COUNT(JournalTabNames) == static_cast<int32>(ESimJournalTab::Count), "a name per journal tab");

	struct FJournalPage
	{
		TArray<FSimJournalLine> Lines;
		void Add(const FString& Text, ESimJournalStyle Style = ESimJournalStyle::Body, int32 Indent = 0)
		{
			FSimJournalLine& Line = Lines.AddDefaulted_GetRef();
			Line.Text = Text;
			Line.Style = Style;
			Line.Indent = Indent;
		}
	};

	FString JournalCap(const FString& Text)
	{
		return Text.IsEmpty() ? Text : Text.Left(1).ToUpper() + Text.Mid(1);
	}

	void JournalQuest(FJournalPage& Page, const FSimJournalQuest& Quest, int32 Today, bool bOpen)
	{
		const ESimJournalStyle TitleStyle = Quest.Kind == ESimQuestKind::Campaign ? ESimJournalStyle::Gold : ESimJournalStyle::Body;
		FString Title = FString::Printf(TEXT("%s  (%s"), *Quest.Title, SimStory::ToString(Quest.Kind));
		if (!bOpen || Quest.Status == ESimQuestStatus::Offered)
		{
			Title += FString::Printf(TEXT(", %s"), SimStory::ToString(Quest.Status));
		}
		Title += TEXT(")");
		Page.Add(Title, Quest.Kind == ESimQuestKind::Personal ? ESimJournalStyle::Gold : TitleStyle);
		if (!Quest.Hero.IsEmpty())
		{
			Page.Add(FString::Printf(TEXT("%s's own"), *Quest.Hero), ESimJournalStyle::Dim, 1);
		}
		if (!bOpen)
		{
			if (!Quest.OutcomeText.IsEmpty())
			{
				Page.Add(Quest.OutcomeText, Quest.Status == ESimQuestStatus::Done ? ESimJournalStyle::Good : ESimJournalStyle::Dim, 1);
			}
			return;
		}
		if (!Quest.Summary.IsEmpty())
		{
			Page.Add(Quest.Summary, ESimJournalStyle::Dim, 1);
		}
		if (!Quest.StepText.IsEmpty())
		{
			Page.Add(Quest.StepText, ESimJournalStyle::Body, 1);
		}
		for (const FSimJournalObjective& Objective : Quest.Objectives)
		{
			const FString Count = Objective.Need > 1 ? FString::Printf(TEXT(" (%d/%d)"), FMath::Min(Objective.Have, Objective.Need), Objective.Need) : FString();
			Page.Add(FString::Printf(TEXT("[%s] %s%s"), Objective.bDone ? TEXT("x") : TEXT(" "), *Objective.Text, *Count),
				Objective.bDone ? ESimJournalStyle::Good : ESimJournalStyle::Body, 2);
		}
		if (Quest.DeadlineDay > 0)
		{
			const int32 Left = Quest.DeadlineDay - Today;
			Page.Add(Left > 0 ? FString::Printf(TEXT("By day %d (%d day%s left)"), Quest.DeadlineDay, Left, Left == 1 ? TEXT("") : TEXT("s"))
				: FString::Printf(TEXT("By day %d: today is the last day"), Quest.DeadlineDay),
				Left <= 2 ? ESimJournalStyle::Bad : ESimJournalStyle::Gold, 1);
		}
		if (Quest.Known.Num() > 0)
		{
			Page.Add(TEXT("What we know:"), ESimJournalStyle::Dim, 1);
			for (const FString& Known : Quest.Known)
			{
				Page.Add(FString::Printf(TEXT("- %s"), *Known), ESimJournalStyle::Dim, 2);
			}
		}
	}
}

namespace SimJournalView
{
	const TCHAR* TabName(ESimJournalTab Tab)
	{
		const int32 Index = static_cast<int32>(Tab);
		return Index >= 0 && Index < UE_ARRAY_COUNT(JournalTabNames) ? JournalTabNames[Index] : TEXT("?");
	}

	FString ClockBar(int32 Filled, int32 Segments)
	{
		Segments = FMath::Max(1, Segments);
		Filled = FMath::Clamp(Filled, 0, Segments);
		FString Out = TEXT("[");
		for (int32 Index = 0; Index < Segments; ++Index)
		{
			Out += Index < Filled ? TEXT("#") : TEXT("-");
		}
		return Out + TEXT("]");
	}

	TArray<FSimJournalLine> Lines(ESimJournalTab Tab, const FSimWorldCampaign& Campaign, const FSimPartyState* Party, const FSimProfile* Profile,
		const FSimSagaBible* Saga)
	{
		FJournalPage Page;
		const int32 Today = Campaign.Clock.Day;
		switch (Tab)
		{
		case ESimJournalTab::Quests:
		{
			const FSimJournal Journal = SimStory::BuildJournal(Campaign);
			// How it ended, first: the epilogue, and the choice it waits on.
			if (Journal.Ending != ESimCampaignEnding::None)
			{
				const bool bWon = Journal.Ending == ESimCampaignEnding::Victory;
				Page.Add(bWon ? FString::Printf(TEXT("The vow is kept (day %d)"), Journal.EndingDay) : FString::Printf(TEXT("Doom (day %d)"), Journal.EndingDay),
					ESimJournalStyle::Header);
				if (!Journal.Epilogue.IsEmpty())
				{
					Page.Add(Journal.Epilogue, bWon ? ESimJournalStyle::Good : ESimJournalStyle::Bad);
				}
				if (Journal.bEpiloguePending)
				{
					Page.Add(TEXT("The tale waits on you: play on, or close it."), ESimJournalStyle::Gold);
				}
				else if (Journal.bContinued)
				{
					Page.Add(TEXT("The company played on."), ESimJournalStyle::Dim);
				}
			}
			// A generated story's frame: what this tale is about, and what the party swore.
			if (Saga && (!Saga->Premise.IsEmpty() || !Saga->Vow.IsEmpty()))
			{
				Page.Add(TEXT("The tale"), ESimJournalStyle::Header);
				if (!Saga->Premise.IsEmpty())
				{
					Page.Add(Saga->Premise, ESimJournalStyle::Body);
				}
				if (!Saga->Question.IsEmpty())
				{
					Page.Add(Saga->Question, ESimJournalStyle::Dim);
				}
				if (!Saga->Vow.IsEmpty())
				{
					Page.Add(FString::Printf(TEXT("Our vow: %s"), *Saga->Vow), ESimJournalStyle::Gold);
				}
			}
			Page.Add(TEXT("Open"), ESimJournalStyle::Header);
			if (Journal.Active.Num() == 0)
			{
				Page.Add(TEXT("No quests yet. Talk to people: someone always wants something."), ESimJournalStyle::Dim);
			}
			// The main vow first, then the rest as they came.
			for (int32 Pass = 0; Pass < 2; ++Pass)
			{
				for (const FSimJournalQuest& Quest : Journal.Active)
				{
					if ((Quest.Kind == ESimQuestKind::Campaign) == (Pass == 0))
					{
						JournalQuest(Page, Quest, Today, true);
					}
				}
			}
			if (Journal.Finished.Num() > 0)
			{
				Page.Add(TEXT("Finished"), ESimJournalStyle::Header);
				for (int32 Index = Journal.Finished.Num() - 1; Index >= 0; --Index)
				{
					JournalQuest(Page, Journal.Finished[Index], Today, false);
				}
			}
			break;
		}
		case ESimJournalTab::Threats:
		{
			const FSimJournal Journal = SimStory::BuildJournal(Campaign);
			Page.Add(TEXT("Threats"), ESimJournalStyle::Header);
			if (Journal.Clocks.Num() == 0)
			{
				Page.Add(TEXT("Nothing you know of is closing in. Yet. Rumours and scouting turn up what is."), ESimJournalStyle::Dim);
			}
			for (const FSimJournalClock& Clock : Journal.Clocks)
			{
				FString Line = FString::Printf(TEXT("%s %s"), *ClockBar(Clock.Filled, Clock.Segments), *Clock.Name);
				if (!Clock.Faction.IsEmpty())
				{
					Line += FString::Printf(TEXT("  (%s)"), *Clock.Faction);
				}
				if (Clock.bPrimary)
				{
					Line += TEXT("  - the great threat");
				}
				Page.Add(Line, Clock.bDoom ? ESimJournalStyle::Bad : (Clock.bStopped ? ESimJournalStyle::Good : (Clock.bPrimary ? ESimJournalStyle::Gold : ESimJournalStyle::Body)));
				if (Clock.bDoom)
				{
					Page.Add(TEXT("It has come to pass."), ESimJournalStyle::Bad, 1);
				}
				else if (Clock.bStopped)
				{
					Page.Add(TEXT("Stopped."), ESimJournalStyle::Good, 1);
				}
				if (!Clock.LastPortent.IsEmpty())
				{
					Page.Add(FString::Printf(TEXT("Last sign: %s"), *Clock.LastPortent), ESimJournalStyle::Dim, 1);
				}
			}
			Page.Add(TEXT("Standing"), ESimJournalStyle::Header);
			if (Journal.Factions.Num() == 0)
			{
				Page.Add(TEXT("No faction knows your name."), ESimJournalStyle::Dim);
			}
			for (const FSimJournalFaction& Faction : Journal.Factions)
			{
				Page.Add(FString::Printf(TEXT("%s: %s (%+d)"), *Faction.Name, *JournalCap(Faction.Band.ToString()), Faction.Reputation),
					Faction.Reputation >= 20 ? ESimJournalStyle::Good : (Faction.Reputation <= -20 ? ESimJournalStyle::Bad : ESimJournalStyle::Body));
			}
			break;
		}
		case ESimJournalTab::History:
		{
			const FSimJournal Journal = SimStory::BuildJournal(Campaign);
			Page.Add(TEXT("The story so far"), ESimJournalStyle::Header);
			if (Journal.Timeline.Num() == 0)
			{
				Page.Add(TEXT("Nothing worth a song yet."), ESimJournalStyle::Dim);
			}
			int32 Day = INDEX_NONE;
			for (int32 Index = Journal.Timeline.Num() - 1; Index >= 0; --Index)
			{
				const FSimStoryEvent& Event = Journal.Timeline[Index];
				if (Event.Day != Day)
				{
					Day = Event.Day;
					Page.Add(FString::Printf(TEXT("Day %d"), Day), ESimJournalStyle::Gold);
				}
				const int32 Hour = FMath::Clamp(FMath::FloorToInt(Event.Hour), 0, 23);
				const int32 Minute = FMath::Clamp(FMath::FloorToInt((Event.Hour - FMath::FloorToInt(Event.Hour)) * 60.0), 0, 59);
				const FString Text = Event.Text.IsEmpty() ? JournalCap(SimStory::ToString(Event.Type)) : Event.Text;
				const bool bBad = Event.Type == ESimStoryEventType::Doom || Event.Type == ESimStoryEventType::FightLost
					|| Event.Type == ESimStoryEventType::QuestFailed || Event.Type == ESimStoryEventType::HeroNearDeath;
				Page.Add(FString::Printf(TEXT("%02d:%02d  %s"), Hour, Minute, *Text), bBad ? ESimJournalStyle::Bad : ESimJournalStyle::Body, 1);
			}
			if (Journal.HookEpilogues.Num() > 0)
			{
				Page.Add(TEXT("Threads left behind"), ESimJournalStyle::Header);
				for (const FString& Line : Journal.HookEpilogues)
				{
					Page.Add(Line, ESimJournalStyle::Dim);
				}
			}
			break;
		}
		case ESimJournalTab::Party:
		{
			Page.Add(TEXT("The company"), ESimJournalStyle::Header);
			if (!Party || Party->Heroes.Num() == 0)
			{
				Page.Add(TEXT("No party yet."), ESimJournalStyle::Dim);
				break;
			}
			for (const FSimHeroState& Hero : Party->Heroes)
			{
				const FSimHeroBackground* Background = Campaign.NpcRules.FindBackground(Hero.Background);
				Page.Add(Background ? FString::Printf(TEXT("%s, %s"), *Hero.Name, *Background->Name.ToLower()) : Hero.Name,
					Hero.IsAlive() ? ESimJournalStyle::Body : ESimJournalStyle::Dim);
				if (!Hero.IsAlive())
				{
					Page.Add(TEXT("Fallen."), ESimJournalStyle::Bad, 1);
				}
				if (Background && !Background->Text.IsEmpty())
				{
					Page.Add(Background->Text, ESimJournalStyle::Dim, 1);
				}
				if (Hero.Personality.Num() > 0)
				{
					Page.Add(JournalCap(SimNpc::DescribeTraits(Campaign.NpcRules, Hero.Personality, TEXT("nothing out of the ordinary"))) + TEXT("."), ESimJournalStyle::Body, 1);
				}
				if (Hero.IsAlive() && Hero.Injuries > 0)
				{
					Page.Add(FString::Printf(TEXT("%d injur%s"), Hero.Injuries, Hero.Injuries == 1 ? TEXT("y") : TEXT("ies")), ESimJournalStyle::Bad, 1);
				}
			}
			break;
		}
		case ESimJournalTab::Legacy:
		{
			Page.Add(TEXT("Earlier campaigns"), ESimJournalStyle::Header);
			const FString ThisOne = FString::Printf(TEXT("%016llx"), static_cast<unsigned long long>(Campaign.CampaignSeed));
			int32 Shown = 0;
			if (Profile)
			{
				for (int32 Index = Profile->History.Num() - 1; Index >= 0; --Index)
				{
					const FSimCampaignRecord& Record = Profile->History[Index];
					if (Record.Id == ThisOne && Record.Outcome == ESimCampaignOutcome::Ongoing)
					{
						continue; // this campaign's own mid-run record
					}
					++Shown;
					int32 Fallen = 0;
					for (const FSimHeroRecord& Hero : Record.Heroes)
					{
						Fallen += Hero.bDied ? 1 : 0;
					}
					Page.Add(FString::Printf(TEXT("%s after %d days, %d fights won%s"), *JournalCap(SimSave::ToString(Record.Outcome)), Record.Days, Record.FightsWon,
						Fallen > 0 ? *FString::Printf(TEXT(", %d fell"), Fallen) : TEXT("")),
						Record.Outcome == ESimCampaignOutcome::Won ? ESimJournalStyle::Good : (Record.Outcome == ESimCampaignOutcome::Ongoing ? ESimJournalStyle::Body : ESimJournalStyle::Dim));
					for (int32 Deed = 0; Deed < FMath::Min(Record.Deeds.Num(), 4); ++Deed)
					{
						Page.Add(Record.Deeds[Deed], ESimJournalStyle::Dim, 1);
					}
				}
			}
			if (Shown == 0)
			{
				Page.Add(TEXT("This is the first tale."), ESimJournalStyle::Dim);
			}
			if (Profile && Profile->Parties.Num() > 0)
			{
				Page.Add(TEXT("Kept companies"), ESimJournalStyle::Header);
				for (const FSimSavedParty& Kept : Profile->Parties)
				{
					Page.Add(FString::Printf(TEXT("%s: level %d, %d campaign%s, last %s"), *Kept.Name, Kept.Level, Kept.Campaigns.Num(),
						Kept.Campaigns.Num() == 1 ? TEXT("") : TEXT("s"), SimSave::ToString(Kept.LastOutcome)),
						Kept.CanReuse() ? ESimJournalStyle::Body : ESimJournalStyle::Dim);
				}
			}
			if (Profile && Profile->Legacy.Num() > 0)
			{
				Page.Add(TEXT("Heirlooms"), ESimJournalStyle::Header);
				for (const FSimLegacyItem& Item : Profile->Legacy)
				{
					Page.Add(FString::Printf(TEXT("%s, carried by %s"), Item.Name.IsEmpty() ? *Item.ItemId.ToString() : *Item.Name, *Item.Bearer), ESimJournalStyle::Gold);
					if (!Item.Story.IsEmpty())
					{
						Page.Add(Item.Story, ESimJournalStyle::Dim, 1);
					}
				}
			}
			break;
		}
		default:
			break;
		}
		return Page.Lines;
	}
}
