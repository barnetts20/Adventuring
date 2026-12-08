// Adventuring - greybox deck management.

#include "SAdvDeckManager.h"
#include "AdvDeckSaveGame.h"
#include "SAdvCardView.h"
#include "SAdvPackReview.h"
#include "HAL/PlatformTime.h"
#include "Misc/Paths.h"
#include "SimCardDefs.h"
#include "SimCardGen.h"
#include "SimContentLoader.h"
#include "SimFormulas.h"
#include "SimTypes.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SNullWidget.h"
#include "Widgets/SToolTip.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/STableRow.h"
#include "Widgets/Views/STableViewBase.h"

namespace AdvDeckUI
{
	const FLinearColor TextColor(0.88f, 0.88f, 0.9f);
	const FLinearColor Dim(0.55f, 0.57f, 0.62f);
	const FLinearColor Good(0.4f, 0.9f, 0.45f);
	const FLinearColor Bad(1.f, 0.4f, 0.35f);
	const FLinearColor Gold(1.f, 0.82f, 0.35f);
	const FLinearColor Mutated(0.85f, 0.55f, 1.f);

	FSlateFontInfo Font(int32 Size, bool bBold = false)
	{
		return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
	}

	FText Txt(const FString& String)
	{
		return FText::FromString(String);
	}

	FLinearColor RarityColor(int32 Tier)
	{
		switch (Tier)
		{
		case 1: return FLinearColor(0.35f, 0.85f, 0.4f);
		case 2: return FLinearColor(0.4f, 0.65f, 1.f);
		case 3: return FLinearColor(1.f, 0.6f, 0.18f);
		default: return FLinearColor(0.86f, 0.86f, 0.86f);
		}
	}

	FLinearColor BandColor(int32 Slot)
	{
		switch (SimFormulas::SlotBand(Slot))
		{
		case 0: return FLinearColor(0.95f, 0.5f, 0.42f);
		case 1: return FLinearColor(0.45f, 0.85f, 0.95f);
		case 2: return FLinearColor(0.78f, 0.58f, 1.f);
		case 3: return FLinearColor(0.5f, 0.88f, 0.5f);
		case 4: return FLinearColor(0.88f, 0.82f, 0.45f);
		default: return Dim;
		}
	}

	TSharedRef<SWidget> Header(const FString& Label)
	{
		return SNew(STextBlock).Font(Font(13, true)).ColorAndOpacity(FSlateColor(TextColor)).Text(Txt(Label));
	}
}


