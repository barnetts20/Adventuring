// Adventuring - greybox card layout.

#pragma once

#include "CoreMinimal.h"
#include "Brushes/SlateColorBrush.h"
#include "Styling/SlateBrush.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SCompoundWidget.h"

struct FSimContent;
struct FSimCardDef;
class UTexture2D;

/**
 * The standard card face (Sam, 2026-11-29), ready for generated art. Top to bottom:
 *
 *   title (rarity colour) ............ cost        <- "#24" watermark, faint, top right: the deck slot it fits
 *   [ art box, 4:3 ]                                <- /Game/CardArt/T_<common id> when that texture exists
 *   type line: Primary - Attack, Melee - Warrior
 *   rules: the card's text, then one line per rarity tier, each with a tier pip (Uncommon green, Rare blue,
 *          Legendary orange). Lines above what the hero has unlocked are dimmed with the level they unlock at.
 *   flavor text, italic, when the card has any
 *   footer: rarity and quality
 *
 * The art is looked up by the Common's id, so every tier of a card shares one picture: art for sunder goes in
 * Content/CardArt/T_sunder (a 1200x900 texture). Finish is the cosmetic hook (foil and alternate art later); for
 * now "Foil" only changes the frame colour. Plain Slate, no assets needed.
 */
class SAdvCardView : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAdvCardView)
		: _SimContent(nullptr)
		, _SlotNumber(0)
		, _PlayedTier(3)
		, _Scale(1.f)
	{}
		SLATE_ARGUMENT(const FSimContent*, SimContent)
		SLATE_ARGUMENT(FName, CardId)
		/** The slot the copy fits, for the watermark (a mutated copy fits another); 0 = the card's own number. */
		SLATE_ARGUMENT(int32, SlotNumber)
		/** Highest tier the hero can play (SimFormulas::MaxCardTier); lines above it are dimmed. */
		SLATE_ARGUMENT(int32, PlayedTier)
		/** Cosmetic finish (FAdvOwnedCard::Finish). */
		SLATE_ARGUMENT(FName, Finish)
		/** A short note under the card (pull kind, "duplicate", "mutated to 7"). */
		SLATE_ARGUMENT(FString, Note)
		/** 1 = 250 x 360 pixels. */
		SLATE_ARGUMENT(float, Scale)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	/** Card width and height at scale 1. */
	static constexpr float BaseWidth = 250.f;
	static constexpr float BaseHeight = 360.f;

private:
	TSharedRef<SWidget> MakeArt(const FSimCardDef& Card, FName BaseId, float Scale);
	TSharedRef<SWidget> MakeRules(const FSimCardDef& Card, int32 PlayedTier, float Scale);

	FSlateColorBrush FrameBrush = FSlateColorBrush(FLinearColor::White);
	FSlateColorBrush FaceBrush = FSlateColorBrush(FLinearColor(0.07f, 0.075f, 0.09f, 1.f));
	FSlateColorBrush ArtFallbackBrush = FSlateColorBrush(FLinearColor::White);
	FSlateColorBrush PipBrush = FSlateColorBrush(FLinearColor::White);
	FSlateBrush ArtBrush;
	TStrongObjectPtr<UTexture2D> ArtTexture;
};
