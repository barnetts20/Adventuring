// Adventuring - the journal screen's text (narrative foundations step 6: journal and history UI).

#pragma once

#include "CoreMinimal.h"

struct FSimWorldCampaign;
struct FSimPartyState;
struct FSimProfile;

/** The journal's pages. */
enum class ESimJournalTab : uint8
{
	/** Open quests (step, objectives, deadline, what is known), then finished ones. */
	Quests,
	/** Threat clocks the party knows of, and standing with each faction. */
	Threats,
	/** This campaign's notable events, newest first, by day. */
	History,
	/** The heroes: background, personality, wounds. */
	Party,
	/** Earlier campaigns, kept parties and legacy items (the profile). */
	Legacy,

	Count
};

/** How a line is shown; the screen picks the font and colour. */
enum class ESimJournalStyle : uint8
{
	Header,
	Body,
	Dim,
	Good,
	Bad,
	Gold
};

struct ADVENTURINGSIM_API FSimJournalLine
{
	FString Text;
	ESimJournalStyle Style = ESimJournalStyle::Body;
	/** Nesting under the line above (0: none). */
	int32 Indent = 0;
};

/**
 * The journal as lines of text, page by page, so the greybox screen only lays them out and tests can read them.
 * Built from SimStory::BuildJournal (quests, clocks, factions, timeline), the party and the profile.
 */
namespace SimJournalView
{
	ADVENTURINGSIM_API const TCHAR* TabName(ESimJournalTab Tab);
	/** A clock as a bar: "[####----]". */
	ADVENTURINGSIM_API FString ClockBar(int32 Filled, int32 Segments);
	/** A page. Party and Profile may be null (their pages then say there is nothing to show). */
	ADVENTURINGSIM_API TArray<FSimJournalLine> Lines(ESimJournalTab Tab, const FSimWorldCampaign& Campaign, const FSimPartyState* Party,
		const FSimProfile* Profile);
}