void SAdvDeckManager::Construct(const FArguments& InArgs)
{
	OnCloseDelegate = InArgs._OnClose;
	OnRestartFightDelegate = InArgs._OnRestartFight;
	DebugRng = FSimRng(FPlatformTime::Cycles64(), 91);

	Content = MakeShared<FSimContent>();
	TArray<FString> LoadErrors;
	const bool bLoaded = FSimContentLoader::LoadFromDirectory(FPaths::Combine(FPaths::ProjectDir(), TEXT("SimData")), *Content, LoadErrors);
	SaveGame.Reset(UAdvDeckSaveGame::LoadOrCreate());
	SaveGame->GetOwned(Owned);

	TArray<FName> Subclasses;
	SimDeckBuild::ListSubclasses(*Content, Subclasses);
	for (const FName Each : Subclasses)
	{
		SubclassItems.Add(MakeShared<FName>(Each));
		for (const FName Entry : Content->FindUnit(Each)->DeckSwaps)
		{
			FName CardId;
			int32 MutatedSlot = 0;
			if (SimDeck::ParseSwap(Entry, CardId, MutatedSlot))
			{
				SubclassCards.FindOrAdd(CardId) = Each;
			}
		}
	}
	for (int32 Slot = 1; Slot <= SimFormulas::DeckSlots; ++Slot)
	{
		TSharedPtr<FAdvSlotRow> Row = MakeShared<FAdvSlotRow>();
		Row->Slot = Slot;
		SlotItems.Add(Row);
	}

	SlotFilterOptions.Add(MakeShared<FString>(TEXT("This slot")));
	SlotFilterOptions.Add(MakeShared<FString>(TEXT("This slot's band")));
	SlotFilterOptions.Add(MakeShared<FString>(TEXT("All slots")));
	RarityOptions.Add(MakeShared<FString>(TEXT("Any rarity")));
	for (int32 Tier = 0; Tier <= 3; ++Tier)
	{
		RarityOptions.Add(MakeShared<FString>(SimFormulas::RarityName(Tier)));
	}
	LeanOptions.Add(MakeShared<FString>(TEXT("Any subclass")));
	LeanOptions.Add(MakeShared<FString>(TEXT("This subclass")));
	LeanOptions.Add(MakeShared<FString>(TEXT("Base deck")));
	LeanOptions.Add(MakeShared<FString>(TEXT("Other subclass")));
	LeanOptions.Add(MakeShared<FString>(TEXT("Neutral")));
	TArray<FName> AllTags;
	for (const TPair<FName, FSimCardDef>& Pair : Content->Cards)
	{
		if (Pair.Value.Number > 0)
		{
			for (const FName EachTag : Pair.Value.Tags)
			{
				AllTags.AddUnique(EachTag);
			}
		}
	}
	AllTags.Sort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
	TagOptions.Add(MakeShared<FString>(TEXT("Any tag")));
	for (const FName EachTag : AllTags)
	{
		TagOptions.Add(MakeShared<FString>(EachTag.ToString()));
	}

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(&BackgroundBrush)
		.Padding(FMargin(16.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					SNew(STextBlock).Font(AdvDeckUI::Font(18, true)).ColorAndOpacity(FSlateColor(AdvDeckUI::TextColor)).Text(AdvDeckUI::Txt(TEXT("Deck manager")))
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(8.f, 0.f))
				[
					SNew(STextBlock).Font(AdvDeckUI::Font(10)).ColorAndOpacity(FSlateColor(AdvDeckUI::Dim))
					.Text(AdvDeckUI::Txt(TEXT("Changes save as you make them. Active decks are used from the next fight.   Esc: close")))
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
				[
					SNew(SButton)
					.Text_Lambda([this]() { return AdvDeckUI::Txt(ViewIndex == 0 ? TEXT("Packs and chests") : TEXT("Back to decks")); })
					.ToolTipText(AdvDeckUI::Txt(TEXT("Open booster packs and chests in bulk to review the card itemization")))
					.OnClicked(this, &SAdvDeckManager::TogglePacks)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
				[
					SNew(SButton).Text(AdvDeckUI::Txt(TEXT("Restart fight with active decks"))).OnClicked(this, &SAdvDeckManager::RestartFight)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(4.f, 0.f))
				[
					SNew(SButton).Text(AdvDeckUI::Txt(TEXT("Close"))).OnClicked(this, &SAdvDeckManager::Close)
				]
			]
			+ SVerticalBox::Slot().FillHeight(1.f)
			[
				SNew(SWidgetSwitcher)
				.WidgetIndex_Lambda([this]() { return ViewIndex; })
				+ SWidgetSwitcher::Slot()
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(0.21f).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
					[
						MakeLeftPanel()
					]
					+ SHorizontalBox::Slot().FillWidth(0.34f).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
					[
						MakeSlotPanel()
					]
					+ SHorizontalBox::Slot().FillWidth(0.45f)
					[
						MakePoolPanel()
					]
				]
				+ SWidgetSwitcher::Slot()
				[
					SNew(SAdvPackReview)
					.SimContent(Content)
					.SaveGame(SaveGame.Get())
					.Subclass_Lambda([this]() { return Subclass; })
					.OnCollectionChanged(this, &SAdvDeckManager::OnCollectionChanged)
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(11))
				.Text_Lambda([this]() { return AdvDeckUI::Txt(StatusText); })
				.ColorAndOpacity_Lambda([this]() { return FSlateColor(bStatusError ? AdvDeckUI::Bad : AdvDeckUI::Dim); })
			]
		]
	];

	if (!bLoaded)
	{
		SetStatus(FString::Printf(TEXT("SimData failed to load (%s); see the output log"), LoadErrors.Num() > 0 ? *LoadErrors[0] : TEXT("?")), true);
	}
	else
	{
		SetStatus(TEXT("Pick a slot to see every card that fits it. Double-click a card to put it in the deck."));
	}

	FName Initial = Subclasses.Num() > 0 ? Subclasses[0] : NAME_None;
	if (Subclasses.Contains(InArgs._InitialSubclass))
	{
		Initial = InArgs._InitialSubclass;
	}
	if (!Initial.IsNone())
	{
		SelectSubclass(Initial);
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Layout

TSharedRef<SWidget> SAdvDeckManager::MakeLeftPanel()
{
	return SNew(SBorder)
		.BorderImage(&PanelBrush)
		.Padding(FMargin(8.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 4.f))
			[
				AdvDeckUI::Header(TEXT("Subclass"))
			]
			+ SVerticalBox::Slot().FillHeight(0.42f)
			[
				SAssignNew(SubclassList, SListView<TSharedPtr<FName>>)
				.ListItemsSource(&SubclassItems)
				.SelectionMode(ESelectionMode::Single)
				.OnGenerateRow(this, &SAdvDeckManager::MakeSubclassRow)
				.OnSelectionChanged(this, &SAdvDeckManager::OnSubclassSelected)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 10.f, 0.f, 4.f))
			[
				AdvDeckUI::Header(TEXT("Decks"))
			]
			+ SVerticalBox::Slot().FillHeight(0.58f)
			[
				SAssignNew(DeckList, SListView<TSharedPtr<FAdvDeckRow>>)
				.ListItemsSource(&DeckItems)
				.SelectionMode(ESelectionMode::Single)
				.OnGenerateRow(this, &SAdvDeckManager::MakeDeckRow)
				.OnSelectionChanged(this, &SAdvDeckManager::OnDeckSelected)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 0.f))
			[
				SNew(SEditableTextBox)
				.HintText(AdvDeckUI::Txt(TEXT("Deck name (Enter to rename)")))
				.ToolTipText(AdvDeckUI::Txt(TEXT("Rename the selected deck. The default deck can't be renamed; copy it first.")))
				.Text_Lambda([this]()
				{
					const FAdvSavedDeck* Deck = CurrentDeck();
					return AdvDeckUI::Txt(Deck ? Deck->Name : FString(TEXT("Default deck")));
				})
				.IsEnabled_Lambda([this]() { return CurrentDeck() != nullptr; })
				.OnTextCommitted(this, &SAdvDeckManager::RenameDeck)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 0.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 2.f, 0.f))
				[
					SNew(SButton).HAlign(HAlign_Center).Text(AdvDeckUI::Txt(TEXT("New")))
					.ToolTipText(AdvDeckUI::Txt(TEXT("A new deck for this subclass, starting from its default deck")))
					.OnClicked(this, &SAdvDeckManager::NewDeck)
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(2.f, 0.f))
				[
					SNew(SButton).HAlign(HAlign_Center).Text(AdvDeckUI::Txt(TEXT("Copy")))
					.ToolTipText(AdvDeckUI::Txt(TEXT("A new deck with the selected deck's cards")))
					.OnClicked(this, &SAdvDeckManager::CopyDeck)
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(2.f, 0.f, 0.f, 0.f))
				[
					SNew(SButton).HAlign(HAlign_Center)
					.Text_Lambda([this]() { return AdvDeckUI::Txt(bConfirmDelete ? TEXT("Sure?") : TEXT("Delete")); })
					.ToolTipText(AdvDeckUI::Txt(TEXT("Delete the selected deck (click twice). The default deck can't be deleted.")))
					.IsEnabled_Lambda([this]() { return CurrentDeck() != nullptr; })
					.OnClicked(this, &SAdvDeckManager::DeleteDeck)
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.f, 0.f, 0.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 2.f, 0.f))
				[
					SNew(SButton).HAlign(HAlign_Center).Text(AdvDeckUI::Txt(TEXT("Make active")))
					.ToolTipText(AdvDeckUI::Txt(TEXT("This subclass fights with the selected deck")))
					.IsEnabled_Lambda([this]() { return !IsActive(DeckId, CurrentDeck() == nullptr); })
					.OnClicked(this, &SAdvDeckManager::MakeActive)
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(2.f, 0.f, 0.f, 0.f))
				[
					SNew(SButton).HAlign(HAlign_Center).Text(AdvDeckUI::Txt(TEXT("Reset to default")))
					.ToolTipText(AdvDeckUI::Txt(TEXT("Put the default deck's card back in every slot of the selected deck")))
					.IsEnabled_Lambda([this]() { return CurrentDeck() != nullptr; })
					.OnClicked(this, &SAdvDeckManager::ResetDeckToDefault)
				]
			]
		];
}

