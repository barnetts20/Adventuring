// Adventuring - greybox card loot review.

#include "SAdvPackReview.h"

#include "AdvDeckSaveGame.h"
#include "HAL/PlatformTime.h"
#include "SAdvCardView.h"
#include "SimCardGen.h"
#include "SimContent.h"
#include "SimDeckBuild.h"
#include "SimFormulas.h"
#include "SimUnit.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace AdvPackUI
{
	const FLinearColor TextColor(0.88f, 0.88f, 0.9f);
	const FLinearColor Dim(0.55f, 0.57f, 0.62f);

	FSlateFontInfo Font(int32 Size, bool bBold = false)
	{
		return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
	}

	FText Txt(const FString& String)
	{
		return FText::FromString(String);
	}

	FString Percent(int32 Part, int32 Whole)
	{
		return Whole > 0 ? FString::Printf(TEXT("%.1f%%"), 100.0 * Part / Whole) : FString(TEXT("-"));
	}

	FString PerPack(int32 Part, int32 Packs)
	{
		return Packs > 0 ? FString::Printf(TEXT("%.2f"), static_cast<double>(Part) / Packs) : FString(TEXT("-"));
	}

	/** "Mod 12 (8.0%), Other 9 (6.0%)", most common first. */
	FString Tally(const TMap<FString, int32>& Counts, const TArray<FString>& All)
	{
		int32 Total = 0;
		for (const TPair<FString, int32>& Pair : Counts)
		{
			Total += Pair.Value;
		}
		TArray<TPair<FString, int32>> Rows;
		for (const FString& Name : All)
		{
			const int32* Found = Counts.Find(Name);
			Rows.Add(TPair<FString, int32>(Name, Found ? *Found : 0));
		}
		Rows.StableSort([](const TPair<FString, int32>& A, const TPair<FString, int32>& B) { return A.Value > B.Value; });
		TArray<FString> Parts;
		for (const TPair<FString, int32>& Row : Rows)
		{
			Parts.Add(FString::Printf(TEXT("%s %d (%s)"), *Row.Key, Row.Value, *Percent(Row.Value, Total)));
		}
		return FString::Join(Parts, TEXT(", "));
	}
}

