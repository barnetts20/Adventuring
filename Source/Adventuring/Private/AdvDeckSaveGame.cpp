// Adventuring - greybox deck management.

#include "AdvDeckSaveGame.h"
#include "Kismet/GameplayStatics.h"
#include "SimBooster.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimState.h"
#include "SimUnit.h"

namespace
{
	const TCHAR* const DeckSaveSlot = TEXT("Decks");
	constexpr int32 DeckSaveUser = 0;
}

UAdvDeckSaveGame* UAdvDeckSaveGame::LoadOrCreate()
{
	if (UGameplayStatics::DoesSaveGameExist(DeckSaveSlot, DeckSaveUser))
	{
		if (UAdvDeckSaveGame* Loaded = Cast<UAdvDeckSaveGame>(UGameplayStatics::LoadGameFromSlot(DeckSaveSlot, DeckSaveUser)))
		{
			return Loaded;
		}
	}
	return Cast<UAdvDeckSaveGame>(UGameplayStatics::CreateSaveGameObject(UAdvDeckSaveGame::StaticClass()));
}

bool UAdvDeckSaveGame::Save()
{
	return UGameplayStatics::SaveGameToSlot(this, DeckSaveSlot, DeckSaveUser);
}

FAdvSavedDeck* UAdvDeckSaveGame::FindDeck(const FGuid& Id)
{
	return Decks.FindByPredicate([&Id](const FAdvSavedDeck& Deck) { return Deck.Id == Id; });
}

const FAdvSavedDeck* UAdvDeckSaveGame::FindDeck(const FGuid& Id) const
{
	return Decks.FindByPredicate([&Id](const FAdvSavedDeck& Deck) { return Deck.Id == Id; });
}

const FAdvSavedDeck* UAdvDeckSaveGame::FindActiveDeck(FName Subclass) const
{
	const FGuid* Id = ActiveDecks.Find(Subclass);
	const FAdvSavedDeck* Deck = Id ? FindDeck(*Id) : nullptr;
	return Deck && Deck->Subclass == Subclass ? Deck : nullptr;
}

void UAdvDeckSaveGame::GetOwned(TArray<FSimOwnedCard>& OutOwned) const
{
	OutOwned.Reset(OwnedCards.Num());
	for (const FAdvOwnedCard& Card : OwnedCards)
	{
		FSimOwnedCard& Out = OutOwned.AddDefaulted_GetRef();
		Out.CardId = Card.CardId;
		Out.Slot = Card.Slot;
	}
}

FSimDeckList UAdvDeckSaveGame::ToSim(const FAdvSavedDeck& Deck)
{
	FSimDeckList Out;
	Out.Name = Deck.Name;
	Out.Subclass = Deck.Subclass;
	Out.Slots = Deck.Slots;
	return Out;
}

void UAdvDeckSaveGame::ApplyActiveDecks(const FSimContent& Content, FSimState& State, TArray<FString>& OutErrors) const
{
	TArray<FSimOwnedCard> Owned;
	GetOwned(Owned);
	for (FSimUnit& Unit : State.Units)
	{
		if (!Unit.bHero || Unit.Team != ESimTeam::Party)
		{
			continue;
		}
		if (const FAdvSavedDeck* Deck = FindActiveDeck(Unit.TemplateId))
		{
			SimDeckBuild::ApplyToUnit(Content, ToSim(*Deck), Owned, Unit, OutErrors);
		}
	}
}

bool UAdvDeckSaveGame::AddOwned(const FSimContent& Content, FName CardId, int32 MutatedSlot)
{
	const FSimCardDef* Card = Content.FindCard(CardId);
	if (!Card)
	{
		return false;
	}
	// A plain Common (no tier, no mutation) already belongs to every deck of its class: nothing to keep.
	if (MutatedSlot <= 0 && Card->VariantOf.IsNone() && SimFormulas::RarityTier(Card->Rarity) <= 0)
	{
		return false;
	}
	FAdvOwnedCard& Copy = OwnedCards.AddDefaulted_GetRef();
	Copy.CardId = CardId;
	Copy.Slot = FMath::Max(0, MutatedSlot);
	return true;
}

int32 UAdvDeckSaveGame::WinsWith(FName Class) const
{
	const int32* Wins = ClassWins.Find(Class);
	return Wins ? *Wins : 0;
}

int32 UAdvDeckSaveGame::CampaignsWith(FName Class) const
{
	const int32* Campaigns = ClassCampaigns.Find(Class);
	return Campaigns ? *Campaigns : 0;
}

int32 UAdvDeckSaveGame::MasteryRank(FName Class) const
{
	return SimBooster::MasteryRank(CampaignsWith(Class));
}

void UAdvDeckSaveGame::RecordCampaign(const FSimContent& Content, const TArray<FName>& HeroTemplates)
{
	TSet<FName> Counted;
	for (const FName TemplateId : HeroTemplates)
	{
		const FSimUnitTemplate* Template = Content.FindUnit(TemplateId);
		if (Template && !Template->Class.IsNone() && !Counted.Contains(Template->Class))
		{
			Counted.Add(Template->Class);
			ClassCampaigns.FindOrAdd(Template->Class) += 1;
		}
	}
}

void UAdvDeckSaveGame::RecordFight(const FSimContent& Content, const FSimState& State, bool bPartyWon)
{
	TSet<FName> Counted;
	for (const FSimUnit& Unit : State.Units)
	{
		if (!Unit.bHero || Unit.Team != ESimTeam::Party || Unit.bIllusion || Unit.Class.IsNone() || Counted.Contains(Unit.Class))
		{
			continue;
		}
		Counted.Add(Unit.Class);
		ClassFights.FindOrAdd(Unit.Class) += 1;
		if (bPartyWon)
		{
			ClassWins.FindOrAdd(Unit.Class) += 1;
		}
	}
}
