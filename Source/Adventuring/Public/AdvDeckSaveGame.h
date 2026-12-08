// Adventuring - greybox deck management.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "SimDeckBuild.h"
#include "AdvDeckSaveGame.generated.h"

struct FSimContent;
struct FSimState;

/** A deck the player built: 25 card ids, slot 1 first, for one subclass. */
USTRUCT()
struct FAdvSavedDeck
{
	GENERATED_BODY()

	UPROPERTY()
	FGuid Id;

	UPROPERTY()
	FString Name;

	/** The hero preset it is for (guardian_warrior...). */
	UPROPERTY()
	FName Subclass;

	/** Card ids, slot 1 first. Generated instance ids ("sunder~2.14.3071") are fine. */
	UPROPERTY()
	TArray<FName> Slots;
};

/**
 * One owned card above Common, or one whose number mutated (see FSimOwnedCard). Drops, booster boxes and
 * rewards add these; every Common of a class pool is always available and isn't listed.
 */
USTRUCT()
struct FAdvOwnedCard
{
	GENERATED_BODY()

	/** A hand-written tier or a generated instance id; the id carries tier, quality and rider seed. */
	UPROPERTY()
	FName CardId;

	/** The slot the copy goes in when it mutated; 0 = the card's own number. */
	UPROPERTY()
	int32 Slot = 0;

	/** Cosmetic finish for later (foil, alternate art...). None = the standard card. Doesn't change play. */
	UPROPERTY()
	FName Finish;
};

/**
 * The player's decks, which deck each subclass uses, and the card collection. One save slot ("Decks"),
 * written by the deck manager screen and read when a fight starts (AAdvCombatDirector::StartFight).
 */
UCLASS()
class ADVENTURING_API UAdvDeckSaveGame : public USaveGame
{
	GENERATED_BODY()

public:
	/** Loads the "Decks" slot, or makes an empty save if there is none yet. Never null. */
	static UAdvDeckSaveGame* LoadOrCreate();
	/** Writes the "Decks" slot. */
	bool Save();

	UPROPERTY()
	int32 Version = 1;

	UPROPERTY()
	TArray<FAdvSavedDeck> Decks;

	/** Subclass to the deck it fights with. Missing = the subclass's default deck. */
	UPROPERTY()
	TMap<FName, FGuid> ActiveDecks;

	/** The collection: cards above Common and mutated copies. */
	UPROPERTY()
	TArray<FAdvOwnedCard> OwnedCards;

	/** Class mastery (SimBooster): campaigns finished with each class (warrior, rogue...) in the party. */
	UPROPERTY()
	TMap<FName, int32> ClassCampaigns;

	/** Fights won with each class, any subclass: a stat for the mastery readout. */
	UPROPERTY()
	TMap<FName, int32> ClassWins;

	/** Fights finished with each class, won or lost, for the mastery readout. */
	UPROPERTY()
	TMap<FName, int32> ClassFights;

	/** Adds a card to the collection, unless it is a plain Common (always owned). Returns true when it was added. */
	bool AddOwned(const FSimContent& Content, FName CardId, int32 MutatedSlot);
	int32 WinsWith(FName Class) const;
	int32 CampaignsWith(FName Class) const;
	/** SimBooster::MasteryRank of the class's finished campaigns. */
	int32 MasteryRank(FName Class) const;
	/** A campaign ended (not abandoned): each class among these hero presets gets one, counted once a class. */
	void RecordCampaign(const FSimContent& Content, const TArray<FName>& HeroTemplates);
	/** After a fight: every party hero's class gets a fight, and a win if the party won. Each class counts once. */
	void RecordFight(const FSimContent& Content, const FSimState& State, bool bPartyWon);

	FAdvSavedDeck* FindDeck(const FGuid& Id);
	const FAdvSavedDeck* FindDeck(const FGuid& Id) const;
	/** The subclass's active saved deck, or null when it uses its default deck. */
	const FAdvSavedDeck* FindActiveDeck(FName Subclass) const;

	/** The collection in the sim's terms. */
	void GetOwned(TArray<FSimOwnedCard>& OutOwned) const;
	static FSimDeckList ToSim(const FAdvSavedDeck& Deck);

	/**
	 * Puts each party hero's active deck on it (by its preset id), before the fight's StartCombat. Slots that no longer
	 * fit (content changed since the save) keep the preset's card; the messages go to OutErrors.
	 */
	void ApplyActiveDecks(const FSimContent& Content, FSimState& State, TArray<FString>& OutErrors) const;
};