TSharedRef<SWidget> SAdvDeckManager::MakeSlotPanel()
{
	return SNew(SBorder)
		.BorderImage(&PanelBrush)
		.Padding(FMargin(8.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(13, true)).ColorAndOpacity(FSlateColor(AdvDeckUI::TextColor))
				.Text_Lambda([this]()
				{
					const FAdvSavedDeck* Deck = CurrentDeck();
					const FString Name = Deck ? Deck->Name : FString::Printf(TEXT("%s default deck"), *SubclassLabel(Subclass));
					return AdvDeckUI::Txt(IsActive(DeckId, Deck == nullptr) ? Name + TEXT("   (active)") : Name);
				})
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 2.f))
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(10))
				.Text_Lambda([this]() { return AdvDeckUI::Txt(DeckSummary); })
				.ColorAndOpacity_Lambda([this]() { return FSlateColor(bDeckLegal ? AdvDeckUI::Good : AdvDeckUI::Bad); })
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(9)).ColorAndOpacity(FSlateColor(AdvDeckUI::Dim)).AutoWrapText(true)
				.Text_Lambda([this]()
				{
					const FSimUnitTemplate* Template = CurrentTemplate();
					const int32 Level = Template ? Template->Level : 1;
					return AdvDeckUI::Txt(FString::Printf(TEXT("Level %d preset: plays up to %s. Uncommon lines unlock at level %d, Rare at %d, Legendary at %d; a higher card plays with the lines unlocked so far."),
						Level, SimFormulas::RarityName(SimFormulas::MaxCardTier(Level)), SimFormulas::UncommonUnlockLevel, SimFormulas::RareUnlockLevel, SimFormulas::LegendaryUnlockLevel));
				})
			]
			+ SVerticalBox::Slot().FillHeight(1.f)
			[
				SAssignNew(SlotList, SListView<TSharedPtr<FAdvSlotRow>>)
				.ListItemsSource(&SlotItems)
				.SelectionMode(ESelectionMode::Single)
				.OnGenerateRow(this, &SAdvDeckManager::MakeSlotRow)
				.OnSelectionChanged(this, &SAdvDeckManager::OnSlotSelected)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 0.f))
			[
				SNew(SBorder)
				.BorderImage(&BackgroundBrush)
				.Padding(FMargin(6.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 8.f, 0.f))
					[
						SAssignNew(SlotCardBox, SBox)
					]
					+ SHorizontalBox::Slot().FillWidth(1.f)
					[
						SNew(STextBlock).Font(AdvDeckUI::Font(10)).ColorAndOpacity(FSlateColor(AdvDeckUI::TextColor)).AutoWrapText(true)
						.Text_Lambda([this]()
						{
							const TArray<FName>& Slots = CurrentSlots();
							const FSimCardDef* Card = Slots.IsValidIndex(SelectedSlot - 1) ? Content->FindCard(Slots[SelectedSlot - 1]) : nullptr;
							if (!Card)
							{
								return AdvDeckUI::Txt(TEXT("Pick a slot."));
							}
							const FSimUnitTemplate* Template = CurrentTemplate();
							const int32 Tier = SimDeckBuild::CardTier(*Content, Card->Id);
							FString Detail = FString::Printf(TEXT("Slot %d (%s): %s, %s %s, %s"), SelectedSlot, SimDeckBuild::BandName(SelectedSlot),
								*Card->Name, SimFormulas::RarityName(Tier), SimEnums::ToString(Card->Slot), *CostText(*Card));
							if (PlayedTier(Card->Id) < Tier)
							{
								Detail += FString::Printf(TEXT("\nPlays as %s at level %d."), SimFormulas::RarityName(PlayedTier(Card->Id)), Template ? Template->Level : 1);
							}
							if (Template)
							{
								const ESimWeaponTags Missing = SimDeckBuild::MissingGear(*Card, SimDeckBuild::GearTags(*Content, *Template));
								if (Missing != ESimWeaponTags::None)
								{
									// Two loadouts (Sam 2026-12-02): the card can't be played until the weapon is equipped.
									const bool bRangedSlot = EnumHasAnyFlags(Missing, ESimWeaponTags::Ranged | ESimWeaponTags::Thrown);
									Detail += FString::Printf(TEXT("\nNeeds a %s weapon equipped%s: it can't be played until the hero equips one."),
										*SimEnums::ToString(Missing), bRangedSlot ? TEXT(" (ranged slot)") : TEXT(""));
								}
							}
							return AdvDeckUI::Txt(Detail);
						})
					]
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 0.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 2.f, 0.f))
				[
					SNew(SButton).HAlign(HAlign_Center).Text(AdvDeckUI::Txt(TEXT("Reset slot to default")))
					.ToolTipText(AdvDeckUI::Txt(TEXT("Put this subclass's default card back in the selected slot")))
					.OnClicked(this, &SAdvDeckManager::ResetSlot)
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(2.f, 0.f, 0.f, 0.f))
				[
					SNew(SButton).HAlign(HAlign_Center).Text(AdvDeckUI::Txt(TEXT("Debug: roll a drop")))
					.ToolTipText(AdvDeckUI::Txt(TEXT("Debug: roll a drop (Uncommon or better) of the selected slot's card into the collection, as loot will")))
					.OnClicked(this, &SAdvDeckManager::DebugRollDrop)
				]
			]
		];
}

TSharedRef<SWidget> SAdvDeckManager::MakePoolPanel()
{
	return SNew(SBorder)
		.BorderImage(&PanelBrush)
		.Padding(FMargin(8.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f)
				[
					AdvDeckUI::Header(TEXT("Card pool"))
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(STextBlock).Font(AdvDeckUI::Font(10)).ColorAndOpacity(FSlateColor(AdvDeckUI::Dim))
					.Text_Lambda([this]()
					{
						const FSimClassDef* ClassDef = Content->FindClass(CurrentClass());
						return AdvDeckUI::Txt(FString::Printf(TEXT("%d of %d cards in the %s pool"), PoolItems.Num(), PoolTotal, ClassDef ? *ClassDef->Name : TEXT("class")));
					})
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 4.f))
			[
				SNew(SSearchBox)
				.HintText(AdvDeckUI::Txt(TEXT("Search name, rules text, tags, resource, subclass, #slot...")))
				.OnTextChanged_Lambda([this](const FText& NewText)
				{
					SearchText = NewText.ToString();
					RefreshPool();
				})
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 4.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 4.f, 0.f))
				[
					MakeCombo(SlotFilterOptions, &SlotFilter, AdvDeckUI::Txt(TEXT("Which slots to show: the one picked in the deck, its role band, or all 25")))
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 4.f, 0.f))
				[
					MakeCombo(RarityOptions, &RarityFilter, AdvDeckUI::Txt(TEXT("Rarity (cards above Common show once owned)")))
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 4.f, 0.f))
				[
					MakeCombo(TagOptions, &TagFilter, AdvDeckUI::Txt(TEXT("Keyword tag")))
				]
				+ SHorizontalBox::Slot().FillWidth(1.f)
				[
					MakeCombo(LeanOptions, &LeanFilter, AdvDeckUI::Txt(TEXT("Whose default deck the card comes from: this subclass, the class base deck, the other subclass, or none (Neutral: the generic pool and class cards no default deck starts with)")))
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 12.f, 0.f))
				[
					MakeToggle(&bUsableOnly, AdvDeckUI::Txt(TEXT("Usable with preset gear")), AdvDeckUI::Txt(TEXT("Hide cards that need a weapon or shield the preset doesn't carry")))
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 12.f, 0.f))
				[
					MakeToggle(&bHideInDeck, AdvDeckUI::Txt(TEXT("Hide cards in this deck")), AdvDeckUI::Txt(TEXT("Only show cards you could swap in")))
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					MakeToggle(&bOwnedOnly, AdvDeckUI::Txt(TEXT("Owned only")), AdvDeckUI::Txt(TEXT("Only cards from the collection (drops, mutated copies)")))
				]
			]
			+ SVerticalBox::Slot().FillHeight(1.f)
			[
				SAssignNew(PoolList, SListView<TSharedPtr<FAdvPoolRow>>)
				.ListItemsSource(&PoolItems)
				.SelectionMode(ESelectionMode::Single)
				.OnGenerateRow(this, &SAdvDeckManager::MakePoolRow)
				.OnMouseButtonDoubleClick(this, &SAdvDeckManager::OnPoolDoubleClicked)
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 0.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SButton).Text(AdvDeckUI::Txt(TEXT("Put in its slot")))
					.IsEnabled_Lambda([this]() { return PoolList.IsValid() && PoolList->GetNumItemsSelected() > 0; })
					.OnClicked(this, &SAdvDeckManager::UseSelectedPoolCard)
				]
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(FMargin(8.f, 0.f, 0.f, 0.f))
				[
					SNew(STextBlock).Font(AdvDeckUI::Font(9)).ColorAndOpacity(FSlateColor(AdvDeckUI::Dim)).AutoWrapText(true)
					.Text(AdvDeckUI::Txt(TEXT("A card fits only the slot of its number. Every class Common is yours; Uncommon and up come from drops. A mutated copy fits the slot it mutated into.")))
				]
			]
		];
}

