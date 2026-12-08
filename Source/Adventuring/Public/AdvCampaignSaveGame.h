// Adventuring - campaign and profile saves (narrative foundations step 1).

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "SimSave.h"
#include "AdvCampaignSaveGame.generated.h"

/**
 * One saved campaign in a save slot: the sim's campaign save text (SimSave::WriteCampaign) and a few lines about it
 * for a slot list. The sim owns the format; this class only stores it.
 *
 * Slots: "Campaign" (the player's save) and "Autosave" (written at every long rest on the world map).
 */
UCLASS()
class ADVENTURING_API UAdvCampaignSaveGame : public USaveGame
{
	GENERATED_BODY()

public:
	static const TCHAR* const ManualSlot;
	static const TCHAR* const AutoSlot;

	/** The slot's save, or null if there is none (or it isn't a campaign save). */
	static UAdvCampaignSaveGame* Load(const FString& Slot);
	static bool Exists(const FString& Slot);
	/** Writes Json to the slot, with its summary. */
	static bool Write(const FString& Slot, const FString& Json, FString& OutError);

	/** SimSave::CampaignVersion of the text when written. */
	UPROPERTY()
	int32 Version = 0;

	/** The campaign: SimSave's JSON. */
	UPROPERTY()
	FString CampaignJson;

	UPROPERTY()
	FDateTime SavedAt;

	/** For a slot list: "Day 4, Thornwick (4 heroes)". */
	UPROPERTY()
	FString Summary;
};

/**
 * What lasts across campaigns (SimSave's FSimProfile, as text): unlocks, legacy items and the record of every campaign.
 * The card pool is not here: it already lives in the deck save (UAdvDeckSaveGame::OwnedCards). One slot, "Profile".
 */
UCLASS()
class ADVENTURING_API UAdvProfileSaveGame : public USaveGame
{
	GENERATED_BODY()

public:
	/** Loads the "Profile" slot, or makes an empty one. Never null. */
	static UAdvProfileSaveGame* LoadOrCreate();
	bool Save();

	/** The profile as the sim reads it (empty if the text is missing or bad; problems go to the log). */
	FSimProfile GetProfile() const;
	void SetProfile(const FSimProfile& Profile);

	UPROPERTY()
	FString ProfileJson;
};
