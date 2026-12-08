// Adventuring - headless rules core.

#include "SimContent.h"

#include "SimCardGen.h"
#include "SimFormulas.h"

void FSimContent::Reset()
{
	Weapons.Reset();
	Armors.Reset();
	Classes.Reset();
	Races.Reset();
	Units.Reset();
	Scenarios.Reset();
	Cards.Reset();
	GeneratedCards.Reset();
	AuthoredRarity.Reset();
	SharedRares.Reset();
}

const FSimCardDef* FSimContent::FindCard(FName Id) const
{
	if (const FSimCardDef* Found = Cards.Find(Id))
	{
		return Found;
	}
	if (const TSharedPtr<FSimCardDef>* Made = GeneratedCards.Find(Id))
	{
		return Made->Get();
	}
	FName BaseId;
	int32 Tier = 0;
	int32 Quality = 0;
	int32 Seed = 0;
	if (!SimCardGen::ParseInstanceId(Id, BaseId, Tier, Quality, Seed))
	{
		return nullptr;
	}
	TSharedPtr<FSimCardDef> Def = MakeShared<FSimCardDef>();
	if (!SimCardGen::Generate(*this, BaseId, Tier, Quality, Seed, *Def))
	{
		Def = nullptr;
	}
	else
	{
		Def->Id = Id;
	}
	GeneratedCards.Add(Id, Def);
	return Def.Get();
}

const FSimCardDef* FSimContent::FindVariant(FName BaseId, int32 Tier) const
{
	for (const TPair<FName, FSimCardDef>& Pair : Cards)
	{
		if (Pair.Value.VariantOf == BaseId && SimFormulas::RarityTier(Pair.Value.Rarity) == Tier)
		{
			return &Pair.Value;
		}
	}
	return nullptr;
}

bool SimDeck::ParseSwap(FName Entry, FName& OutCardId, int32& OutSlot)
{
	const FString Text = Entry.ToString();
	FString CardPart;
	FString SlotPart;
	OutSlot = 0;
	if (!Text.Split(TEXT("@"), &CardPart, &SlotPart))
	{
		OutCardId = Entry;
		return true;
	}
	OutCardId = FName(*CardPart);
	if (SlotPart.IsEmpty() || SlotPart.Len() > 3)
	{
		return false;
	}
	for (int32 Index = 0; Index < SlotPart.Len(); ++Index)
	{
		const TCHAR Digit = SlotPart[Index];
		if (Digit < TEXT('0') || Digit > TEXT('9'))
		{
			OutSlot = 0;
			return false;
		}
		OutSlot = OutSlot * 10 + (Digit - TEXT('0'));
	}
	return OutSlot > 0;
}