TSharedRef<SWidget> SAdvDeckManager::MakeCombo(TArray<TSharedPtr<FString>>& Options, int32* Value, const FText& ToolTip)
{
	TArray<TSharedPtr<FString>>* OptionsPtr = &Options;
	return SNew(SComboBox<TSharedPtr<FString>>)
		.OptionsSource(OptionsPtr)
		.ToolTipText(ToolTip)
		.InitiallySelectedItem(Options.IsValidIndex(*Value) ? Options[*Value] : TSharedPtr<FString>())
		.OnGenerateWidget_Lambda([](TSharedPtr<FString> Item) -> TSharedRef<SWidget>
		{
			return SNew(STextBlock).Text(AdvDeckUI::Txt(Item.IsValid() ? *Item : FString()));
		})
		.OnSelectionChanged_Lambda([this, OptionsPtr, Value](TSharedPtr<FString> Item, ESelectInfo::Type SelectInfo)
		{
			const int32 Index = OptionsPtr->Find(Item);
			if (Index != INDEX_NONE && Index != *Value)
			{
				*Value = Index;
				RefreshPool();
			}
		})
		[
			SNew(STextBlock).Font(AdvDeckUI::Font(10))
			.Text_Lambda([OptionsPtr, Value]() { return AdvDeckUI::Txt(OptionsPtr->IsValidIndex(*Value) ? *(*OptionsPtr)[*Value] : FString()); })
		];
}

TSharedRef<SWidget> SAdvDeckManager::MakeToggle(bool* Value, const FText& Label, const FText& ToolTip)
{
	return SNew(SCheckBox)
		.ToolTipText(ToolTip)
		.IsChecked_Lambda([Value]() { return *Value ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
		.OnCheckStateChanged_Lambda([this, Value](ECheckBoxState NewState)
		{
			*Value = NewState == ECheckBoxState::Checked;
			RefreshPool();
		})
		[
			SNew(STextBlock).Font(AdvDeckUI::Font(10)).ColorAndOpacity(FSlateColor(AdvDeckUI::TextColor)).Text(Label)
		];
}

// ---------------------------------------------------------------------------------------------------------------------
// Rows

TSharedRef<ITableRow> SAdvDeckManager::MakeSubclassRow(TSharedPtr<FName> Item, const TSharedRef<STableViewBase>& Owner)
{
	const FSimUnitTemplate* Template = Content->FindUnit(*Item);
	const FSimClassDef* ClassDef = Template ? Content->FindClass(Template->Class) : nullptr;
	return SNew(STableRow<TSharedPtr<FName>>, Owner)
		.Padding(FMargin(4.f, 2.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(11, true)).ColorAndOpacity(FSlateColor(AdvDeckUI::TextColor)).Text(AdvDeckUI::Txt(SubclassLabel(*Item)))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(10)).ColorAndOpacity(FSlateColor(AdvDeckUI::Dim)).Text(AdvDeckUI::Txt(ClassDef ? ClassDef->Name : FString()))
			]
		];
}

TSharedRef<ITableRow> SAdvDeckManager::MakeDeckRow(TSharedPtr<FAdvDeckRow> Item, const TSharedRef<STableViewBase>& Owner)
{
	const FAdvSavedDeck* Deck = Item->bDefault ? nullptr : SaveGame->FindDeck(Item->Id);
	int32 Changed = 0;
	if (Deck)
	{
		for (int32 Index = 0; Index < Deck->Slots.Num(); ++Index)
		{
			Changed += DefaultSlots.IsValidIndex(Index) && DefaultSlots[Index] != Deck->Slots[Index] ? 1 : 0;
		}
	}
	const FString Name = Deck ? Deck->Name : FString(TEXT("Default deck (preset)"));
	const FString Note = Deck ? FString::Printf(TEXT("%d changed"), Changed) : FString(TEXT("read-only"));
	const bool bActive = IsActive(Item->Id, Item->bDefault);
	return SNew(STableRow<TSharedPtr<FAdvDeckRow>>, Owner)
		.Padding(FMargin(4.f, 2.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(11, !Item->bDefault)).ColorAndOpacity(FSlateColor(AdvDeckUI::TextColor)).Text(AdvDeckUI::Txt(Name))
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(6.f, 0.f))
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(9, true)).ColorAndOpacity(FSlateColor(AdvDeckUI::Good)).Text(AdvDeckUI::Txt(bActive ? TEXT("ACTIVE") : TEXT("")))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(9)).ColorAndOpacity(FSlateColor(AdvDeckUI::Dim)).Text(AdvDeckUI::Txt(Note))
			]
		];
}

TSharedRef<ITableRow> SAdvDeckManager::MakeSlotRow(TSharedPtr<FAdvSlotRow> Item, const TSharedRef<STableViewBase>& Owner)
{
	const int32 Slot = Item->Slot;
	// Everything reads the current deck through lambdas, so the 25 rows never need rebuilding.
	auto CardInSlot = [this, Slot]() -> const FSimCardDef*
	{
		const TArray<FName>& Slots = CurrentSlots();
		return Slots.IsValidIndex(Slot - 1) ? Content->FindCard(Slots[Slot - 1]) : nullptr;
	};
	return SNew(STableRow<TSharedPtr<FAdvSlotRow>>, Owner)
		.Padding(FMargin(2.f, 1.f))
		.ToolTipText_Lambda([CardInSlot]()
		{
			const FSimCardDef* Card = CardInSlot();
			return AdvDeckUI::Txt(Card ? Card->FullText() : FString());
		})
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).WidthOverride(30.f)
				[
					SNew(STextBlock).Font(AdvDeckUI::Font(10, true)).ColorAndOpacity(FSlateColor(AdvDeckUI::BandColor(Slot))).Text(AdvDeckUI::Txt(FString::Printf(TEXT("%d"), Slot)))
				]
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox).WidthOverride(62.f)
				[
					SNew(STextBlock).Font(AdvDeckUI::Font(9)).ColorAndOpacity(FSlateColor(AdvDeckUI::BandColor(Slot))).Text(AdvDeckUI::Txt(SimDeckBuild::BandName(Slot)))
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(11, true))
				.Text_Lambda([CardInSlot]()
				{
					const FSimCardDef* Card = CardInSlot();
					return AdvDeckUI::Txt(Card ? Card->Name : FString(TEXT("(empty)")));
				})
				.ColorAndOpacity_Lambda([this, CardInSlot]()
				{
					const FSimCardDef* Card = CardInSlot();
					return FSlateColor(Card ? AdvDeckUI::RarityColor(SimDeckBuild::CardTier(*Content, Card->Id)) : AdvDeckUI::Bad);
				})
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(6.f, 0.f, 0.f, 0.f))
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(9))
				.Text_Lambda([this, Slot, CardInSlot]()
				{
					const FSimCardDef* Card = CardInSlot();
					if (!Card)
					{
						return AdvDeckUI::Txt(FString());
					}
					TArray<FString> Notes;
					const ESimSlotFit Fit = SimDeckBuild::CheckFit(*Content, CurrentClass(), Card->Id, Slot, Owned);
					if (Fit != ESimSlotFit::Fits)
					{
						Notes.Add(SimDeckBuild::FitText(Fit));
					}
					if (const FSimUnitTemplate* Template = CurrentTemplate())
					{
						const ESimWeaponTags Missing = SimDeckBuild::MissingGear(*Card, SimDeckBuild::GearTags(*Content, *Template));
						if (Missing != ESimWeaponTags::None)
						{
							Notes.Add(FString::Printf(TEXT("equip a %s weapon"), *SimEnums::ToString(Missing)));
						}
					}
					const int32 Played = PlayedTier(Card->Id);
					if (Played < SimDeckBuild::CardTier(*Content, Card->Id))
					{
						Notes.Add(FString::Printf(TEXT("plays as %s"), SimFormulas::RarityName(Played)));
					}
					if (SimDeckBuild::HomeSlot(*Content, Card->Id) != Slot)
					{
						Notes.Add(TEXT("mutated"));
					}
					if (DefaultSlots.IsValidIndex(Slot - 1) && DefaultSlots[Slot - 1] != Card->Id)
					{
						Notes.Add(TEXT("changed"));
					}
					Notes.Add(CostText(*Card));
					return AdvDeckUI::Txt(FString::Join(Notes, TEXT("  ")));
				})
				.ColorAndOpacity_Lambda([this, Slot, CardInSlot]()
				{
					const FSimCardDef* Card = CardInSlot();
					const FSimUnitTemplate* Template = CurrentTemplate();
					const bool bProblem = !Card || SimDeckBuild::CheckFit(*Content, CurrentClass(), Card->Id, Slot, Owned) != ESimSlotFit::Fits
						|| (Template && SimDeckBuild::MissingGear(*Card, SimDeckBuild::GearTags(*Content, *Template)) != ESimWeaponTags::None);
					return FSlateColor(bProblem ? AdvDeckUI::Bad : AdvDeckUI::Dim);
				})
			]
		];
}

