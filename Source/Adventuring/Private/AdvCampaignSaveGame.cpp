// Adventuring - campaign and profile saves (narrative foundations step 1).

#include "AdvCampaignSaveGame.h"
#include "Kismet/GameplayStatics.h"

namespace
{
	constexpr int32 SaveUser = 0;
	const TCHAR* const ProfileSlot = TEXT("Profile");
}

const TCHAR* const UAdvCampaignSaveGame::ManualSlot = TEXT("Campaign");
const TCHAR* const UAdvCampaignSaveGame::AutoSlot = TEXT("Autosave");

bool UAdvCampaignSaveGame::Exists(const FString& Slot)
{
	return UGameplayStatics::DoesSaveGameExist(Slot, SaveUser);
}

UAdvCampaignSaveGame* UAdvCampaignSaveGame::Load(const FString& Slot)
{
	if (!Exists(Slot))
	{
		return nullptr;
	}
	return Cast<UAdvCampaignSaveGame>(UGameplayStatics::LoadGameFromSlot(Slot, SaveUser));
}

bool UAdvCampaignSaveGame::Write(const FString& Slot, const FString& Json, FString& OutError)
{
	UAdvCampaignSaveGame* Save = Cast<UAdvCampaignSaveGame>(UGameplayStatics::CreateSaveGameObject(UAdvCampaignSaveGame::StaticClass()));
	if (!Save)
	{
		OutError = TEXT("Could not make a save object");
		return false;
	}
	Save->Version = SimSave::CampaignVersion;
	Save->CampaignJson = Json;
	Save->SavedAt = FDateTime::Now();
	FSimCampaignSaveInfo Info;
	TArray<FString> Errors;
	if (SimSave::PeekCampaign(Json, Info, Errors))
	{
		Save->Summary = FString::Printf(TEXT("Day %d, %s (%d heroes standing)"), Info.Day, *Info.ZoneName, Info.LivingHeroes);
	}
	if (!UGameplayStatics::SaveGameToSlot(Save, Slot, SaveUser))
	{
		OutError = FString::Printf(TEXT("Could not write the %s save slot"), *Slot);
		return false;
	}
	return true;
}

UAdvProfileSaveGame* UAdvProfileSaveGame::LoadOrCreate()
{
	if (UGameplayStatics::DoesSaveGameExist(ProfileSlot, SaveUser))
	{
		if (UAdvProfileSaveGame* Loaded = Cast<UAdvProfileSaveGame>(UGameplayStatics::LoadGameFromSlot(ProfileSlot, SaveUser)))
		{
			return Loaded;
		}
	}
	return Cast<UAdvProfileSaveGame>(UGameplayStatics::CreateSaveGameObject(UAdvProfileSaveGame::StaticClass()));
}

bool UAdvProfileSaveGame::Save()
{
	return UGameplayStatics::SaveGameToSlot(this, ProfileSlot, SaveUser);
}

FSimProfile UAdvProfileSaveGame::GetProfile() const
{
	FSimProfile Profile;
	TArray<FString> Errors;
	SimSave::ReadProfile(ProfileJson, Profile, Errors);
	for (const FString& Error : Errors)
	{
		UE_LOG(LogTemp, Warning, TEXT("Profile: %s"), *Error);
	}
	return Profile;
}

void UAdvProfileSaveGame::SetProfile(const FSimProfile& Profile)
{
	SimSave::WriteProfile(Profile, ProfileJson);
}
