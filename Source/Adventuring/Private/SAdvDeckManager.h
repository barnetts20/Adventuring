// Adventuring - greybox deck management.

#pragma once

#include "CoreMinimal.h"
#include "AdvDeckSaveGame.h"
#include "Brushes/SlateColorBrush.h"
#include "SimContent.h"
#include "SimDeckBuild.h"
#include "SimRng.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Views/SListView.h"

class ITableRow;
class SBox;
class STableViewBase;

/** A row of the deck list: a saved deck, or the subclass's default (preset) deck. */
struct FAdvDeckRow
{
	FGuid Id;
	bool bDefault = false;
};

/** A row of the slot list. */
struct FAdvSlotRow
{
	int32 Slot = 0;
};

/** A row of the card pool: a class Common (always available) or an owned card, and the slot it goes in. */
struct FAdvPoolRow
{
	FName CardId;
	int32 Slot = 0;
	bool bOwned = false;
};

/**
 * The deck manager screen (K in the greybox): pick a subclass, create, copy, rename, delete and activate its decks,
 * edit the 25 slots, and browse the class's card pool with search and filters that narrow it to what fits the deck
 * being edited. Plain Slate, no assets. Saves to UAdvDeckSaveGame on every change; the active decks are used from
 * the next fight.
 *
 * Rules come from SimDeckBuild: a card goes only in the slot of its number (or the slot an owned copy mutated
 * into), every class Common is available, anything above Common must be owned.
 */
class SAdvDeckManager : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAdvDeckManager) {}
		/** The subclass to open on (the hero whose turn it is). */
		SLATE_ARGUMENT(FName, InitialSubclass)
		SLATE_EVENT(FSimpleDelegate, OnClose)
		SLATE_EVENT(FSimpleDelegate, OnRestartFight)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;