TSharedRef<ITableRow> SAdvDeckManager::MakePoolRow(TSharedPtr<FAdvPoolRow> Item, const TSharedRef<STableViewBase>& Owner)
{
	const FSimCardDef* Card = Content->FindCard(Item->CardId);
	if (!Card)
	{
		return SNew(STableRow<TSharedPtr<FAdvPoolRow>>, Owner)[SNew(STextBlock).Text(AdvDeckUI::Txt(Item->CardId.ToString()))];
	}
	const int32 Tier = SimDeckBuild::CardTier(*Content, Card->Id);
	const TArray<FName>& Slots = CurrentSlots();
	const bool bInDeck = Slots.IsValidIndex(Item->Slot - 1) && Slots[Item->Slot - 1] == Card->Id;
	const FSimUnitTemplate* Template = CurrentTemplate();
	const ESimWeaponTags Missing = Template ? SimDeckBuild::MissingGear(*Card, SimDeckBuild::GearTags(*Content, *Template)) : ESimWeaponTags::None;

	TArray<FString> Badges;
	if (bInDeck)                                                    { Badges.Add(TEXT("in deck")); }
	if (Item->bOwned)                                               { Badges.Add(TEXT("owned")); }
	if (Item->Slot != SimDeckBuild::HomeSlot(*Content, Card->Id))   { Badges.Add(FString::Printf(TEXT("mutated from %d"), SimDeckBuild::HomeSlot(*Content, Card->Id))); }
	const FString Problem = Missing != ESimWeaponTags::None ? FString::Printf(TEXT("needs %s"), *SimEnums::ToString(Missing)) : FString();
	const FString Info = FString::Printf(TEXT("%s  %s  %s  %s"), SimFormulas::RarityName(Tier), SimEnums::ToString(Card->Slot), *CostText(*Card), *LeaningOf(Card->Id));
	FString TagList;
	for (const FName EachTag : Card->Tags)
	{
		TagList += TagList.IsEmpty() ? EachTag.ToString() : FString(TEXT(", ")) + EachTag.ToString();
	}

	return SNew(STableRow<TSharedPtr<FAdvPoolRow>>, Owner)
		.Padding(FMargin(4.f, 3.f))
		.ToolTip(SNew(SToolTip)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SAdvCardView).SimContent(Content.Get()).CardId(Card->Id).SlotNumber(Item->Slot)
				.PlayedTier(SimFormulas::MaxCardTier(Template ? Template->Level : 1))
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.f, 0.f, 0.f))
			[
				SNew(STextBlock).Text(AdvDeckUI::Txt(FString::Printf(TEXT("%s\nTags: %s\nDouble-click to put it in slot %d."), *Card->Id.ToString(), *TagList, Item->Slot)))
			]
		])
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SNew(SBox).WidthOverride(30.f)
					[
						SNew(STextBlock).Font(AdvDeckUI::Font(10, true)).ColorAndOpacity(FSlateColor(AdvDeckUI::BandColor(Item->Slot))).Text(AdvDeckUI::Txt(FString::Printf(TEXT("%d"), Item->Slot)))
					]
				]
				+ SHorizontalBox::Slot().FillWidth(1.f)
				[
					SNew(STextBlock).Font(AdvDeckUI::Font(11, true)).ColorAndOpacity(FSlateColor(AdvDeckUI::RarityColor(Tier))).Text(AdvDeckUI::Txt(Card->Name))
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(6.f, 0.f, 0.f, 0.f))
				[
					SNew(STextBlock).Font(AdvDeckUI::Font(9, true)).ColorAndOpacity(FSlateColor(Item->bOwned ? AdvDeckUI::Gold : AdvDeckUI::Good)).Text(AdvDeckUI::Txt(FString::Join(Badges, TEXT("  "))))
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(6.f, 0.f, 0.f, 0.f))
				[
					SNew(STextBlock).Font(AdvDeckUI::Font(9, true)).ColorAndOpacity(FSlateColor(AdvDeckUI::Bad)).Text(AdvDeckUI::Txt(Problem))
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(8.f, 0.f, 0.f, 0.f))
				[
					SNew(STextBlock).Font(AdvDeckUI::Font(9)).ColorAndOpacity(FSlateColor(AdvDeckUI::Dim)).Text(AdvDeckUI::Txt(Info))
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(30.f, 1.f, 0.f, 0.f))
			[
				SNew(STextBlock).Font(AdvDeckUI::Font(9)).ColorAndOpacity(FSlateColor(AdvDeckUI::Dim)).AutoWrapText(true).Text(AdvDeckUI::Txt(Card->FullText()))
			]
		];
}

// ---------------------------------------------------------------------------------------------------------------------
// Selection

void SAdvDeckManager::OnSubclassSelected(TSharedPtr<FName> Item, ESelectInfo::Type SelectInfo)
{
	if (!bSyncing && Item.IsValid() && *Item != Subclass)
	{
		SelectSubclass(*Item);
	}
}

void SAdvDeckManager::OnDeckSelected(TSharedPtr<FAdvDeckRow> Item, ESelectInfo::Type SelectInfo)
{
	if (!bSyncing && Item.IsValid())
	{
		SelectDeck(Item->bDefault ? FGuid() : Item->Id);
	}
}

void SAdvDeckManager::OnSlotSelected(TSharedPtr<FAdvSlotRow> Item, ESelectInfo::Type SelectInfo)
{
	if (!bSyncing && Item.IsValid() && Item->Slot != SelectedSlot)
	{
		SelectedSlot = Item->Slot;
		RefreshSlotCard();
		RefreshPool();
	}
}

void SAdvDeckManager::OnPoolDoubleClicked(TSharedPtr<FAdvPoolRow> Item)
{
	if (Item.IsValid())
	{
		AssignCard(Item->CardId, Item->Slot);
	}
}

void SAdvDeckManager::SelectSubclass(FName NewSubclass)
{
	Subclass = NewSubclass;
	bConfirmDelete = false;
	SimDeckBuild::DefaultSlots(*Content, Subclass, DefaultSlots);
	const FAdvSavedDeck* Active = SaveGame->FindActiveDeck(Subclass);
	DeckId = Active ? Active->Id : FGuid();

	bSyncing = true;
	for (const TSharedPtr<FName>& Item : SubclassItems)
	{
		if (*Item == Subclass)
		{
			SubclassList->SetSelection(Item, ESelectInfo::Direct);
			SubclassList->RequestScrollIntoView(Item);
		}
	}
	bSyncing = false;

	RefreshDecks();
	RefreshSlots();
	RefreshPool();
}

void SAdvDeckManager::SelectDeck(const FGuid& Id)
{
	DeckId = Id;
	bConfirmDelete = false;
	RefreshDecks();
	RefreshSlots();
	RefreshPool();
}

