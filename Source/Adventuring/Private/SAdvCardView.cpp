// Adventuring - greybox card layout.

#include "SAdvCardView.h"

#include "Engine/Texture2D.h"
#include "SimCardDefs.h"
#include "SimCardGen.h"
#include "SimContent.h"
#include "SimFormulas.h"
#include "SimTypes.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace AdvCardUI
{
	FSlateFontInfo Font(float Size, const char* Style = "Regular")
	{
		return FCoreStyle::GetDefaultFontStyle(Style, FMath::Max(6, FMath::RoundToInt(Size)));
	}

	FLinearColor TierColor(int32 Tier)
	{
		switch (Tier)
		{
		case 1: return FLinearColor(0.35f, 0.85f, 0.4f);
		case 2: return FLinearColor(0.4f, 0.65f, 1.f);
		case 3: return FLinearColor(1.f, 0.6f, 0.18f);
		default: return FLinearColor(0.78f, 0.78f, 0.8f);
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
		default: return FLinearColor(0.5f, 0.5f, 0.55f);
		}
	}

	FText Txt(const FString& String)
	{
		return FText::FromString(String);
	}
}

void SAdvCardView::Construct(const FArguments& InArgs)
{
	const float Scale = FMath::Max(0.3f, InArgs._Scale);
	const FSimContent* Content = InArgs._SimContent;
	const FSimCardDef* Card = Content ? Content->FindCard(InArgs._CardId) : nullptr;
	if (!Card)
	{
		ChildSlot
		[
			SNew(SBox).WidthOverride(BaseWidth * Scale).HeightOverride(BaseHeight * Scale)
			[
				SNew(STextBlock).Text(AdvCardUI::Txt(FString::Printf(TEXT("Unknown card %s"), *InArgs._CardId.ToString())))
			]
		];
		return;
	}

	const FName BaseId = Card->VariantOf.IsNone() ? Card->Id : Card->VariantOf;
	const FSimCardDef* Base = Content->FindCard(BaseId);
	const int32 Tier = FMath::Max(0, SimFormulas::RarityTier(Card->Rarity));
	const int32 Number = InArgs._SlotNumber > 0 ? InArgs._SlotNumber : (Base ? Base->Number : Card->Number);
	const bool bFoil = InArgs._Finish == FName(TEXT("Foil"));
	FrameBrush = FSlateColorBrush(bFoil ? FLinearColor(0.95f, 0.92f, 1.f) : AdvCardUI::TierColor(Tier) * 0.85f);

	// Type line: slot kind, tags, class.
	FString TagList;
	for (const FName EachTag : Card->Tags)
	{
		TagList += TagList.IsEmpty() ? EachTag.ToString() : FString(TEXT(", ")) + EachTag.ToString();
	}
	const FSimClassDef* ClassDef = Content->FindClass(Card->Pool);
	FString TypeLine = SimEnums::ToString(Card->Slot);
	if (!TagList.IsEmpty())
	{
		TypeLine += TEXT(" - ") + TagList;
	}
	if (ClassDef)
	{
		TypeLine += TEXT(" - ") + ClassDef->Name;
	}
	const FString Cost = Card->Cost > 0 ? FString::Printf(TEXT("%d %s"), Card->Cost, *Card->Resource.ToString()) : FString(TEXT("Free"));

	FName GenBase;
	int32 GenTier = 0;
	int32 GenQuality = 0;
	int32 GenSeed = 0;
	FString Footer = SimFormulas::RarityName(Tier);
	if (SimCardGen::ParseInstanceId(Card->Id, GenBase, GenTier, GenQuality, GenSeed))
	{
		Footer += FString::Printf(TEXT("   Q%d"), GenQuality);
	}
	if (bFoil)
	{
		Footer += TEXT("   Foil");
	}

	TSharedRef<SVerticalBox> Face = SNew(SVerticalBox)
		// Title and cost. The right padding leaves the watermark clear.
		+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(8.f * Scale, 6.f * Scale, 44.f * Scale, 2.f * Scale))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(STextBlock).Font(AdvCardUI::Font(11.f * Scale, "Bold")).ColorAndOpacity(FSlateColor(AdvCardUI::TierColor(Tier)))
				.AutoWrapText(true).Text(AdvCardUI::Txt(Card->Name))
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(8.f * Scale, 0.f, 8.f * Scale, 4.f * Scale))
		[
			SNew(STextBlock).Font(AdvCardUI::Font(8.f * Scale, "Bold")).ColorAndOpacity(FSlateColor(FLinearColor(1.f, 0.82f, 0.35f)))
			.Text(AdvCardUI::Txt(Cost))
		]
		// Art box.
		+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(8.f * Scale, 0.f))
		[
			MakeArt(*Card, BaseId, Scale)
		]
		// Type line.
		+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(8.f * Scale, 4.f * Scale, 8.f * Scale, 2.f * Scale))
		[
			SNew(STextBlock).Font(AdvCardUI::Font(7.f * Scale)).ColorAndOpacity(FSlateColor(FLinearColor(0.62f, 0.64f, 0.7f)))
			.AutoWrapText(true).Text(AdvCardUI::Txt(TypeLine))
		]
		// Rules and flavor.
		+ SVerticalBox::Slot().FillHeight(1.f).Padding(FMargin(8.f * Scale, 2.f * Scale))
		[
			MakeRules(*Card, InArgs._PlayedTier, Scale)
		]
		// Footer.
		+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(8.f * Scale, 0.f, 8.f * Scale, 5.f * Scale))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(STextBlock).Font(AdvCardUI::Font(7.f * Scale, "Bold")).ColorAndOpacity(FSlateColor(AdvCardUI::TierColor(Tier)))
				.Text(AdvCardUI::Txt(Footer.ToUpper()))
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(STextBlock).Font(AdvCardUI::Font(7.f * Scale)).ColorAndOpacity(FSlateColor(FLinearColor(0.55f, 0.57f, 0.62f)))
				.Text(AdvCardUI::Txt(InArgs._Note))
			]
		];

	ChildSlot
	[
		SNew(SBox).WidthOverride(BaseWidth * Scale).HeightOverride(BaseHeight * Scale).Clipping(EWidgetClipping::ClipToBounds)
		.ToolTipText(AdvCardUI::Txt(FString::Printf(TEXT("%s\n%s"), *Card->Id.ToString(), *Card->FullText())))
		[
			SNew(SBorder)
			.BorderImage(&FrameBrush)
			.Padding(FMargin(3.f * Scale))
			[
				SNew(SBorder)
				.BorderImage(&FaceBrush)
				.Padding(0.f)
				[
					SNew(SOverlay)
					+ SOverlay::Slot()
					[
						Face
					]
					// The slot number as a faint watermark, top right: no label needed.
					+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(FMargin(0.f, 0.f, 6.f * Scale, 0.f))
					[
						SNew(STextBlock).Font(AdvCardUI::Font(22.f * Scale, "Bold"))
						.ColorAndOpacity(FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.16f)))
						.Text(AdvCardUI::Txt(Number > 0 ? FString::Printf(TEXT("#%d"), Number) : FString()))
					]
				]
			]
		]
	];
}