void SAdvPackReview::Construct(const FArguments& InArgs)
{
	Content = InArgs._SimContent;
	SaveGame = InArgs._SaveGame;
	Subclass = InArgs._Subclass;
	OnCollectionChanged = InArgs._OnCollectionChanged;
	Rng = FSimRng(FPlatformTime::Cycles64(), 92);

	for (int32 Size = 1; Size <= 6; ++Size)
	{
		PartyOptions.Add(MakeShared<FString>(FString::Printf(TEXT("Party of %d (%d Uncommon + %d Rare a pack)"), Size,
			SimBooster::PackUncommons(Size), SimBooster::PackRares(Size))));
	}
	LuckOptions.Add(MakeShared<FString>(TEXT("Luck: each preset's own")));
	for (int32 Luck = -1; Luck <= 3; ++Luck)
	{
		LuckOptions.Add(MakeShared<FString>(FString::Printf(TEXT("Luck modifier %+d"), Luck)));
	}
	MasteryOptions.Add(MakeShared<FString>(TEXT("Class mastery: saved")));
	for (int32 Rank = 0; Rank <= SimBooster::MaxMasteryRank; ++Rank)
	{
		MasteryOptions.Add(MakeShared<FString>(FString::Printf(TEXT("Class mastery rank %d"), Rank)));
	}

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(&PanelBrush)
		.Padding(FMargin(8.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 6.f, 0.f))
				[
					SNew(SBox).WidthOverride(210.f)[MakeCombo(PartyOptions, &PartySize, AdvPackUI::Txt(TEXT("Heroes in the party: the selected subclass, then one of each other class")))]
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 6.f, 0.f))
				[
					SNew(SBox).WidthOverride(180.f)[MakeCombo(LuckOptions, &LuckOption, AdvPackUI::Txt(TEXT("Luck modifier for every hero, or each preset's own")))]
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 12.f, 0.f))
				[
					SNew(SBox).WidthOverride(180.f)[MakeCombo(MasteryOptions, &MasteryOption, AdvPackUI::Txt(TEXT("Class mastery for every hero, or what your save has earned")))]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SCheckBox)
					.ToolTipText(AdvPackUI::Txt(TEXT("Add what you open to the collection. Off: review only (picks from a chest or a campaign reward are always kept).")))
					.IsChecked_Lambda([this]() { return bKeepPulls ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
					.OnCheckStateChanged_Lambda([this](ECheckBoxState NewState) { bKeepPulls = NewState == ECheckBoxState::Checked; })
					[
						SNew(STextBlock).Font(AdvPackUI::Font(10)).ColorAndOpacity(FSlateColor(AdvPackUI::TextColor)).Text(AdvPackUI::Txt(TEXT("Keep pulls in the collection")))
					]
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
				[
					SNew(SButton).Text(AdvPackUI::Txt(TEXT("Open a pack"))).OnClicked_Lambda([this]() { return OpenPacks(1); })
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
				[
					SNew(SButton).Text(AdvPackUI::Txt(TEXT("10 packs"))).OnClicked_Lambda([this]() { return OpenPacks(10); })
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
				[
					SNew(SButton).Text(AdvPackUI::Txt(TEXT("100 packs"))).OnClicked_Lambda([this]() { return OpenPacks(100); })
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 16.f, 0.f))
				[
					SNew(SButton).Text(AdvPackUI::Txt(TEXT("1000 packs"))).OnClicked_Lambda([this]() { return OpenPacks(1000); })
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
				[
					SNew(SButton).Text(AdvPackUI::Txt(TEXT("Open a chest")))
					.ToolTipText(AdvPackUI::Txt(TEXT("A chest for the selected subclass: 3 Uncommons, each with a chance to be Rare; keep one")))
					.OnClicked_Lambda([this]() { return OpenChests(1); })
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 16.f, 0.f))
				[
					SNew(SButton).Text(AdvPackUI::Txt(TEXT("100 chests")))
					.ToolTipText(AdvPackUI::Txt(TEXT("100 chests, each keeping its best card (highest tier)")))
					.OnClicked_Lambda([this]() { return OpenChests(100); })
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
				[
					SNew(SButton).Text(AdvPackUI::Txt(TEXT("Legendary drop")))
					.ToolTipText(AdvPackUI::Txt(TEXT("Singleton loot: one Legendary for the selected subclass")))
					.OnClicked_Lambda([this]() { return RollLegendaries(1); })
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
				[
					SNew(SButton).Text(AdvPackUI::Txt(TEXT("20 Legendaries")))
					.ToolTipText(AdvPackUI::Txt(TEXT("20 singleton Legendary drops for the selected subclass, to review the Legendary modifiers")))
					.OnClicked_Lambda([this]() { return RollLegendaries(20); })
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 16.f, 0.f))
				[
					SNew(SButton).Text(AdvPackUI::Txt(TEXT("Campaign reward")))
					.ToolTipText(AdvPackUI::Txt(TEXT("End of a campaign: keep 2 of 6 Legendaries for the party, plus a pack of 6 Rares")))
					.OnClicked(this, &SAdvPackReview::OpenCampaignReward)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
				[
					SNew(SButton).Text(AdvPackUI::Txt(TEXT("Reset totals"))).OnClicked(this, &SAdvPackReview::ResetStats)
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton).Text(AdvPackUI::Txt(TEXT("Debug: +1 class campaign")))
					.ToolTipText(AdvPackUI::Txt(TEXT("Count a finished campaign for the selected subclass's class, to see what mastery does")))
					.OnClicked(this, &SAdvPackReview::DebugAddWins)
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
			[
				SNew(STextBlock).Font(AdvPackUI::Font(10)).ColorAndOpacity(FSlateColor(AdvPackUI::Dim)).AutoWrapText(true)
				.Text_Lambda([this]() { return AdvPackUI::Txt(MasteryText() + (Status.IsEmpty() ? FString() : FString(TEXT("\n")) + Status)); })
			]
			+ SVerticalBox::Slot().FillHeight(1.f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(0.66f).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
				[
					SNew(SScrollBox)
					+ SScrollBox::Slot()
					[
						SAssignNew(CardsBox, SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(8.f, 8.f))
					]
				]
				+ SHorizontalBox::Slot().FillWidth(0.34f)
				[
					SNew(SScrollBox)
					+ SScrollBox::Slot()
					[
						SNew(STextBlock).Font(AdvPackUI::Font(10)).ColorAndOpacity(FSlateColor(AdvPackUI::TextColor)).AutoWrapText(true)
						.Text_Lambda([this]() { return AdvPackUI::Txt(StatsText()); })
					]
				]
			]
		]
	];
}

TSharedRef<SWidget> SAdvPackReview::MakeCombo(TArray<TSharedPtr<FString>>& Options, int32* Value, const FText& ToolTip)
{
	TArray<TSharedPtr<FString>>* OptionsPtr = &Options;
	return SNew(SComboBox<TSharedPtr<FString>>)
		.OptionsSource(OptionsPtr)
		.ToolTipText(ToolTip)
		.InitiallySelectedItem(Options.IsValidIndex(*Value) ? Options[*Value] : TSharedPtr<FString>())
		.OnGenerateWidget_Lambda([](TSharedPtr<FString> Item) -> TSharedRef<SWidget>
		{
			return SNew(STextBlock).Text(AdvPackUI::Txt(Item.IsValid() ? *Item : FString()));
		})
		.OnSelectionChanged_Lambda([OptionsPtr, Value](TSharedPtr<FString> Item, ESelectInfo::Type SelectInfo)
		{
			const int32 Index = OptionsPtr->Find(Item);
			if (Index != INDEX_NONE)
			{
				*Value = Index;
			}
		})
		[
			SNew(STextBlock).Font(AdvPackUI::Font(10))
			.Text_Lambda([OptionsPtr, Value]() { return AdvPackUI::Txt(OptionsPtr->IsValidIndex(*Value) ? *(*OptionsPtr)[*Value] : FString()); })
		];
}

void SAdvPackReview::BuildParty(TArray<SimBooster::FSimPackHero>& OutHeroes) const
{
	OutHeroes.Reset();
	TArray<FName> All;
	SimDeckBuild::ListSubclasses(*Content, All);
	const int32 Size = PartySize + 1;
	TArray<FName> Party;
	TSet<FName> Classes;
	const FName First = Subclass.Get();
	if (All.Contains(First))
	{
		Party.Add(First);
		Classes.Add(SimDeckBuild::ClassOf(*Content, First));
	}
	for (const FName Each : All)
	{
		if (Party.Num() < Size && !Classes.Contains(SimDeckBuild::ClassOf(*Content, Each)))
		{
			Party.Add(Each);
			Classes.Add(SimDeckBuild::ClassOf(*Content, Each));
		}
	}
	for (const FName Each : All)
	{
		if (Party.Num() < Size && !Party.Contains(Each))
		{
			Party.Add(Each);
		}
	}

	for (const FName Each : Party)
	{
		const FSimUnitTemplate* Template = Content->FindUnit(Each);
		if (!Template)
		{
			continue;
		}
		SimBooster::FSimPackHero& Hero = OutHeroes.AddDefaulted_GetRef();
		Hero.Subclass = Each;
		Hero.Class = Template->Class;
		if (LuckOption > 0)
		{
			Hero.LuckModifier = LuckOption - 2;
		}
		else
		{
			FSimUnit Built;
			TArray<FString> Errors;
			if (FSimUnitFactory::Build(*Content, *Template, Template->Level, Built, Errors))
			{
				Hero.LuckModifier = Built.Attributes.Modifier(ESimAttribute::Luck);
			}
		}
		Hero.MasteryRank = MasteryOption > 0 ? MasteryOption - 1 : (SaveGame ? SaveGame->MasteryRank(Hero.Class) : 0);
		const FAdvSavedDeck* Active = SaveGame ? SaveGame->FindActiveDeck(Each) : nullptr;
		if (Active)
		{
			Hero.Deck = Active->Slots;
		}
		else
		{
			SimDeckBuild::DefaultSlots(*Content, Each, Hero.Deck);
		}
	}
}

FReply SAdvPackReview::OpenPacks(int32 PackCount)
{
	BuildParty(LastHeroes);
	if (LastHeroes.Num() == 0)
	{
		Status = TEXT("No party: pick a subclass first.");
		return FReply::Handled();
	}
	int32 Kept = 0;
	TArray<SimBooster::FSimPackCard> Cards;
	for (int32 Pack = 0; Pack < PackCount; ++Pack)
	{
		if (!SimBooster::OpenPack(*Content, LastHeroes, Rng, Cards))
		{
			Status = TEXT("A pack failed to open: a hero's class has no card pool.");
			break;
		}
		Count(Cards, SimBooster::ESimPullKind::Pack);
		if (bKeepPulls)
		{
			for (const SimBooster::FSimPackCard& Card : Cards)
			{
				Kept += Keep(Card) ? 1 : 0;
			}
		}
	}
	ShowCards(Cards, 0);
	if (Kept > 0 && SaveGame)
	{
		SaveGame->Save();
		OnCollectionChanged.ExecuteIfBound();
	}
	Status = FString::Printf(TEXT("Opened %d pack%s.%s"), PackCount, PackCount == 1 ? TEXT("") : TEXT("s"),
		bKeepPulls ? *FString::Printf(TEXT(" %d cards went into the collection."), Kept) : TEXT(" Review only: nothing was kept."));
	return FReply::Handled();
}

FReply SAdvPackReview::OpenChests(int32 ChestCount)
{
	BuildParty(LastHeroes);
	if (LastHeroes.Num() == 0)
	{
		Status = TEXT("No party: pick a subclass first.");
		return FReply::Handled();
	}
	LastHeroes.SetNum(1); // a chest is for one hero: the selected subclass
	TArray<SimBooster::FSimPackCard> Cards;
	int32 Kept = 0;
	for (int32 Chest = 0; Chest < ChestCount; ++Chest)
	{
		if (!SimBooster::OpenChest(*Content, LastHeroes[0], Rng, Cards))
		{
			Status = TEXT("The chest failed to open: this class has no card pool.");
			return FReply::Handled();
		}
		Count(Cards, SimBooster::ESimPullKind::Chest);
		if (ChestCount > 1 && bKeepPulls)
		{
			// Bulk: keep the best (highest tier, then quality).
			int32 Best = 0;
			for (int32 Index = 1; Index < Cards.Num(); ++Index)
			{
				if (Cards[Index].Tier > Cards[Best].Tier || (Cards[Index].Tier == Cards[Best].Tier && Cards[Index].Quality > Cards[Best].Quality))
				{
					Best = Index;
				}
			}
			Kept += Keep(Cards[Best]) ? 1 : 0;
		}
	}
	ShowCards(Cards, ChestCount == 1 ? Cards.Num() : 0);
	PicksLeft = ChestCount == 1 ? 1 : 0;
	if (Kept > 0 && SaveGame)
	{
		SaveGame->Save();
		OnCollectionChanged.ExecuteIfBound();
	}
	Status = ChestCount == 1 ? FString(TEXT("Pick one card to keep."))
		: FString::Printf(TEXT("Opened %d chests, keeping the best card of each.%s"), ChestCount,
			bKeepPulls ? *FString::Printf(TEXT(" %d went into the collection."), Kept) : TEXT(" Review only: nothing was kept."));
	return FReply::Handled();
}

FReply SAdvPackReview::RollLegendaries(int32 DropCount)
{
	BuildParty(LastHeroes);
	if (LastHeroes.Num() == 0)
	{
		Status = TEXT("No party: pick a subclass first.");
		return FReply::Handled();
	}
	LastHeroes.SetNum(1); // singleton loot for the selected subclass
	TArray<SimBooster::FSimPackCard> Cards;
	int32 Kept = 0;
	for (int32 Drop = 0; Drop < DropCount; ++Drop)
	{
		SimBooster::FSimPackCard Card;
		if (!SimBooster::RollLegendary(*Content, LastHeroes[0], 0, Rng, Card))
		{
			Status = TEXT("No Legendary: this class has no card pool.");
			return FReply::Handled();
		}
		Cards.Add(Card);
		Kept += bKeepPulls && Keep(Card) ? 1 : 0;
	}
	Count(Cards, SimBooster::ESimPullKind::Singleton, false);
	Stats.Opened[static_cast<int32>(SimBooster::ESimPullKind::Singleton)] += DropCount;
	ShowCards(Cards, 0);
	if (Kept > 0 && SaveGame)
	{
		SaveGame->Save();
		OnCollectionChanged.ExecuteIfBound();
	}
	Status = FString::Printf(TEXT("%d Legendary drop%s.%s"), DropCount, DropCount == 1 ? TEXT("") : TEXT("s"),
		bKeepPulls ? *FString::Printf(TEXT(" %d went into the collection."), Kept) : TEXT(" Review only: nothing was kept."));
	return FReply::Handled();
}

FReply SAdvPackReview::OpenCampaignReward()
{
	BuildParty(LastHeroes);
	TArray<SimBooster::FSimPackCard> Legendaries;
	TArray<SimBooster::FSimPackCard> Rares;
	if (LastHeroes.Num() == 0 || !SimBooster::CampaignReward(*Content, LastHeroes, Rng, Legendaries, Rares))
	{
		Status = TEXT("The campaign reward failed: pick a subclass, and every hero needs a class pool.");
		return FReply::Handled();
	}
	Count(Legendaries, SimBooster::ESimPullKind::Reward);
	Count(Rares, SimBooster::ESimPullKind::Reward, false);
	// The Rare pack is the party's outright; the Legendaries wait for the picks.
	int32 Kept = 0;
	if (bKeepPulls)
	{
		for (const SimBooster::FSimPackCard& Card : Rares)
		{
			Kept += Keep(Card) ? 1 : 0;
		}
	}
	TArray<SimBooster::FSimPackCard> Shown = Legendaries;
	Shown.Append(Rares);
	ShowCards(Shown, Legendaries.Num());
	PicksLeft = SimBooster::RewardLegendaryKeeps;
	if (Kept > 0 && SaveGame)
	{
		SaveGame->Save();
		OnCollectionChanged.ExecuteIfBound();
	}
	Status = FString::Printf(TEXT("Campaign reward: keep %d of the %d Legendaries. The %d Rares below are the reward's Rare pack%s."),
		SimBooster::RewardLegendaryKeeps, Legendaries.Num(), Rares.Num(),
		bKeepPulls ? TEXT(", already in the collection") : TEXT(" (review only: not kept)"));
	return FReply::Handled();
}

FReply SAdvPackReview::KeepChestCard(int32 Index)
{
	if (PicksLeft <= 0 || Index >= ChoiceCount || Picked.Contains(Index) || !LastCards.IsValidIndex(Index))
	{
		return FReply::Handled();
	}
	const SimBooster::FSimPackCard Chosen = LastCards[Index];
	const FSimCardDef* Card = Content->FindCard(Chosen.CardId);
	// A pick is always kept, whatever the review toggle says: that is the point of the choice.
	if (Keep(Chosen) && SaveGame)
	{
		SaveGame->Save();
		OnCollectionChanged.ExecuteIfBound();
	}
	Picked.Add(Index);
	--PicksLeft;
	Status = PicksLeft > 0 ? FString::Printf(TEXT("Kept %s. Pick %d more."), Card ? *Card->Name : *Chosen.CardId.ToString(), PicksLeft)
		: FString::Printf(TEXT("Kept %s."), Card ? *Card->Name : *Chosen.CardId.ToString());
	const int32 Left = PicksLeft;
	const TSet<int32> Already = Picked;
	ShowCards(LastCards, Left > 0 ? ChoiceCount : 0);
	PicksLeft = Left;
	Picked = Already;
	return FReply::Handled();
}

FReply SAdvPackReview::ResetStats()
{
	Stats = FAdvPackStats();
	Status = TEXT("Totals reset.");
	return FReply::Handled();
}

FReply SAdvPackReview::DebugAddWins()
{
	const FName Class = SimDeckBuild::ClassOf(*Content, Subclass.Get());
	if (SaveGame && !Class.IsNone())
	{
		SaveGame->ClassCampaigns.FindOrAdd(Class) += 1;
		SaveGame->Save();
		Status = FString::Printf(TEXT("Debug: %s has %d finished campaigns now."), *Class.ToString(), SaveGame->CampaignsWith(Class));
	}
	return FReply::Handled();
}

void SAdvPackReview::Count(const TArray<SimBooster::FSimPackCard>& Cards, SimBooster::ESimPullKind Kind, bool bOpened)
{
	const int32 KindIndex = static_cast<int32>(Kind);
	Stats.Opened[KindIndex] += bOpened ? 1 : 0;
	for (const SimBooster::FSimPackCard& Card : Cards)
	{
		const int32 Tier = FMath::Clamp(Card.Tier, 0, 3);
		++Stats.Cards;
		++Stats.ByTier[Tier];
		++Stats.ByKindTier[KindIndex][Tier];
		Stats.Mutations += Card.MutatedSlot > 0 ? 1 : 0;
		Stats.FromDeck += Card.bFromDeck ? 1 : 0;
		if (const FSimCardDef* Def = Content->FindCard(Card.CardId))
		{
			for (const FSimCardTierLine& Line : Def->TierLines)
			{
				if (Line.Tier == 2) { Stats.RareMods.FindOrAdd(Line.Modifier) += 1; }
				if (Line.Tier == 3) { Stats.LegendMods.FindOrAdd(Line.Modifier) += 1; }
				Stats.StrongRolls += Line.bStrong ? 1 : 0;
			}
		}
	}
}

bool SAdvPackReview::Keep(const SimBooster::FSimPackCard& Card)
{
	if (!SaveGame || !SaveGame->AddOwned(*Content, Card.CardId, Card.MutatedSlot))
	{
		return false;
	}
	++Stats.Kept;
	return true;
}

void SAdvPackReview::ShowCards(const TArray<SimBooster::FSimPackCard>& Cards, int32 Choices)
{
	LastCards = Cards;
	ChoiceCount = FMath::Min(Choices, Cards.Num());
	PicksLeft = 0;
	Picked.Reset();
	if (!CardsBox.IsValid())
	{
		return;
	}
	CardsBox->ClearChildren();
	for (int32 Index = 0; Index < Cards.Num(); ++Index)
	{
		const SimBooster::FSimPackCard& Card = Cards[Index];
		FString Note = FString::Printf(TEXT("%s, %s"), *HeroLabel(Card.Hero), SimBooster::KindName(Card.Kind));
		if (Card.MutatedSlot > 0)
		{
			Note += FString::Printf(TEXT(", mutated to %d"), Card.MutatedSlot);
		}
		TSharedRef<SVerticalBox> Column = SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SAdvCardView).SimContent(Content.Get()).CardId(Card.CardId).SlotNumber(Card.MutatedSlot).Note(Note).Scale(0.85f)
			];
		if (Index < ChoiceCount)
		{
			Column->AddSlot().AutoHeight().HAlign(HAlign_Center).Padding(FMargin(0.f, 4.f, 0.f, 0.f))
			[
				SNew(SButton)
				.Text_Lambda([this, Index]() { return AdvPackUI::Txt(Picked.Contains(Index) ? TEXT("Kept") : TEXT("Keep this one")); })
				.IsEnabled_Lambda([this, Index]() { return PicksLeft > 0 && !Picked.Contains(Index); })
				.OnClicked_Lambda([this, Index]() { return KeepChestCard(Index); })
			];
		}
		CardsBox->AddSlot()[Column];
	}
}