void SAdvDeckManager::RefreshDecks()
{
	DeckItems.Reset();
	TSharedPtr<FAdvDeckRow> Default = MakeShared<FAdvDeckRow>();
	Default->bDefault = true;
	DeckItems.Add(Default);
	TSharedPtr<FAdvDeckRow> Selected = Default;
	for (const FAdvSavedDeck& Deck : SaveGame->Decks)
	{
		if (Deck.Subclass == Subclass)
		{
			TSharedPtr<FAdvDeckRow> Row = MakeShared<FAdvDeckRow>();
			Row->Id = Deck.Id;
			DeckItems.Add(Row);
			if (Deck.Id == DeckId)
			{
				Selected = Row;
			}
		}
	}
	if (Selected == Default)
	{
		DeckId = FGuid();
	}
	bSyncing = true;
	DeckList->RebuildList();
	DeckList->SetSelection(Selected, ESelectInfo::Direct);
	bSyncing = false;
}

void SAdvDeckManager::RefreshSlots()
{
	TArray<FString> Problems;
	FSimDeckList Deck;
	Deck.Subclass = Subclass;
	Deck.Slots = CurrentSlots();
	SimDeckBuild::Validate(*Content, Deck, Owned, Problems);

	int32 NeedGear = 0;
	if (const FSimUnitTemplate* Template = CurrentTemplate())
	{
		const ESimWeaponTags Gear = SimDeckBuild::GearTags(*Content, *Template);
		for (const FName CardId : Deck.Slots)
		{
			const FSimCardDef* Card = Content->FindCard(CardId);
			NeedGear += Card && SimDeckBuild::MissingGear(*Card, Gear) != ESimWeaponTags::None ? 1 : 0;
		}
	}
	bDeckLegal = Problems.Num() == 0;
	if (bDeckLegal)
	{
		DeckSummary = NeedGear > 0
			? FString::Printf(TEXT("Legal deck. %d card%s need a weapon the preset hasn't equipped: equip it to play %s."),
				NeedGear, NeedGear == 1 ? TEXT("") : TEXT("s"), NeedGear == 1 ? TEXT("it") : TEXT("them"))
			: FString(TEXT("Legal deck: 25 slots, every card in its slot."));
	}
	else
	{
		DeckSummary = FString::Printf(TEXT("%d problem%s: %s"), Problems.Num(), Problems.Num() == 1 ? TEXT("") : TEXT("s"), *Problems[0]);
	}

	SelectedSlot = FMath::Clamp(SelectedSlot, 1, SimFormulas::DeckSlots);
	bSyncing = true;
	SlotList->SetSelection(SlotItems[SelectedSlot - 1], ESelectInfo::Direct);
	bSyncing = false;
	SlotList->RequestListRefresh();
	RefreshSlotCard();
}

void SAdvDeckManager::RefreshSlotCard()
{
	if (!SlotCardBox.IsValid())
	{
		return;
	}
	const TArray<FName>& Slots = CurrentSlots();
	if (!Slots.IsValidIndex(SelectedSlot - 1) || !Content->FindCard(Slots[SelectedSlot - 1]))
	{
		SlotCardBox->SetContent(SNullWidget::NullWidget);
		return;
	}
	const FSimUnitTemplate* Template = CurrentTemplate();
	SlotCardBox->SetContent(SNew(SAdvCardView).SimContent(Content.Get()).CardId(Slots[SelectedSlot - 1]).SlotNumber(SelectedSlot)
		.PlayedTier(SimFormulas::MaxCardTier(Template ? Template->Level : 1)).Scale(0.72f));
}

void SAdvDeckManager::OnCollectionChanged()
{
	SaveGame->GetOwned(Owned);
	RefreshSlots();
	RefreshPool();
}

FReply SAdvDeckManager::TogglePacks()
{
	ViewIndex = ViewIndex == 0 ? 1 : 0;
	if (ViewIndex == 0)
	{
		SetStatus(TEXT("Pick a slot to see every card that fits it. Double-click a card to put it in the deck."));
	}
	return FReply::Handled();
}

void SAdvDeckManager::RefreshPool()
{
	PoolItems.Reset();
	PoolTotal = 0;
	const FSimUnitTemplate* Template = CurrentTemplate();
	if (!Template)
	{
		if (PoolList.IsValid())
		{
			PoolList->RequestListRefresh();
		}
		return;
	}
	const FName Class = Template->Class;
	const ESimWeaponTags Gear = SimDeckBuild::GearTags(*Content, *Template);
	const TArray<FName>& Slots = CurrentSlots();
	const FString ThisSubclass = SubclassLabel(Subclass);

	// Every Common of the class pool, then the collection's cards of this class.
	TArray<FAdvPoolRow> Candidates;
	for (const TPair<FName, FSimCardDef>& Pair : Content->Cards)
	{
		const FSimCardDef& Card = Pair.Value;
		if (SimDeckBuild::InClassPool(Card, Class) && Card.VariantOf.IsNone() && Card.Number >= 1 && Card.Number <= SimFormulas::DeckSlots
			&& SimFormulas::RarityTier(Card.Rarity) <= 0)
		{
			FAdvPoolRow& Row = Candidates.AddDefaulted_GetRef();
			Row.CardId = Card.Id;
			Row.Slot = Card.Number;
		}
	}
	for (const FSimOwnedCard& Copy : Owned)
	{
		const FSimCardDef* Card = Content->FindCard(Copy.CardId);
		if (Card && SimDeckBuild::InClassPool(*Card, Class))
		{
			FAdvPoolRow& Row = Candidates.AddDefaulted_GetRef();
			Row.CardId = Copy.CardId;
			Row.Slot = Copy.Slot > 0 ? Copy.Slot : SimDeckBuild::HomeSlot(*Content, Copy.CardId);
			Row.bOwned = true;
		}
	}
	PoolTotal = Candidates.Num();

	const int32 Band = SimFormulas::SlotBand(SelectedSlot);
	const FName WantedTag = TagFilter > 0 && TagOptions.IsValidIndex(TagFilter) ? FName(**TagOptions[TagFilter]) : NAME_None;
	for (const FAdvPoolRow& Row : Candidates)
	{
		const FSimCardDef* Card = Content->FindCard(Row.CardId);
		if (!Card)
		{
			continue;
		}
		if ((SlotFilter == 0 && Row.Slot != SelectedSlot) || (SlotFilter == 1 && SimFormulas::SlotBand(Row.Slot) != Band))
		{
			continue;
		}
		if (RarityFilter > 0 && SimDeckBuild::CardTier(*Content, Row.CardId) != RarityFilter - 1)
		{
			continue;
		}
		if (!WantedTag.IsNone() && !Card->Tags.Contains(WantedTag))
		{
			continue;
		}
		const FString Lean = LeaningOf(Row.CardId);
		const bool bBase = Lean == TEXT("Base");
		const bool bNeutral = Lean == TEXT("Neutral");
		if ((LeanFilter == 1 && Lean != ThisSubclass) || (LeanFilter == 2 && !bBase)
			|| (LeanFilter == 3 && (bBase || bNeutral || Lean == ThisSubclass)) || (LeanFilter == 4 && !bNeutral))
		{
			continue;
		}
		if (bUsableOnly && SimDeckBuild::MissingGear(*Card, Gear) != ESimWeaponTags::None)
		{
			continue;
		}
		if (bHideInDeck && Slots.IsValidIndex(Row.Slot - 1) && Slots[Row.Slot - 1] == Row.CardId)
		{
			continue;
		}
		if (bOwnedOnly && !Row.bOwned)
		{
			continue;
		}
		if (!MatchesSearch(*Card, Lean))
		{
			continue;
		}
		PoolItems.Add(MakeShared<FAdvPoolRow>(Row));
	}
	const FSimContent& C = *Content;
	PoolItems.Sort([&C](const TSharedPtr<FAdvPoolRow>& A, const TSharedPtr<FAdvPoolRow>& B)
	{
		if (A->Slot != B->Slot)
		{
			return A->Slot < B->Slot;
		}
		const int32 TierA = SimDeckBuild::CardTier(C, A->CardId);
		const int32 TierB = SimDeckBuild::CardTier(C, B->CardId);
		if (TierA != TierB)
		{
			return TierA > TierB;
		}
		return C.FindCard(A->CardId)->Name < C.FindCard(B->CardId)->Name;
	});
	if (PoolList.IsValid())
	{
		PoolList->RequestListRefresh();
	}
}