TSharedRef<SWidget> SAdvCardView::MakeArt(const FSimCardDef& Card, FName BaseId, float Scale)
{
	const float Width = (BaseWidth - 22.f) * Scale;
	const float Height = Width * 0.75f;
	// Art by the Common's id, so all tiers share it: /Game/CardArt/T_sunder.
	const FString Name = FString::Printf(TEXT("T_%s"), *BaseId.ToString());
	const FString Path = FString::Printf(TEXT("/Game/CardArt/%s.%s"), *Name, *Name);
	UTexture2D* Texture = LoadObject<UTexture2D>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (Texture)
	{
		ArtTexture.Reset(Texture);
		ArtBrush = FSlateBrush();
		ArtBrush.SetResourceObject(Texture);
		ArtBrush.ImageSize = FVector2D(Width, Height);
		return SNew(SBox).WidthOverride(Width).HeightOverride(Height)
			[
				SNew(SImage).Image(&ArtBrush)
			];
	}
	// No art yet: a box in the slot's band colour that says which texture to make.
	ArtFallbackBrush = FSlateColorBrush(AdvCardUI::BandColor(Card.Number) * 0.22f + FLinearColor(0.f, 0.f, 0.f, 1.f));
	return SNew(SBox).WidthOverride(Width).HeightOverride(Height)
		[
			SNew(SBorder)
			.BorderImage(&ArtFallbackBrush)
			.HAlign(HAlign_Center).VAlign(VAlign_Center)
			[
				SNew(STextBlock).Font(AdvCardUI::Font(7.f * Scale)).ColorAndOpacity(FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.35f)))
				.Text(AdvCardUI::Txt(FString::Printf(TEXT("art: CardArt/%s"), *Name)))
			]
		];
}

TSharedRef<SWidget> SAdvCardView::MakeRules(const FSimCardDef& Card, int32 PlayedTier, float Scale)
{
	TSharedRef<SVerticalBox> Rules = SNew(SVerticalBox);
	const FLinearColor RulesColor(0.88f, 0.88f, 0.9f);
	const FLinearColor Locked(0.45f, 0.46f, 0.5f);

	Rules->AddSlot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 3.f * Scale))
	[
		SNew(STextBlock).Font(AdvCardUI::Font(8.f * Scale)).ColorAndOpacity(FSlateColor(RulesColor)).AutoWrapText(true)
		.Text(AdvCardUI::Txt(Card.Text))
	];
	for (const FSimCardTierLine& Line : Card.TierLines)
	{
		const bool bLive = Line.Tier <= PlayedTier;
		const FString Text = bLive ? Line.Text
			: FString::Printf(TEXT("%s (level %d)"), *Line.Text, SimFormulas::TierUnlockLevel(Line.Tier));
		Rules->AddSlot().AutoHeight().Padding(FMargin(0.f, 1.f * Scale))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(FMargin(0.f, 3.f * Scale, 4.f * Scale, 0.f))
			[
				SNew(SBox).WidthOverride(6.f * Scale).HeightOverride(6.f * Scale)
				[
					SNew(SImage).Image(&PipBrush).ColorAndOpacity(FSlateColor(bLive ? AdvCardUI::TierColor(Line.Tier) : Locked))
				]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f)
			[
				SNew(STextBlock).Font(AdvCardUI::Font(8.f * Scale)).AutoWrapText(true)
				.ColorAndOpacity(FSlateColor(bLive ? RulesColor : Locked))
				.Text(AdvCardUI::Txt(Text))
			]
		];
	}
	if (!Card.Flavor.IsEmpty())
	{
		Rules->AddSlot().AutoHeight().Padding(FMargin(0.f, 4.f * Scale, 0.f, 0.f))
		[
			SNew(STextBlock).Font(AdvCardUI::Font(7.5f * Scale, "Italic")).ColorAndOpacity(FSlateColor(FLinearColor(0.62f, 0.6f, 0.55f)))
			.AutoWrapText(true).Text(AdvCardUI::Txt(Card.Flavor))
		];
	}
	return Rules;
}