FString SAdvPackReview::HeroLabel(int32 Index) const
{
	if (!LastHeroes.IsValidIndex(Index))
	{
		return FString();
	}
	const FSimUnitTemplate* Template = Content->FindUnit(LastHeroes[Index].Subclass);
	FString Label = Template ? Template->Name : LastHeroes[Index].Subclass.ToString();
	int32 Paren = INDEX_NONE;
	if (Label.FindChar(TEXT('('), Paren))
	{
		Label = Label.Left(Paren).TrimEnd();
	}
	return Label;
}

FString SAdvPackReview::MasteryText() const
{
	const FName Class = SimDeckBuild::ClassOf(*Content, Subclass.Get());
	const FSimClassDef* ClassDef = Content->FindClass(Class);
	if (!SaveGame || !ClassDef)
	{
		return FString();
	}
	const int32 Campaigns = SaveGame->CampaignsWith(Class);
	const int32 Rank = SimBooster::MasteryRank(Campaigns);
	const int32 Next = SimBooster::CampaignsForNextRank(Campaigns);
	const int32* Fights = SaveGame->ClassFights.Find(Class);
	FString Text = FString::Printf(TEXT("%s mastery: rank %d, %d campaign%s finished%s; %d of %d fights won. "), *ClassDef->Name, Rank,
		Campaigns, Campaigns == 1 ? TEXT("") : TEXT("s"), Next > 0 ? *FString::Printf(TEXT(" (rank %d at %d)"), Rank + 1, Next) : TEXT(""),
		SaveGame->WinsWith(Class), Fights ? *Fights : 0);
	Text += Rank > 0 ? FString::Printf(TEXT("Its loot rolls +%d on quality and chest Rares."), Rank)
		: FString(TEXT("Mastery adds to this class's loot quality and chest Rares."));
	return Text;
}

