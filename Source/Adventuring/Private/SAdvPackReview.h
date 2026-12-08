// Adventuring - greybox card loot review.

#pragma once

#include "CoreMinimal.h"
#include "Brushes/SlateColorBrush.h"
#include "SimBooster.h"
#include "SimRng.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SCompoundWidget.h"

struct FSimContent;
class SWrapBox;
class UAdvDeckSaveGame;

/** Running totals of everything opened since the last reset. */
struct FAdvPackStats
{
	/** Packs, chests, Legendary drops and campaign rewards opened, by SimBooster::ESimPullKind. */
	int32 Opened[static_cast<int32>(SimBooster::ESimPullKind::Count)] = {};
	int32 Cards = 0;
	int32 ByTier[4] = {};
	/** [kind][tier]. */
	int32 ByKindTier[static_cast<int32>(SimBooster::ESimPullKind::Count)][4] = {};
	int32 Mutations = 0;
	int32 FromDeck = 0;
	int32 StrongRolls = 0;
	int32 Kept = 0;
	TMap<FString, int32> RareMods;
	TMap<FString, int32> LegendMods;
};

/**
 * Pack review (deck manager, "Packs and chests"): open booster packs, chests, Legendary drops and campaign rewards
 * in bulk to review the card itemization (SimBooster). Pick a party size, Luck and class mastery, open 1 to 1000 at
 * a time, and read the last result as cards (SAdvCardView) beside running totals: tiers by source, mutations, and
 * how often each Rare and Legendary modifier came up. "Keep pulls" adds what you open to the collection (off by
 * default, so bulk review doesn't flood it). A single chest asks you to keep 1 of 3, a campaign reward 2 of its 6
 * Legendaries; what you pick there is always kept.
 */
class SAdvPackReview : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAdvPackReview) : _SaveGame(nullptr) {}
		SLATE_ARGUMENT(TSharedPtr<FSimContent>, SimContent)
		SLATE_ARGUMENT(UAdvDeckSaveGame*, SaveGame)
		/** The subclass the party is built around (the deck manager's selection). */
		SLATE_ATTRIBUTE(FName, Subclass)
		/** Called after cards went into the collection. */
		SLATE_EVENT(FSimpleDelegate, OnCollectionChanged)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	TSharedRef<SWidget> MakeCombo(TArray<TSharedPtr<FString>>& Options, int32* Value, const FText& ToolTip);

	/** The party a pack is for: the current subclass first, then one hero of each other class, up to the party size. */
	void BuildParty(TArray<SimBooster::FSimPackHero>& OutHeroes) const;
	FReply OpenPacks(int32 Count);
	FReply OpenChests(int32 Count);
	FReply KeepChestCard(int32 Index);
	FReply RollLegendaries(int32 Count);
	FReply OpenCampaignReward();
	FReply ResetStats();
	FReply DebugAddWins();
	void Count(const TArray<SimBooster::FSimPackCard>& Cards, SimBooster::ESimPullKind Kind, bool bOpened = true);
	/** Shows cards; the first Choices of them get a Keep button (a chest, the campaign reward's Legendaries). */
	void ShowCards(const TArray<SimBooster::FSimPackCard>& Cards, int32 Choices);
	bool Keep(const SimBooster::FSimPackCard& Card);
	FString StatsText() const;
	FString MasteryText() const;
	FString HeroLabel(int32 Index) const;

	TSharedPtr<FSimContent> Content;
	UAdvDeckSaveGame* SaveGame = nullptr;
	TAttribute<FName> Subclass;
	FSimpleDelegate OnCollectionChanged;
	FSimRng Rng;

	int32 PartySize = 3;      // option index: 4 heroes
	int32 LuckOption = 0;     // 0 = each preset's own
	int32 MasteryOption = 0;  // 0 = saved
	bool bKeepPulls = false;
	TArray<TSharedPtr<FString>> PartyOptions;
	TArray<TSharedPtr<FString>> LuckOptions;
	TArray<TSharedPtr<FString>> MasteryOptions;

	TArray<SimBooster::FSimPackHero> LastHeroes;
	TArray<SimBooster::FSimPackCard> LastCards;
	/** Cards still to pick from the first ChoiceCount of LastCards (a chest: 1, a campaign reward: 2). */
	int32 PicksLeft = 0;
	int32 ChoiceCount = 0;
	TSet<int32> Picked;
	FAdvPackStats Stats;
	FString Status;

	TSharedPtr<SWrapBox> CardsBox;
	FSlateColorBrush PanelBrush = FSlateColorBrush(FLinearColor(0.05f, 0.055f, 0.07f, 1.f));
};