private:
	// ---- Layout ----
	TSharedRef<SWidget> MakeLeftPanel();
	TSharedRef<SWidget> MakeSlotPanel();
	TSharedRef<SWidget> MakePoolPanel();
	TSharedRef<SWidget> MakeCombo(TArray<TSharedPtr<FString>>& Options, int32* Value, const FText& ToolTip);
	TSharedRef<SWidget> MakeToggle(bool* Value, const FText& Label, const FText& ToolTip);

	TSharedRef<ITableRow> MakeSubclassRow(TSharedPtr<FName> Item, const TSharedRef<STableViewBase>& Owner);
	TSharedRef<ITableRow> MakeDeckRow(TSharedPtr<FAdvDeckRow> Item, const TSharedRef<STableViewBase>& Owner);
	TSharedRef<ITableRow> MakeSlotRow(TSharedPtr<FAdvSlotRow> Item, const TSharedRef<STableViewBase>& Owner);
	TSharedRef<ITableRow> MakePoolRow(TSharedPtr<FAdvPoolRow> Item, const TSharedRef<STableViewBase>& Owner);

	void OnSubclassSelected(TSharedPtr<FName> Item, ESelectInfo::Type SelectInfo);
	void OnDeckSelected(TSharedPtr<FAdvDeckRow> Item, ESelectInfo::Type SelectInfo);
	void OnSlotSelected(TSharedPtr<FAdvSlotRow> Item, ESelectInfo::Type SelectInfo);
	void OnPoolDoubleClicked(TSharedPtr<FAdvPoolRow> Item);

	// ---- Actions ----
	FReply NewDeck();
	FReply CopyDeck();
	FReply DeleteDeck();
	FReply MakeActive();
	FReply ResetDeckToDefault();
	FReply UseSelectedPoolCard();
	FReply ResetSlot();
	FReply DebugRollDrop();
	FReply TogglePacks();
	FReply Close();
	FReply RestartFight();
	void RenameDeck(const FText& NewName, ETextCommit::Type CommitType);

	// ---- Data ----
	void SelectSubclass(FName Subclass);
	void SelectDeck(const FGuid& Id);
	void RefreshDecks();
	void RefreshSlots();
	void RefreshPool();
	/** The selected slot's card face (SAdvCardView). */
	void RefreshSlotCard();
	/** The collection changed outside this screen (pack review). */
	void OnCollectionChanged();
	void SaveNow();
	void SetStatus(const FString& Text, bool bError = false);

	const FSimUnitTemplate* CurrentTemplate() const;
	FName CurrentClass() const;
	/** The saved deck being edited, or null when the default deck is shown. */
	FAdvSavedDeck* CurrentDeck() const;
	/** The slots shown: the saved deck's, or the default deck's. */
	const TArray<FName>& CurrentSlots() const;
	/** The deck to change. Editing the default deck first copies it into a new saved deck. */
	FAdvSavedDeck* EditableDeck();
	bool IsActive(const FGuid& Id, bool bDefault) const;
	FString NewDeckName() const;
	/** Puts a card in a slot if the rules allow it; says why not otherwise. */
	bool AssignCard(FName CardId, int32 Slot);

	/** Display name of a subclass ("Guardian"). */
	FString SubclassLabel(FName Subclass) const;
	/** Which subclass's default deck the card's Common belongs to (that subclass), "Base" for the class base deck, else "Neutral". */
	FString LeaningOf(FName CardId) const;
	/** Card cost as text ("2 Fury", "free"). */
	FString CostText(const FSimCardDef& Card) const;
	/** The tier a card plays at for the current preset's level. */
	int32 PlayedTier(FName CardId) const;
	bool MatchesSearch(const FSimCardDef& Card, const FString& Leaning) const;

	FSimpleDelegate OnCloseDelegate;
	FSimpleDelegate OnRestartFightDelegate;

	TSharedPtr<FSimContent> Content;
	TStrongObjectPtr<UAdvDeckSaveGame> SaveGame;
	TArray<FSimOwnedCard> Owned;
	FSimRng DebugRng;

	FName Subclass;
	FGuid DeckId; // invalid = the default deck
	TArray<FName> DefaultSlots;
	int32 SelectedSlot = 1;
	bool bConfirmDelete = false;
	bool bSyncing = false;
	/** 0 = decks, 1 = packs and chests. */
	int32 ViewIndex = 0;

	/** Card id (Common) to the subclass whose default deck swaps it in. */
	TMap<FName, FName> SubclassCards;

	// Filters.
	FString SearchText;
	int32 SlotFilter = 0;
	int32 RarityFilter = 0;
	int32 TagFilter = 0;
	int32 LeanFilter = 0;
	bool bUsableOnly = false;
	bool bHideInDeck = false;
	bool bOwnedOnly = false;
	TArray<TSharedPtr<FString>> SlotFilterOptions;
	TArray<TSharedPtr<FString>> RarityOptions;
	TArray<TSharedPtr<FString>> TagOptions;
	TArray<TSharedPtr<FString>> LeanOptions;

	TArray<TSharedPtr<FName>> SubclassItems;
	TArray<TSharedPtr<FAdvDeckRow>> DeckItems;
	TArray<TSharedPtr<FAdvSlotRow>> SlotItems;
	TArray<TSharedPtr<FAdvPoolRow>> PoolItems;
	int32 PoolTotal = 0;

	TSharedPtr<SListView<TSharedPtr<FName>>> SubclassList;
	TSharedPtr<SListView<TSharedPtr<FAdvDeckRow>>> DeckList;
	TSharedPtr<SListView<TSharedPtr<FAdvSlotRow>>> SlotList;
	TSharedPtr<SListView<TSharedPtr<FAdvPoolRow>>> PoolList;
	TSharedPtr<SBox> SlotCardBox;

	FString StatusText;
	bool bStatusError = false;
	/** Validation of the deck shown, refreshed with the slots. */
	FString DeckSummary;
	bool bDeckLegal = true;

	FSlateColorBrush BackgroundBrush = FSlateColorBrush(FLinearColor(0.015f, 0.017f, 0.022f, 0.97f));
	FSlateColorBrush PanelBrush = FSlateColorBrush(FLinearColor(0.05f, 0.055f, 0.07f, 1.f));
};