FString SAdvPackReview::StatsText() const
{
	const FAdvPackStats& S = Stats;
	if (S.Cards == 0)
	{
		return TEXT("Open some loot: totals show here.\n\n"
			"A pack has one Uncommon for each hero and one Rare for every two (a party of 4: 4 Uncommons, 2 Rares). No Commons, no Legendaries.\n\n"
			"A chest is 3 Uncommons for one hero, each with a chance to be Rare; keep one.\n\n"
			"Legendaries come only as single drops, and at the end of a campaign: keep 2 of 6, plus a pack of 6 Rares.\n\n"
			"Half the pulls come from the hero's own deck, so drops upgrade cards it plays.");
	}
	static const TCHAR* const Kinds[] = { TEXT("Packs"), TEXT("Chests"), TEXT("Legendary drops"), TEXT("Campaign rewards") };
	static_assert(UE_ARRAY_COUNT(Kinds) == static_cast<int32>(SimBooster::ESimPullKind::Count), "Kind labels");
	FString Out = FString::Printf(TEXT("%d cards\n"), S.Cards);
	for (int32 Kind = 0; Kind < UE_ARRAY_COUNT(Kinds); ++Kind)
	{
		const int32 Total = S.ByKindTier[Kind][0] + S.ByKindTier[Kind][1] + S.ByKindTier[Kind][2] + S.ByKindTier[Kind][3];
		if (Total == 0)
		{
			continue;
		}
		Out += FString::Printf(TEXT("\n%s: %d opened, %d cards. Uncommon %d, Rare %d, Legendary %d"), Kinds[Kind], S.Opened[Kind], Total,
			S.ByKindTier[Kind][1], S.ByKindTier[Kind][2], S.ByKindTier[Kind][3]);
		if (S.Opened[Kind] > 0)
		{
			Out += FString::Printf(TEXT(" (%s Rares each)"), *AdvPackUI::PerPack(S.ByKindTier[Kind][2], S.Opened[Kind]));
		}
	}
	Out += FString::Printf(TEXT("\n\nMutations: %d.  From the hero's deck: %s.  Kept: %d."),
		S.Mutations, *AdvPackUI::Percent(S.FromDeck, S.Cards), S.Kept);

	TArray<FString> RareNames;
	TArray<FString> LegendNames;
	SimCardGen::AllModifierNames(RareNames, LegendNames);
	int32 Lines = 0;
	for (const TPair<FString, int32>& Pair : S.RareMods) { Lines += Pair.Value; }
	for (const TPair<FString, int32>& Pair : S.LegendMods) { Lines += Pair.Value; }
	Out += FString::Printf(TEXT("\nStronger rolls on Rare and Legendary lines: %s."), *AdvPackUI::Percent(S.StrongRolls, Lines));
	Out += TEXT("\n\nRare modifiers: ") + AdvPackUI::Tally(S.RareMods, RareNames);
	Out += TEXT("\n\nLegendary modifiers: ") + AdvPackUI::Tally(S.LegendMods, LegendNames);
	return Out;
}