// ---------------------------------------------------------------------------------------------------------------------
// Actions

FReply SAdvDeckManager::NewDeck()
{
	if (!CurrentTemplate())
	{
		return FReply::Handled();
	}
	FAdvSavedDeck Deck;
	Deck.Id = FGuid::NewGuid();
	Deck.Name = NewDeckName();
	Deck.Subclass = Subclass;
	Deck.Slots = DefaultSlots;
	SaveGame->Decks.Add(Deck);
	SaveNow();
	SetStatus(FString::Printf(TEXT("Made '%s' from the default deck."), *Deck.Name));
	SelectDeck(Deck.Id);
	return FReply::Handled();
}

FReply SAdvDeckManager::CopyDeck()
{
	if (!CurrentTemplate())
	{
		return FReply::Handled();
	}
	const FAdvSavedDeck* Source = CurrentDeck();
	FAdvSavedDeck Deck;
	Deck.Id = FGuid::NewGuid();
	Deck.Name = Source ? FString::Printf(TEXT("%s (copy)"), *Source->Name) : NewDeckName();
	Deck.Subclass = Subclass;
	Deck.Slots = CurrentSlots();
	SaveGame->Decks.Add(Deck);
	SaveNow();
	SetStatus(FString::Printf(TEXT("Copied to '%s'."), *Deck.Name));
	SelectDeck(Deck.Id);
	return FReply::Handled();
}

FReply SAdvDeckManager::DeleteDeck()
{
	const FAdvSavedDeck* Deck = CurrentDeck();
	if (!Deck)
	{
		return FReply::Handled();
	}
	if (!bConfirmDelete)
	{
		bConfirmDelete = true;
		SetStatus(FString::Printf(TEXT("Click Delete again to delete '%s'."), *Deck->Name));
		return FReply::Handled();
	}
	const FString Name = Deck->Name;
	const FGuid Id = Deck->Id;
	const bool bWasActive = IsActive(Id, false);
	SaveGame->Decks.RemoveAll([&Id](const FAdvSavedDeck& Each) { return Each.Id == Id; });
	if (bWasActive)
	{
		SaveGame->ActiveDecks.Remove(Subclass);
	}
	SaveNow();
	SetStatus(bWasActive ? FString::Printf(TEXT("Deleted '%s'. %s fights with its default deck now."), *Name, *SubclassLabel(Subclass))
		: FString::Printf(TEXT("Deleted '%s'."), *Name));
	SelectDeck(FGuid());
	return FReply::Handled();
}

FReply SAdvDeckManager::MakeActive()
{
	if (const FAdvSavedDeck* Deck = CurrentDeck())
	{
		if (!bDeckLegal)
		{
			SetStatus(TEXT("That deck has problems; slots that don't fit will play the preset's card."), true);
		}
		SaveGame->ActiveDecks.Add(Subclass, Deck->Id);
		if (bDeckLegal)
		{
			SetStatus(FString::Printf(TEXT("%s fights with '%s' from the next fight."), *SubclassLabel(Subclass), *Deck->Name));
		}
	}
	else
	{
		SaveGame->ActiveDecks.Remove(Subclass);
		SetStatus(FString::Printf(TEXT("%s fights with its default deck from the next fight."), *SubclassLabel(Subclass)));
	}
	SaveNow();
	RefreshDecks();
	return FReply::Handled();
}

FReply SAdvDeckManager::ResetDeckToDefault()
{
	if (FAdvSavedDeck* Deck = CurrentDeck())
	{
		Deck->Slots = DefaultSlots;
		SaveNow();
		SetStatus(FString::Printf(TEXT("'%s' is back to the default cards."), *Deck->Name));
		RefreshDecks();
		RefreshSlots();
		RefreshPool();
	}
	return FReply::Handled();
}

FReply SAdvDeckManager::UseSelectedPoolCard()
{
	const TArray<TSharedPtr<FAdvPoolRow>> Selected = PoolList->GetSelectedItems();
	if (Selected.Num() > 0 && Selected[0].IsValid())
	{
		AssignCard(Selected[0]->CardId, Selected[0]->Slot);
	}
	return FReply::Handled();
}

FReply SAdvDeckManager::ResetSlot()
{
	if (DefaultSlots.IsValidIndex(SelectedSlot - 1))
	{
		AssignCard(DefaultSlots[SelectedSlot - 1], SelectedSlot);
	}
	return FReply::Handled();
}

FReply SAdvDeckManager::DebugRollDrop()
{
	const TArray<FName>& Slots = CurrentSlots();
	if (!Slots.IsValidIndex(SelectedSlot - 1))
	{
		return FReply::Handled();
	}
	const FName BaseId = SimDeckBuild::BaseCardId(*Content, Slots[SelectedSlot - 1]);
	const SimCardGen::FSimCardDrop Drop = SimCardGen::RollDrop(DebugRng, 0);
	const int32 Tier = FMath::Clamp(Drop.Tier, 1, 3);
	const FName CardId = SimCardGen::CardForTier(*Content, BaseId, Tier, Drop.Quality, Drop.Seed);
	const FSimCardDef* Card = Content->FindCard(CardId);
	if (!Card)
	{
		SetStatus(TEXT("Couldn't roll a drop for that card."), true);
		return FReply::Handled();
	}
	SaveGame->AddOwned(*Content, CardId, 0);
	SaveGame->GetOwned(Owned);
	SaveNow();
	SetStatus(FString::Printf(TEXT("Debug drop: %s (%s, quality %d) is in the collection. Put it in the deck from the pool."),
		*Card->Name, SimFormulas::RarityName(Tier), Drop.Quality));
	RefreshSlots();
	RefreshPool();
	return FReply::Handled();
}

FReply SAdvDeckManager::Close()
{
	OnCloseDelegate.ExecuteIfBound();
	return FReply::Handled();
}

FReply SAdvDeckManager::RestartFight()
{
	OnRestartFightDelegate.ExecuteIfBound();
	return FReply::Handled();
}

void SAdvDeckManager::RenameDeck(const FText& NewName, ETextCommit::Type CommitType)
{
	FAdvSavedDeck* Deck = CurrentDeck();
	const FString Name = NewName.ToString().TrimStartAndEnd();
	if (!Deck || Name.IsEmpty() || Name == Deck->Name || CommitType == ETextCommit::OnCleared)
	{
		return;
	}
	Deck->Name = Name;
	SaveNow();
	RefreshDecks();
}

FReply SAdvDeckManager::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	if (InKeyEvent.GetKey() == EKeys::Escape)
	{
		return Close();
	}
	// Swallow the rest so nothing reaches the fight underneath.
	return FReply::Handled();
}

// ---------------------------------------------------------------------------------------------------------------------
// Data

const FSimUnitTemplate* SAdvDeckManager::CurrentTemplate() const
{
	return Subclass.IsNone() ? nullptr : Content->FindUnit(Subclass);
}

FName SAdvDeckManager::CurrentClass() const
{
	const FSimUnitTemplate* Template = CurrentTemplate();
	return Template ? Template->Class : NAME_None;
}

FAdvSavedDeck* SAdvDeckManager::CurrentDeck() const
{
	if (!DeckId.IsValid())
	{
		return nullptr;
	}
	FAdvSavedDeck* Deck = SaveGame->FindDeck(DeckId);
	return Deck && Deck->Subclass == Subclass ? Deck : nullptr;
}

const TArray<FName>& SAdvDeckManager::CurrentSlots() const
{
	const FAdvSavedDeck* Deck = CurrentDeck();
	return Deck ? Deck->Slots : DefaultSlots;
}

FAdvSavedDeck* SAdvDeckManager::EditableDeck()
{
	if (FAdvSavedDeck* Deck = CurrentDeck())
	{
		return Deck;
	}
	if (!CurrentTemplate())
	{
		return nullptr;
	}
	// The default deck is read-only: the first edit copies it, and the copy fights if the default did.
	const bool bDefaultWasActive = IsActive(FGuid(), true);
	FAdvSavedDeck Deck;
	Deck.Id = FGuid::NewGuid();
	Deck.Name = NewDeckName();
	Deck.Subclass = Subclass;
	Deck.Slots = DefaultSlots;
	SaveGame->Decks.Add(Deck);
	if (bDefaultWasActive)
	{
		SaveGame->ActiveDecks.Add(Subclass, Deck.Id);
	}
	DeckId = Deck.Id;
	bConfirmDelete = false;
	return SaveGame->FindDeck(DeckId);
}

bool SAdvDeckManager::IsActive(const FGuid& Id, bool bDefault) const
{
	const FAdvSavedDeck* Active = SaveGame->FindActiveDeck(Subclass);
	return bDefault ? Active == nullptr : (Active != nullptr && Active->Id == Id);
}

FString SAdvDeckManager::NewDeckName() const
{
	const FString Label = SubclassLabel(Subclass);
	for (int32 Number = 1; Number < 1000; ++Number)
	{
		const FString Name = FString::Printf(TEXT("%s deck %d"), *Label, Number);
		if (!SaveGame->Decks.ContainsByPredicate([&](const FAdvSavedDeck& Deck) { return Deck.Subclass == Subclass && Deck.Name == Name; }))
		{
			return Name;
		}
	}
	return FString::Printf(TEXT("%s deck"), *Label);
}

bool SAdvDeckManager::AssignCard(FName CardId, int32 Slot)
{
	const FSimCardDef* Card = Content->FindCard(CardId);
	if (!Card || !CurrentTemplate())
	{
		return false;
	}
	const ESimSlotFit Fit = SimDeckBuild::CheckFit(*Content, CurrentClass(), CardId, Slot, Owned);
	if (Fit != ESimSlotFit::Fits)
	{
		SetStatus(FString::Printf(TEXT("%s can't go in slot %d: %s."), *Card->Name, Slot, SimDeckBuild::FitText(Fit)), true);
		return false;
	}
	const TArray<FName>& Shown = CurrentSlots();
	if (Shown.IsValidIndex(Slot - 1) && Shown[Slot - 1] == CardId)
	{
		SetStatus(FString::Printf(TEXT("%s is already in slot %d."), *Card->Name, Slot));
		return false;
	}
	const bool bWasDefault = CurrentDeck() == nullptr;
	FAdvSavedDeck* Deck = EditableDeck();
	if (!Deck || !Deck->Slots.IsValidIndex(Slot - 1))
	{
		return false;
	}
	const FSimCardDef* Old = Content->FindCard(Deck->Slots[Slot - 1]);
	Deck->Slots[Slot - 1] = CardId;
	SaveNow();
	FString Message = FString::Printf(TEXT("Slot %d: %s replaces %s."), Slot, *Card->Name, Old ? *Old->Name : TEXT("nothing"));
	if (bWasDefault)
	{
		Message += FString::Printf(TEXT(" The default deck is read-only, so this went into a new deck, '%s'."), *Deck->Name);
	}
	SetStatus(Message);
	SelectedSlot = Slot;
	RefreshDecks();
	RefreshSlots();
	RefreshPool();
	return true;
}

FString SAdvDeckManager::SubclassLabel(FName InSubclass) const
{
	const FSimUnitTemplate* Template = Content->FindUnit(InSubclass);
	if (!Template)
	{
		return InSubclass.ToString();
	}
	FString Label = Template->Name;
	int32 Paren = INDEX_NONE;
	if (Label.FindChar(TEXT('('), Paren))
	{
		Label = Label.Left(Paren).TrimEnd();
	}
	return Label;
}

FString SAdvDeckManager::LeaningOf(FName CardId) const
{
	const FName BaseId = SimDeckBuild::BaseCardId(*Content, CardId);
	if (const FName* Owner = SubclassCards.Find(BaseId))
	{
		return SubclassLabel(*Owner);
	}
	// Neutral: the generic pool's cards (any class), and class cards no default deck starts with.
	const FSimCardDef* Card = Content->FindCard(BaseId);
	if (Card && Card->Pool == SimDeckBuild::GenericPool())
	{
		return FString(TEXT("Neutral"));
	}
	const FSimClassDef* ClassDef = Content->FindClass(CurrentClass());
	return ClassDef && ClassDef->BaseDeck.Contains(BaseId) ? FString(TEXT("Base")) : FString(TEXT("Neutral"));
}

FString SAdvDeckManager::CostText(const FSimCardDef& Card) const
{
	return Card.Cost > 0 ? FString::Printf(TEXT("%d %s"), Card.Cost, *Card.Resource.ToString()) : FString(TEXT("free"));
}

int32 SAdvDeckManager::PlayedTier(FName CardId) const
{
	const FSimUnitTemplate* Template = CurrentTemplate();
	const int32 Tier = SimDeckBuild::CardTier(*Content, CardId);
	return FMath::Min(Tier, SimFormulas::MaxCardTier(Template ? Template->Level : 1));
}

bool SAdvDeckManager::MatchesSearch(const FSimCardDef& Card, const FString& Leaning) const
{
	TArray<FString> Words;
	SearchText.ParseIntoArrayWS(Words);
	if (Words.Num() == 0)
	{
		return true;
	}
	FString Haystack = FString::Printf(TEXT("%s %s %s %s %s %s #%d"), *Card.Name, *Card.FullText(), *Card.Id.ToString(), *Card.Resource.ToString(),
		*Leaning, SimEnums::ToString(Card.Slot), SimDeckBuild::HomeSlot(*Content, Card.Id));
	for (const FName EachTag : Card.Tags)
	{
		Haystack += TEXT(" ") + EachTag.ToString();
	}
	for (const FString& Word : Words)
	{
		if (!Haystack.Contains(Word, ESearchCase::IgnoreCase))
		{
			return false;
		}
	}
	return true;
}

void SAdvDeckManager::SaveNow()
{
	if (!SaveGame->Save())
	{
		SetStatus(TEXT("Couldn't write the Decks save game."), true);
	}
}

void SAdvDeckManager::SetStatus(const FString& InText, bool bError)
{
	StatusText = InText;
	bStatusError = bError;
}
