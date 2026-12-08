// Adventuring - greybox world map (world map step 3).

#include "SAdvWorldMap.h"

#include "AdvCampaignSaveGame.h"
#include "AdvCombatDirector.h"
#include "SimJournalView.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "Rendering/DrawElements.h"
#include "SimArea.h"
#include "SimWorldCampaign.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

float SAdvWorldMap::HoursPerSecond = 2.f;

namespace AdvWorldUI
{
	const FLinearColor TextColor(0.88f, 0.88f, 0.9f);
	const FLinearColor Dim(0.55f, 0.57f, 0.62f);
	const FLinearColor Good(0.4f, 0.9f, 0.45f);
	const FLinearColor Bad(1.f, 0.4f, 0.35f);
	const FLinearColor Gold(1.f, 0.82f, 0.35f);
	const FLinearColor Ink(0.16f, 0.13f, 0.1f);

	FSlateFontInfo Font(int32 Size, bool bBold = false)
	{
		return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
	}

	FText Txt(const FString& String)
	{
		return FText::FromString(String);
	}

	FLinearColor KindColor(FName Kind)
	{
		const FString Text = Kind.ToString();
		if (Text == TEXT("city")) { return FLinearColor(0.35f, 0.24f, 0.54f); }
		if (Text == TEXT("town")) { return FLinearColor(0.18f, 0.36f, 0.60f); }
		if (Text == TEXT("village")) { return FLinearColor(0.31f, 0.53f, 0.78f); }
		if (Text == TEXT("camp")) { return FLinearColor(0.76f, 0.49f, 0.17f); }
		if (Text == TEXT("cemetery")) { return FLinearColor(0.42f, 0.42f, 0.42f); }
		if (Text == TEXT("ruins")) { return FLinearColor(0.54f, 0.35f, 0.27f); }
		if (Text == TEXT("wilds")) { return FLinearColor(0.25f, 0.48f, 0.23f); }
		if (Text == TEXT("cave")) { return FLinearColor(0.29f, 0.29f, 0.23f); }
		if (Text == TEXT("tower")) { return FLinearColor(0.48f, 0.18f, 0.18f); }
		if (Text == TEXT("shrine")) { return FLinearColor(0.79f, 0.64f, 0.15f); }
		if (Text == TEXT("dungeon")) { return FLinearColor(0.54f, 0.12f, 0.12f); }
		return FLinearColor(0.33f, 0.33f, 0.33f);
	}

	/** Splits a polyline into dashes (Dash on, Gap off); Gap 0 = one solid line. */
	void Dashes(const TArray<FVector2f>& Line, float Dash, float Gap, TArray<TArray<FVector2f>>& OutPieces)
	{
		if (Gap <= 0.f)
		{
			OutPieces.Add(Line);
			return;
		}
		bool bOn = true;
		float Left = Dash;
		TArray<FVector2f> Piece;
		for (int32 Index = 0; Index + 1 < Line.Num(); ++Index)
		{
			FVector2f From = Line[Index];
			const FVector2f To = Line[Index + 1];
			float Length = (To - From).Size();
			const FVector2f Dir = Length > 0.f ? (To - From) / Length : FVector2f::ZeroVector;
			while (Length > 0.f)
			{
				const float Step = FMath::Min(Left, Length);
				const FVector2f Next = From + Dir * Step;
				if (bOn)
				{
					if (Piece.Num() == 0)
					{
						Piece.Add(From);
					}
					Piece.Add(Next);
				}
				From = Next;
				Length -= Step;
				Left -= Step;
				if (Left <= 0.f)
				{
					if (bOn && Piece.Num() > 1)
					{
						OutPieces.Add(Piece);
					}
					Piece.Reset();
					bOn = !bOn;
					Left = bOn ? Dash : Gap;
				}
			}
		}
		if (bOn && Piece.Num() > 1)
		{
			OutPieces.Add(Piece);
		}
	}

	FVector2D MeasureText(const FString& Text, const FSlateFontInfo& FontInfo)
	{
		if (!FSlateApplication::IsInitialized())
		{
			return FVector2D(Text.Len() * 7.0, 14.0);
		}
		return FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Text, FontInfo);
	}
}

// =====================================================================================================================
// The canvas

void SAdvWorldMapCanvas::Construct(const FArguments& InArgs)
{
	Owner = InArgs._Owner;
	CircleBrushes.Reserve(25);
	for (int32 Radius = 0; Radius <= 24; ++Radius)
	{
		CircleBrushes.Add(FSlateRoundedBoxBrush(FLinearColor::White, static_cast<float>(FMath::Max(1, Radius))));
	}
	ChildSlot
	[
		SNew(SSpacer)
	];
}

FVector2D SAdvWorldMapCanvas::ToLocal(const FVector2D& LocalSize, const FSimWorldPoint& Point) const
{
	const FSimWorldCampaign* Campaign = Owner ? Owner->Campaign() : nullptr;
	const double Width = Campaign ? Campaign->Rules.Width : 1000.0;
	const double Height = Campaign ? Campaign->Rules.Height : 700.0;
	const double Scale = FMath::Min(LocalSize.X / Width, LocalSize.Y / Height);
	const FVector2D Offset((LocalSize.X - Width * Scale) * 0.5, (LocalSize.Y - Height * Scale) * 0.5);
	return Offset + FVector2D(Point.X * Scale, Point.Y * Scale);
}

int32 SAdvWorldMapCanvas::ZoneAt(const FVector2D& LocalSize, const FVector2D& Local) const
{
	const FSimWorldCampaign* Campaign = Owner ? Owner->Campaign() : nullptr;
	const FSimWorldKnowledge* Known = Owner ? Owner->ShownKnowledge() : nullptr;
	if (!Campaign || !Known)
	{
		return INDEX_NONE;
	}
	int32 Best = INDEX_NONE;
	double BestDist = 22.0 * 22.0;
	for (const FSimWorldZone& Zone : Campaign->World.Zones)
	{
		if (!Known->IsKnown(Zone.Index))
		{
			continue;
		}
		const double Dist = FVector2D::DistSquared(ToLocal(LocalSize, Zone.Position), Local);
		if (Dist < BestDist)
		{
			BestDist = Dist;
			Best = Zone.Index;
		}
	}
	return Best;
}

FReply SAdvWorldMapCanvas::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (MouseEvent.GetEffectingButton() != EKeys::LeftMouseButton || !Owner)
	{
		return FReply::Unhandled();
	}
	const FVector2D Local = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
	Owner->ClickZone(ZoneAt(MyGeometry.GetLocalSize(), Local));
	return FReply::Handled();
}

FReply SAdvWorldMapCanvas::OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	HoverLocal = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
	HoverZone = ZoneAt(MyGeometry.GetLocalSize(), HoverLocal);
	return FReply::Unhandled();
}

void SAdvWorldMapCanvas::OnMouseLeave(const FPointerEvent& MouseEvent)
{
	HoverZone = INDEX_NONE;
	SCompoundWidget::OnMouseLeave(MouseEvent);
}

int32 SAdvWorldMapCanvas::OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
	FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const
{
	const FVector2D Size = AllottedGeometry.GetLocalSize();
	FSlateDrawElement::MakeBox(OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(), &ParchmentBrush);

	const FSimWorldCampaign* Campaign = Owner ? Owner->Campaign() : nullptr;
	const FSimWorldKnowledge* Known = Owner ? Owner->ShownKnowledge() : nullptr;
	if (!Campaign || !Known)
	{
		FSlateDrawElement::MakeText(OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(FVector2D(600.0, 30.0), FSlateLayoutTransform(FVector2D(20.0, 20.0))),
			FString(TEXT("No world: the world files failed to load (see the output log)")), AdvWorldUI::Font(14, true), ESlateDrawEffect::None, AdvWorldUI::Ink);
		return LayerId + 1;
	}
	const FSimWorld& World = Campaign->World;
	const FGeometry& Geo = AllottedGeometry;
	const auto Line = [&OutDrawElements, &Geo](int32 Layer, const TArray<FVector2f>& Points, const FLinearColor& Color, float Thickness)
	{
		FSlateDrawElement::MakeLines(OutDrawElements, Layer, Geo.ToPaintGeometry(), Points, ESlateDrawEffect::None, Color, true, Thickness);
	};
	const auto RoutePoints = [this, &Size](const FSimWorldRoute& Route)
	{
		TArray<FVector2f> Points;
		for (const FSimWorldPoint& Point : Route.Points)
		{
			Points.Add(FVector2f(ToLocal(Size, Point)));
		}
		return Points;
	};
	const auto Circle = [this, &OutDrawElements, &Geo](int32 Layer, const FVector2D& Center, float Radius, const FLinearColor& Color)
	{
		const int32 Pixels = FMath::Clamp(FMath::RoundToInt(Radius), 1, CircleBrushes.Num() - 1);
		FSlateDrawElement::MakeBox(OutDrawElements, Layer, Geo.ToPaintGeometry(FVector2D(Pixels * 2.0, Pixels * 2.0), FSlateLayoutTransform(Center - FVector2D(static_cast<double>(Pixels), static_cast<double>(Pixels)))),
			&CircleBrushes[Pixels], ESlateDrawEffect::None, Color);
	};
	const auto Label = [&OutDrawElements, &Geo](int32 Layer, const FString& Text, const FVector2D& Center, const FSlateFontInfo& FontInfo, const FLinearColor& Color)
	{
		const FVector2D TextSize = AdvWorldUI::MeasureText(Text, FontInfo);
		FSlateDrawElement::MakeText(OutDrawElements, Layer, Geo.ToPaintGeometry(TextSize, FSlateLayoutTransform(Center - FVector2D(TextSize.X * 0.5, 0.0))),
			Text, FontInfo, ESlateDrawEffect::None, Color);
	};

	// Routes the party knows.
	const int32 RouteLayer = LayerId + 1;
	for (int32 Index = 0; Index < World.Routes.Num(); ++Index)
	{
		if (!Known->IsRouteKnown(Index))
		{
			continue;
		}
		const FSimWorldRoute& Route = World.Routes[Index];
		FLinearColor Color(0.48f, 0.32f, 0.19f);
		float Thickness = 4.f;
		float Dash = 0.f;
		float Gap = 0.f;
		switch (Route.Kind)
		{
		case ESimRouteKind::Trail: Color = FLinearColor(0.54f, 0.48f, 0.35f); Thickness = 2.5f; Dash = 10.f; Gap = 6.f; break;
		case ESimRouteKind::Wild: Color = FLinearColor(0.42f, 0.56f, 0.35f); Thickness = 2.5f; Dash = 3.f; Gap = 6.f; break;
		case ESimRouteKind::Secret: Color = FLinearColor(0.63f, 0.13f, 0.13f); Thickness = 2.5f; Dash = 5.f; Gap = 5.f; break;
		case ESimRouteKind::Gate: Color = FLinearColor(0.70f, 0.66f, 0.58f); Thickness = 3.f; break;
		default: break;
		}
		TArray<TArray<FVector2f>> Pieces;
		AdvWorldUI::Dashes(RoutePoints(Route), Dash, Gap, Pieces);
		for (const TArray<FVector2f>& Piece : Pieces)
		{
			Line(RouteLayer, Piece, Color, Thickness);
		}
	}

	// The planned trip in gold.
	const TArray<int32>& Planned = Owner->GetPlannedPath();
	for (int32 Step = 0; Step + 1 < Planned.Num(); ++Step)
	{
		const int32 RouteIndex = World.FindRoute(Planned[Step], Planned[Step + 1]);
		if (RouteIndex != INDEX_NONE)
		{
			Line(RouteLayer + 1, RoutePoints(World.Routes[RouteIndex]), FLinearColor(0.95f, 0.7f, 0.1f, 0.8f), 7.f);
		}
	}

	// Zones: visited ones in their kind's colour, seen ones faded with a "?", hidden ones not at all.
	const int32 ZoneLayer = RouteLayer + 2;
	for (const FSimWorldZone& Zone : World.Zones)
	{
		if (!Known->IsKnown(Zone.Index))
		{
			continue;
		}
		const bool bVisited = Known->IsVisited(Zone.Index);
		const FVector2D Center = ToLocal(Size, Zone.Position);
		const float Radius = Zone.bSettlement ? 13.f : 10.f;
		const bool bSelected = Zone.Index == Owner->GetSelectedZone();
		const bool bStart = Zone.Index == World.Start;
		Circle(ZoneLayer, Center, Radius + (bSelected || bStart ? 4.f : 2.f), bSelected ? FLinearColor(0.95f, 0.7f, 0.1f) : (bStart ? FLinearColor(0.75f, 0.55f, 0.1f) : AdvWorldUI::Ink));
		FLinearColor Fill = AdvWorldUI::KindColor(Zone.Kind);
		if (!bVisited)
		{
			Fill = FMath::Lerp(Fill, FLinearColor(0.86f, 0.80f, 0.66f), 0.6f);
		}
		Circle(ZoneLayer + 1, Center, Radius, Fill);
		if (!bVisited)
		{
			Label(ZoneLayer + 2, TEXT("?"), Center - FVector2D(0.0, 8.0), AdvWorldUI::Font(10, true), AdvWorldUI::Ink);
		}
		const FString Name = Zone.Name + (Zone.bSecret ? TEXT(" *") : TEXT(""));
		const FVector2D LabelAt = Zone.bSecret ? Center - FVector2D(0.0, Radius + 18.0) : Center + FVector2D(0.0, Radius + 3.0);
		Label(ZoneLayer + 2, Name, LabelAt, AdvWorldUI::Font(9, bVisited), bVisited ? AdvWorldUI::Ink : AdvWorldUI::Ink.CopyWithNewOpacity(0.7f));
	}

	// The party.
	const int32 TokenLayer = ZoneLayer + 3;
	const FVector2D Token = ToLocal(Size, Owner->TokenPosition());
	Circle(TokenLayer, Token, 9.f, AdvWorldUI::Ink);
	Circle(TokenLayer + 1, Token, 6.5f, FLinearColor(1.f, 0.85f, 0.2f));

	// Hover: what the party knows of the zone, and the trip there.
	int32 TopLayer = TokenLayer + 2;
	if (World.Zones.IsValidIndex(HoverZone))
	{
		const FSimWorldZone& Zone = World.Zones[HoverZone];
		FString Tip = FString::Printf(TEXT("%s (%s)"), *Zone.Name, *Zone.Kind.ToString());
		if (Known->IsVisited(HoverZone))
		{
			Tip += FString::Printf(TEXT("\nDanger %d, area level %d"), Zone.Danger, Campaign->ZoneLevel(Zone.Index));
			if (const FSimZoneState* State = Campaign->ZoneStates.Find(HoverZone))
			{
				Tip += State->bDungeonDone ? TEXT("\nDungeon cleared") : TEXT("");
			}
		}
		else
		{
			Tip += TEXT("\nNot visited: danger unknown");
		}
		const FSimTravelPlan Plan = Campaign->PlanTo(HoverZone);
		if (Plan.Path.Num() > 1)
		{
			double Hours = 0.0;
			for (int32 Step = 0; Step + 1 < Plan.Path.Num(); ++Step)
			{
				Hours += World.Routes[World.FindRoute(Plan.Path[Step], Plan.Path[Step + 1])].Hours;
			}
			Tip += FString::Printf(TEXT("\n%.1f hours from here (%d leg%s)"), Hours, Plan.Path.Num() - 1, Plan.Path.Num() == 2 ? TEXT("") : TEXT("s"));
		}
		const FSlateFontInfo TipFont = AdvWorldUI::Font(10);
		const FVector2D TipSize = AdvWorldUI::MeasureText(Tip, TipFont) + FVector2D(12.0, 8.0);
		const FVector2D TipAt(FMath::Min(HoverLocal.X + 16.0, Size.X - TipSize.X - 4.0), FMath::Min(HoverLocal.Y + 16.0, Size.Y - TipSize.Y - 4.0));
		FSlateDrawElement::MakeBox(OutDrawElements, TopLayer, Geo.ToPaintGeometry(TipSize, FSlateLayoutTransform(TipAt)), &TipBrush);
		FSlateDrawElement::MakeText(OutDrawElements, TopLayer + 1, Geo.ToPaintGeometry(TipSize, FSlateLayoutTransform(TipAt + FVector2D(6.0, 4.0))),
			Tip, TipFont, ESlateDrawEffect::None, AdvWorldUI::TextColor);
		TopLayer += 1;
	}

	// Legend.
	const FString Legend = TEXT("Road: solid    Trail: dashed    Wild crossing: dotted    Hidden way: red    ?: seen, not visited    *: secret zone    Gold: your trip");
	FSlateDrawElement::MakeText(OutDrawElements, TopLayer, Geo.ToPaintGeometry(FVector2D(Size.X, 18.0), FSlateLayoutTransform(FVector2D(10.0, Size.Y - 22.0))),
		Legend, AdvWorldUI::Font(9), ESlateDrawEffect::None, AdvWorldUI::Ink);
	return TopLayer;
}

// =====================================================================================================================
// The screen

void SAdvWorldMap::Construct(const FArguments& InArgs)
{
	Director = InArgs._Director;
	OnClose = InArgs._OnClose;

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage_Lambda([this]() -> const FSlateBrush* { return IsZoneMode() ? &ClearBrush : &BackgroundBrush; })
		.Visibility_Lambda([this]() { return IsZoneMode() ? EVisibility::SelfHitTestInvisible : EVisibility::Visible; })
		.Padding(FMargin(12.f))
		[
			SNew(SHorizontalBox)
			.Visibility(EVisibility::SelfHitTestInvisible)
			+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 12.f, 0.f))
			[
				SNew(SAdvWorldMapCanvas).Owner(this)
				.Visibility_Lambda([this]() { return IsZoneMode() ? EVisibility::Collapsed : EVisibility::Visible; })
			]
			+ SHorizontalBox::Slot().AutoWidth()
			[
				SNew(SBox)
				.WidthOverride(440.f)
				[
					SNew(SBorder)
					.BorderImage(&PanelBrush)
					.Padding(FMargin(10.f))
					[
						SNew(SScrollBox)
						+ SScrollBox::Slot()
						[
							SAssignNew(Panel, SVerticalBox)
						]
					]
				]
			]
		]
	];
	RebuildPanel();
}

bool SAdvWorldMap::IsZoneMode() const
{
	const FSimWorldCampaign* World = Campaign();
	return World && World->IsWalkable() && World->Phase == ESimCampaignPhase::InArea && World->CurrentLayout();
}

FSimWorldCampaign* SAdvWorldMap::Campaign() const
{
	AAdvCombatDirector* Owner = Director.Get();
	return Owner ? Owner->GetWorldCampaign(false) : nullptr;
}

const FSimWorldKnowledge* SAdvWorldMap::ShownKnowledge() const
{
	const FSimWorldCampaign* World = Campaign();
	if (!World)
	{
		return nullptr;
	}
	return World->Phase == ESimCampaignPhase::Travelling ? &World->Chunk.KnowledgeBefore : &World->Knowledge;
}

FSimWorldPoint SAdvWorldMap::TokenPosition() const
{
	const FSimWorldCampaign* World = Campaign();
	if (!World)
	{
		return FSimWorldPoint();
	}
	if (World->Phase == ESimCampaignPhase::Travelling)
	{
		return World->TokenAt(ChunkShown);
	}
	if (World->bJourneyPaused && (World->Phase == ESimCampaignPhase::FightPending || World->Phase == ESimCampaignPhase::InFight))
	{
		return World->TokenAt(World->Chunk.Result.Hours);
	}
	return World->PartyPosition();
}

FString SAdvWorldMap::ClockText() const
{
	const FSimWorldCampaign* World = Campaign();
	if (!World)
	{
		return FString();
	}
	int32 Day = World->Clock.Day;
	double Hour = World->Clock.Hour;
	if (World->Phase == ESimCampaignPhase::Travelling)
	{
		Day = World->Chunk.ClockBefore.Day;
		Hour = World->Chunk.ClockBefore.Hour;
		for (int32 Index = 0; Index < EventsShown && Index < World->Chunk.Result.Events.Num(); ++Index)
		{
			Day = World->Chunk.Result.Events[Index].Day;
			Hour = World->Chunk.Result.Events[Index].Hour;
		}
	}
	return FString::Printf(TEXT("Day %d, %02d:%02d"), Day, FMath::FloorToInt(Hour), FMath::FloorToInt((Hour - FMath::FloorToInt(Hour)) * 60.0));
}

void SAdvWorldMap::ClickZone(int32 Zone)
{
	FSimWorldCampaign* World = Campaign();
	if (!World || Zone == INDEX_NONE)
	{
		return;
	}
	if (World->Phase == ESimCampaignPhase::InArea)
	{
		Status = TEXT("Leave the area first (the exit is at the top of its list)");
		bStatusError = true;
		LastRevision = -1;
		return;
	}
	if (World->Phase != ESimCampaignPhase::OnMap)
	{
		return;
	}
	SelectedZone = Zone;
	const FSimTravelPlan Plan = World->PlanTo(Zone);
	PlannedPath = Plan.Path;
	Status = Plan.Path.Num() > 0 ? FString() : Plan.Error;
	bStatusError = Plan.Path.Num() == 0;
}

void SAdvWorldMap::Act(bool bOk, const FString& Message)
{
	Status = Message;
	bStatusError = !bOk;
	LastRevision = -1; // rebuild
}

FReply SAdvWorldMap::Close()
{
	OnClose.ExecuteIfBound();
	return FReply::Handled();
}

FReply SAdvWorldMap::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	const FKey Key = InKeyEvent.GetKey();
	if (IsZoneMode())
	{
		return FReply::Unhandled(); // the zone's keys are the game's (the controller reads them)
	}
	if (Key == EKeys::J || (bJournal && Key == EKeys::Escape))
	{
		ToggleJournal();
		return FReply::Handled();
	}
	if (Key == EKeys::Escape || Key == EKeys::O)
	{
		return Close();
	}
	if (Key == EKeys::SpaceBar)
	{
		bHurry = !bHurry;
		Act(true, bHurry ? TEXT("Travel: fast (Space)") : TEXT("Travel: normal speed (Space)"));
	}
	return FReply::Handled();
}

void SAdvWorldMap::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	FSimWorldCampaign* World = Campaign();
	if (IsZoneMode())
	{
		if (AAdvCombatDirector* Owner = Director.Get())
		{
			Owner->ShowCurrentZone();
		}
	}
	if (World && World->Phase == ESimCampaignPhase::Travelling)
	{
		ChunkShown += InDeltaTime * HoursPerSecond * (bHurry ? 5.0 : 1.0);
		const FSimTravelChunk& Chunk = World->Chunk;
		while (EventsShown < Chunk.EventHours.Num() && Chunk.EventHours[EventsShown] <= ChunkShown)
		{
			++EventsShown;
		}
		if (ChunkShown >= Chunk.Result.Hours)
		{
			ChunkShown = 0.0;
			EventsShown = 0;
			if (AAdvCombatDirector* Owner = Director.Get())
			{
				Owner->WorldCommitTravel();
			}
			SelectedZone = INDEX_NONE;
			PlannedPath.Reset();
			LastRevision = -1;
		}
	}
	const int32 Revision = World ? World->Revision : -1;
	const int32 Phase = World ? static_cast<int32>(World->Phase) : -1;
	if (Revision != LastRevision || Phase != LastPhase || SelectedZone != LastSelected || EventsShown != LastEventsShown)
	{
		RebuildPanel();
	}
}

void SAdvWorldMap::ToggleJournal()
{
	bJournal = !bJournal;
	LastRevision = -1; // rebuild
}

void SAdvWorldMap::RebuildJournal(FSimWorldCampaign& World, AAdvCombatDirector& Owner)
{
	AddText(TEXT("Journal"), AdvWorldUI::TextColor, 16, true);
	AddText(ClockText(), AdvWorldUI::Gold, 11, true);
	// Greybox tabs: one button a page, the open one greyed out.
	TSharedRef<SHorizontalBox> Tabs = SNew(SHorizontalBox);
	for (int32 Index = 0; Index < static_cast<int32>(ESimJournalTab::Count); ++Index)
	{
		const ESimJournalTab Tab = static_cast<ESimJournalTab>(Index);
		Tabs->AddSlot().AutoWidth().Padding(FMargin(0.f, 0.f, 4.f, 0.f))
		[
			SNew(SButton)
			.IsEnabled(Tab != JournalTab)
			.IsFocusable(false)
			.OnClicked_Lambda([this, Tab]() { JournalTab = Tab; LastRevision = -1; return FReply::Handled(); })
			[
				SNew(STextBlock).Font(AdvWorldUI::Font(10, Tab == JournalTab)).Text(AdvWorldUI::Txt(SimJournalView::TabName(Tab)))
			]
		];
	}
	Panel->AddSlot().AutoHeight().Padding(FMargin(0.f, 4.f))[Tabs];

	FSimProfile Profile;
	const bool bProfile = JournalTab == ESimJournalTab::Legacy;
	if (bProfile)
	{
		if (const UAdvProfileSaveGame* ProfileSave = UAdvProfileSaveGame::LoadOrCreate())
		{
			Profile = ProfileSave->GetProfile();
		}
	}
	const TArray<FSimJournalLine> Lines = SimJournalView::Lines(JournalTab, World, Owner.HasParty() ? &Owner.GetParty() : nullptr, bProfile ? &Profile : nullptr,
		Owner.GetSaga());
	for (const FSimJournalLine& Line : Lines)
	{
		switch (Line.Style)
		{
		case ESimJournalStyle::Header: AddText(Line.Text, AdvWorldUI::TextColor, 12, true, Line.Indent); break;
		case ESimJournalStyle::Dim: AddText(Line.Text, AdvWorldUI::Dim, 9, false, Line.Indent); break;
		case ESimJournalStyle::Good: AddText(Line.Text, AdvWorldUI::Good, 10, false, Line.Indent); break;
		case ESimJournalStyle::Bad: AddText(Line.Text, AdvWorldUI::Bad, 10, false, Line.Indent); break;
		case ESimJournalStyle::Gold: AddText(Line.Text, AdvWorldUI::Gold, 10, false, Line.Indent); break;
		default: AddText(Line.Text, AdvWorldUI::TextColor, 10, false, Line.Indent); break;
		}
	}
	if (JournalTab == ESimJournalTab::Quests && World.IsEpiloguePending())
	{
		// The epilogue's choice, also on AdvEpilogue: play on (below the level cap) or close the campaign.
		TWeakObjectPtr<AAdvCombatDirector> WeakOwner(&Owner);
		const auto Choose = [this, WeakOwner](bool bContinue)
		{
			FString Message;
			if (AAdvCombatDirector* Live = WeakOwner.Get())
			{
				Live->ChooseAfterEpilogue(bContinue, Message);
				Live->ShowToast(Message, 5.f);
			}
			LastRevision = -1;
		};
		AddButton(TEXT("Play on"), [Choose]() { Choose(true); }, Owner.CanPlayOnAfterEpilogue(), TEXT("Keep adventuring in this world"));
		AddButton(TEXT("Close the campaign"), [Choose]() { Choose(false); }, true, TEXT("End here; the party is kept in your profile"));
	}
	AddButton(TEXT("Back to the map (J / Esc)"), [this]() { ToggleJournal(); });
}

void SAdvWorldMap::AddText(const FString& Text, const FLinearColor& Color, int32 Size, bool bBold, int32 Indent)
{
	Panel->AddSlot().AutoHeight().Padding(FMargin(14.f * Indent, 2.f, 0.f, 2.f))
	[
		SNew(STextBlock).Font(AdvWorldUI::Font(Size, bBold)).ColorAndOpacity(FSlateColor(Color)).AutoWrapText(true).Text(AdvWorldUI::Txt(Text))
	];
}

void SAdvWorldMap::AddButton(const FString& Label, TFunction<void()> OnClick, bool bEnabled, const FString& ToolTip)
{
	Panel->AddSlot().AutoHeight().Padding(FMargin(0.f, 2.f))
	[
		SNew(SButton)
		.IsEnabled(bEnabled)
		.IsFocusable(false) // the keys stay with the map, or with the zone under it
		.ToolTipText(AdvWorldUI::Txt(ToolTip))
		.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
		[
			SNew(STextBlock).Font(AdvWorldUI::Font(10)).AutoWrapText(true).Text(AdvWorldUI::Txt(Label))
		]
	];
}

void SAdvWorldMap::RebuildPanel()
{
	FSimWorldCampaign* World = Campaign();
	LastRevision = World ? World->Revision : -1;
	LastPhase = World ? static_cast<int32>(World->Phase) : -1;
	LastSelected = SelectedZone;
	LastEventsShown = EventsShown;
	if (!Panel.IsValid())
	{
		return;
	}
	Panel->ClearChildren();
	AAdvCombatDirector* Owner = Director.Get();
	if (bJournal && World && Owner)
	{
		RebuildJournal(*World, *Owner);
		return;
	}
	AddText(TEXT("World map"), AdvWorldUI::TextColor, 16, true);
	if (!World || !Owner)
	{
		AddText(TEXT("No world loaded: a SimData world file (world, areas, npcs, interactions, dialogue) failed (see the output log)."), AdvWorldUI::Bad);
		AddButton(TEXT("Close (O)"), [this]() { Close(); });
		return;
	}
	const FSimWorldZone& Here = World->World.Zones[World->Zone];
	AddText(FString::Printf(TEXT("%s    world %lld"), *ClockText(), Owner->WorldSeed), AdvWorldUI::Gold, 11, true);
	if (!Status.IsEmpty())
	{
		AddText(Status, bStatusError ? AdvWorldUI::Bad : AdvWorldUI::Good);
	}
	for (const FString& Line : Owner->PartyReport())
	{
		AddText(Line, AdvWorldUI::Dim, 9);
	}
	AddButton(TEXT("Journal (J): quests, threats, history, the party"), [this]() { ToggleJournal(); });

	switch (World->Phase)
	{
	case ESimCampaignPhase::InArea:
	{
		const FSimArea* Area = World->CurrentArea();
		const FSimZoneState* State = World->CurrentZoneState();
		if (!Area || !State)
		{
			break;
		}
		AddText(FString::Printf(TEXT("%s (%s, %s, danger %d, level %d)"), *Area->Name, *Area->Kind.ToString(), SimWorldEnums::ToString(Here.Size), Here.Danger,
			Area->Level), AdvWorldUI::TextColor, 13, true);
		const FSimAreaLocation& At = Area->Locations[World->Location];
		AddText(FString::Printf(TEXT("You are at %s [%s]. Silver: %d"), *At.Name, SimAreaEnums::ToString(At.Role), World->Coin), AdvWorldUI::TextColor, 11);
		const bool bZone = IsZoneMode();
		if (bZone)
		{
			AddText(TEXT("Click the ground to walk, a person to walk up and talk, stairs or a ladder to take them. WASD, Q E and the wheel move the camera. V: roofs off. Space: stop. O: close."),
				AdvWorldUI::Dim, 9);
			const int32 Floor = World->PartyCell.Z;
			if (Floor != 0 && Floor != FIntVector::NoneValue.Z)
			{
				AddText(FString::Printf(TEXT("%s (level %+d)"), Floor > 0 ? TEXT("Upstairs") : TEXT("Below ground"), Floor), AdvWorldUI::TextColor, 11);
			}
			// Standing on a way out: take it.
			const FSimZoneLayout* Layout = World->CurrentLayout();
			const int32 EntryIndex = Layout ? Layout->EntryAt(World->PartyCell) : INDEX_NONE;
			if (EntryIndex != INDEX_NONE)
			{
				const FSimZoneEntry& Way = Layout->Entries[EntryIndex];
				if (!Way.bHidden || World->Knowledge.IsKnown(Way.To))
				{
					AddButton(FString::Printf(TEXT("%s %s"), Way.bTransition ? TEXT("Go through") : TEXT("Leave by"), *World->DescribeWay(Way)), [this, EntryIndex]()
					{
						FString Message;
						AAdvCombatDirector* D = Director.Get();
						const bool bOk = D && D->WorldLeaveBy(EntryIndex, Message);
						Act(bOk, Message);
					});
				}
			}
		}
		const TArray<int32> NpcsAtHere = World->NpcsHere();
		if (NpcsAtHere.Num() == 0)
		{
			// No NPC specs loaded: the area's plain names.
			for (const FSimAreaNpc& Npc : At.Npcs)
			{
				AddText(FString::Printf(TEXT("  %s the %s (%s)"), *Npc.Name, *Npc.Role, *Npc.Disposition.ToString()), AdvWorldUI::Dim);
			}
		}
		SelectedNpc = NpcsAtHere.Contains(SelectedNpc) ? SelectedNpc : INDEX_NONE;
		// Walked up to someone to talk: their card opens.
		SelectedNpc = SelectedNpc == INDEX_NONE && NpcsAtHere.Contains(World->TalkNpc) ? World->TalkNpc : SelectedNpc;
		const FSimNpcRules& NpcRules = World->NpcRules;
		for (const int32 NpcIndex : NpcsAtHere)
		{
			const FSimNpc& Npc = World->Npcs[NpcIndex];
			const FString Label = FString::Printf(TEXT("%s %s the %s (%s)"), NpcIndex == SelectedNpc ? TEXT(">") : TEXT(" "), *Npc.Name, *Npc.Role,
				*NpcRules.BandFor(Npc.Attitude).ToString());
			AddButton(Label, [this, NpcIndex]()
			{
				FSimWorldCampaign* W = Campaign();
				if (!W)
				{
					return;
				}
				if (SelectedNpc == NpcIndex)
				{
					W->EndTalk();
					SelectedNpc = INDEX_NONE;
					Act(true, FString());
					return;
				}
				SelectedNpc = NpcIndex;
				FString Message;
				const bool bOk = W->Talk(NpcIndex, Message);
				Act(bOk, Message);
			}, true, TEXT("Talk to them, or close their card"));
		}
		if (World->Npcs.IsValidIndex(SelectedNpc))
		{
			const FSimNpc& Npc = World->Npcs[SelectedNpc];
			const FString Traits = Npc.bPersonalityKnown ? FString::Printf(TEXT(". %s"), *SimNpc::DescribePersonality(NpcRules, Npc))
				: FString(TEXT(". Read them to learn more"));
			AddText(FString::Printf(TEXT("%s: %s, %s (attitude %d)%s"), *Npc.Name, *Npc.Role, *NpcRules.BandFor(Npc.Attitude).ToString(), Npc.Attitude,
				*Traits), AdvWorldUI::TextColor, 10, true);
			const FSimDialogueNode* Node = World->TalkNpc == SelectedNpc ? World->TalkNodeDef() : nullptr;
			if (Node)
			{
				AddText(FString::Printf(TEXT("\"%s\""), *Node->Line), AdvWorldUI::Gold);
				for (const int32 OptionIndex : World->TalkOptions())
				{
					const FSimDialogueOption& Option = Node->Options[OptionIndex];
					FString Label = Option.Text;
					if (Option.Check.IsSet())
					{
						Label += FString::Printf(TEXT("  (DC %d)"), SimNpc::CheckDC(NpcRules, Npc, Option.Check, true));
					}
					Label += Option.Cost > 0 ? FString::Printf(TEXT("  (%d silver)"), Option.Cost) : FString();
					AddButton(Label, [this, OptionIndex]()
					{
						FString Message;
						AAdvCombatDirector* D = Director.Get();
						const bool bOk = D && D->WorldChooseOption(OptionIndex, Message);
						Act(bOk, Message);
					}, Option.Cost <= World->Coin);
				}
			}
			AddText(TEXT("Do:"), AdvWorldUI::TextColor, 10, true);
			for (const FSimNpcVerbDef& Verb : NpcRules.Verbs)
			{
				if (!Verb.Service.IsNone() && !Npc.Services.Contains(Verb.Service))
				{
					continue; // only the services they offer
				}
				const FString Blocked = World->VerbBlocked(SelectedNpc, Verb.Id);
				FString Label = Verb.Name;
				if (Verb.Check.IsSet())
				{
					FString Skills;
					for (const FName Skill : Verb.Check.Skills)
					{
						Skills += (Skills.IsEmpty() ? TEXT("") : TEXT(" or ")) + Skill.ToString();
					}
					Label += FString::Printf(TEXT("  (%s, DC %d)"), *Skills, World->VerbDC(SelectedNpc, Verb.Id));
				}
				const int32 Cost = SimNpc::VerbCost(Npc, Verb);
				Label += Cost > 0 ? FString::Printf(TEXT("  (%d silver)"), Cost) : FString();
				Label += Blocked.IsEmpty() ? FString() : FString::Printf(TEXT("  [%s]"), *Blocked);
				const int32 NpcIndex = SelectedNpc;
				const FName VerbId = Verb.Id;
				AddButton(Label, [this, NpcIndex, VerbId]()
				{
					FString Message;
					AAdvCombatDirector* D = Director.Get();
					const bool bOk = D && D->WorldInteract(NpcIndex, VerbId, Message);
					Act(bOk, Message);
				}, Blocked.IsEmpty());
			}
		}
		const FSimLocationState& AtState = State->Locations[World->Location];
		if (!At.Event.IsNone() && !AtState.bEventDone)
		{
			FString Skills;
			for (const FName Skill : At.EventCheck.Skills)
			{
				Skills += (Skills.IsEmpty() ? TEXT("") : TEXT(" or ")) + Skill.ToString();
			}
			AddText(At.EventText, AdvWorldUI::Gold);
			AddButton(FString::Printf(TEXT("Take it on (%s, DC %d)"), *Skills, At.EventCheck.DC), [this]()
			{
				FString Message;
				AAdvCombatDirector* D = Director.Get();
				const bool bOk = D && D->WorldTakeOnEvent(Message);
				Act(bOk, Message);
			}, true, TEXT("A party check: the best-suited hero rolls, a trained friend helps, utility cards can be played. A failure may start a fight."));
		}
		if (At.Role == ESimLocationRole::Site)
		{
			if (State->bDungeonDone)
			{
				AddText(TEXT("The dungeon is cleared."), AdvWorldUI::Good);
			}
			else
			{
				const FString Progress = State->bDungeonBuilt ? FString::Printf(TEXT(" (fight %d of %d)"), State->DungeonCleared + 1, State->DungeonFights.Num()) : FString();
				AddButton(TEXT("Enter the dungeon") + Progress, [this]()
				{
					FString Message;
					AAdvCombatDirector* D = Director.Get();
					const bool bOk = D && D->WorldEnterDungeon(Message);
					Act(bOk, Message);
				}, true, TEXT("The greybox plays a dungeon as its run of fights, deepest last, the boss at the end. Rest between fights if you can."));
			}
		}
		for (const FSimAreaSecret& Secret : At.Secrets)
		{
			if (World->Knowledge.IsKnown(Secret.Zone))
			{
				AddText(FString::Printf(TEXT("A hidden way %s, to %s (on your map)"), *Secret.Text, *World->World.Zones[Secret.Zone].Name), AdvWorldUI::Gold);
			}
		}

		const bool bSearching = World->bSearchMode;
		AddButton(bSearching ? TEXT("Search mode: on (stop searching)") : TEXT("Search mode: off (start searching)"), [this, bSearching]()
		{
			FString Message;
			FSimWorldCampaign* W = Campaign();
			const bool bOk = W && W->SetSearchMode(!bSearching, Message);
			Act(bOk, Message);
		}, true, TEXT("Every place gets a free perception roll on your first visit. Search mode walks at half pace (an hour between places, not half an hour), and each place you walk into, or stand at when you turn it on, gets one more roll with advantage."));

		AddText(bZone ? (bSearching ? TEXT("Walk to (searching, at half pace):") : TEXT("Walk to:"))
			: (bSearching ? TEXT("Go to (searching, an hour each):") : TEXT("Go to:")), AdvWorldUI::TextColor, 11, true);
		for (const FSimAreaLocation& Location : Area->Locations)
		{
			if (Location.Index == World->Location)
			{
				continue;
			}
			const FSimLocationState& LocationState = State->Locations[Location.Index];
			FString Label = FString::Printf(TEXT("%s [%s]"), *Location.Name, SimAreaEnums::ToString(Location.Role));
			Label += !LocationState.bVisited ? TEXT("  (new)") : TEXT("");
			Label += LocationState.bVisited && !Location.Event.IsNone() && !LocationState.bEventDone ? TEXT("  (something's happening)") : TEXT("");
			Label += Location.Role == ESimLocationRole::Site && !State->bDungeonDone ? TEXT("  (dungeon)") : TEXT("");
			Label += LocationState.bActiveSearched ? TEXT("  (searched)") : TEXT("");
			for (const FSimAreaSecret& Secret : Location.Secrets)
			{
				Label += World->Knowledge.IsKnown(Secret.Zone) ? TEXT("  (hidden way)") : TEXT("");
			}
			const int32 Index = Location.Index;
			AddButton(Label, [this, Index]()
			{
				FString Message;
				AAdvCombatDirector* D = Director.Get();
				const bool bOk = D && D->WorldGoTo(Index, Message);
				Act(bOk, Message);
			});
		}
		AddText(TEXT("Rest and leave:"), AdvWorldUI::TextColor, 11, true);
		AddButton(TEXT("Short rest"), [this]()
		{
			FString Message;
			AAdvCombatDirector* D = Director.Get();
			const bool bOk = D && D->ShortRest(Message);
			Act(bOk, Message);
		});
		AddButton(World->IsSafeRest() ? TEXT("Long rest (safe here)") : TEXT("Long rest (in the open: you may be attacked)"), [this]()
		{
			FString Message;
			AAdvCombatDirector* D = Director.Get();
			const bool bOk = D && D->WorldLongRest(Message);
			Act(bOk, Message);
		}, true, TEXT("Until morning: HP and cards back, a new day. Inns, fire pits and temples are safe."));
		AddButton(FString::Printf(TEXT("Leave by %s, out to the map"), *Area->Locations[0].Name), [this]()
		{
			FString Message;
			FSimWorldCampaign* W = Campaign();
			const bool bOk = W && W->LeaveArea(Message);
			Act(bOk, Message);
		});
		break;
	}
	case ESimCampaignPhase::OnMap:
	{
		AddText(FString::Printf(TEXT("Outside %s. Click a zone on the map to plan a trip."), *Here.Name), AdvWorldUI::TextColor, 11);
		if (World->World.Zones.IsValidIndex(SelectedZone) && PlannedPath.Num() > 1)
		{
			double Hours = 0.0;
			FString Legs;
			for (int32 Step = 0; Step + 1 < PlannedPath.Num(); ++Step)
			{
				const FSimWorldRoute& Route = World->World.Routes[World->World.FindRoute(PlannedPath[Step], PlannedPath[Step + 1])];
				Hours += Route.Hours;
				Legs += FString::Printf(TEXT("\n  %s %.1fh to %s"), SimWorldEnums::ToString(Route.Kind), Route.Hours, *World->World.Zones[PlannedPath[Step + 1]].Name);
			}
			AddText(FString::Printf(TEXT("To %s: %.1f hours on the road (about %d day%s of travel)%s"), *World->World.Zones[SelectedZone].Name, Hours,
				FMath::Max(1, FMath::CeilToInt(Hours / World->Rules.HoursPerDay)), Hours > World->Rules.HoursPerDay ? TEXT("s") : TEXT(""), *Legs), AdvWorldUI::Gold);
			const int32 Destination = SelectedZone;
			AddButton(TEXT("Set out"), [this, Destination]()
			{
				FString Message;
				FSimWorldCampaign* W = Campaign();
				const bool bOk = W && W->SetOut(Destination, Message);
				ChunkShown = 0.0;
				EventsShown = 0;
				Act(bOk, Message);
			});
		}
		AddButton(FString::Printf(TEXT("Back into %s"), *Here.Name), [this]()
		{
			FString Message;
			FSimWorldCampaign* W = Campaign();
			const bool bOk = W && W->ReturnToArea(Message);
			SelectedZone = INDEX_NONE;
			PlannedPath.Reset();
			Act(bOk, Message);
		});
		AddButton(TEXT("Long rest here (in the open: you may be attacked)"), [this]()
		{
			FString Message;
			AAdvCombatDirector* D = Director.Get();
			const bool bOk = D && D->WorldLongRest(Message);
			Act(bOk, Message);
		});
		break;
	}
	case ESimCampaignPhase::Travelling:
	{
		const TArray<int32>& Path = World->Chunk.StartPlan.Path;
		AddText(FString::Printf(TEXT("On the road to %s... (Space: %s)"), Path.Num() > 0 ? *World->World.Zones[Path.Last()].Name : TEXT("?"),
			bHurry ? TEXT("normal speed") : TEXT("hurry")), AdvWorldUI::TextColor, 11);
		for (int32 Index = 0; Index < EventsShown && Index < World->Chunk.Result.Events.Num(); ++Index)
		{
			const FSimTravelEvent& Event = World->Chunk.Result.Events[Index];
			FString Text;
			switch (Event.Kind)
			{
			case ESimTravelEventKind::Camp: Text = TEXT("Night falls: you make camp"); break;
			case ESimTravelEventKind::Friendly:
				Text = FString::Printf(TEXT("You meet %s%s"), *Event.Text,
					Event.RevealedZone != INDEX_NONE ? *FString::Printf(TEXT(", who tell of %s"), *World->World.Zones[Event.RevealedZone].Name) : TEXT(""));
				break;
			case ESimTravelEventKind::Hostile: Text = FString::Printf(TEXT("Attacked! %s"), *Event.Scenario.ToString()); break;
			case ESimTravelEventKind::CampAmbush: Text = FString::Printf(TEXT("Ambushed in camp! %s"), *Event.Scenario.ToString()); break;
			case ESimTravelEventKind::Arrive: Text = FString::Printf(TEXT("You reach %s"), *World->World.Zones[Event.From].Name); break;
			default: Text = TEXT("You set out"); break;
			}
			AddText(FString::Printf(TEXT("Day %d %02d:00  %s"), Event.Day, FMath::FloorToInt(Event.Hour), *Text), AdvWorldUI::Dim);
		}
		break;
	}
	case ESimCampaignPhase::FightPending:
		AddText(FString::Printf(TEXT("%s: %s"), *World->PendingText, *World->PendingFight.ToString()), AdvWorldUI::Bad, 13, true);
		AddButton(TEXT("Fight! (the map closes)"), [this]()
		{
			AAdvCombatDirector* D = Director.Get();
			if (D && D->StartWorldFight())
			{
				Close();
			}
			else
			{
				Act(false, TEXT("The fight failed to start; see the output log"));
			}
		});
		AddButton(TEXT("Skip the fight (debug: counts as a win)"), [this]()
		{
			FSimWorldCampaign* W = Campaign();
			if (W)
			{
				W->SkipPendingFight();
			}
			Act(true, TEXT("Fight skipped"));
		});
		break;
	case ESimCampaignPhase::InFight:
		AddText(TEXT("A fight is under way: close the map (O) to play it. The map picks up when it ends."), AdvWorldUI::Gold, 11);
		break;
	case ESimCampaignPhase::Over:
		AddText(TEXT("The party is gone. AdvReset (fresh heroes) then AdvWorldNew <seed> starts again."), AdvWorldUI::Bad, 12, true);
		break;
	default:
		break;
	}

	// Saving (narrative foundations step 1): the player's slot, and the autosave written at every long rest.
	{
		FString Why;
		const bool bCanSave = World->CanSave(Why);
		AddText(TEXT("Save and load:"), AdvWorldUI::TextColor, 11, true);
		AddButton(TEXT("Save"), [this]()
		{
			FString Message;
			AAdvCombatDirector* D = Director.Get();
			const bool bOk = D && D->SaveWorldCampaign(UAdvCampaignSaveGame::ManualSlot, Message);
			Act(bOk, Message);
		}, bCanSave, bCanSave ? FString(TEXT("Saves the campaign and the party; Load puts you back here")) : Why);
		const auto AddLoad = [this](const TCHAR* Slot, const TCHAR* Label)
		{
			const UAdvCampaignSaveGame* Saved = UAdvCampaignSaveGame::Exists(Slot) ? UAdvCampaignSaveGame::Load(Slot) : nullptr;
			const FString Summary = Saved ? FString::Printf(TEXT("%s (%s)"), *Saved->Summary, *Saved->SavedAt.ToString(TEXT("%Y-%m-%d %H:%M"))) : FString(TEXT("nothing saved yet"));
			const FString Slotname = Slot;
			AddButton(FString::Printf(TEXT("%s: %s"), Label, *Summary), [this, Slotname]()
			{
				FString Message;
				AAdvCombatDirector* D = Director.Get();
				const bool bOk = D && D->LoadWorldCampaign(Slotname, Message);
				Act(bOk, Message);
			}, Saved != nullptr, TEXT("Throws away the campaign in play and loads this one"));
		};
		AddLoad(UAdvCampaignSaveGame::ManualSlot, TEXT("Load"));
		AddLoad(UAdvCampaignSaveGame::AutoSlot, TEXT("Load autosave"));
	}

	AddText(TEXT("Log"), AdvWorldUI::TextColor, 11, true);
	int32 Shown = 0;
	for (int32 Index = World->Log.Num() - 1; Index >= 0 && Shown < 14; --Index)
	{
		const FSimWorldLogEntry& Entry = World->Log[Index];
		if (Entry.bHidden)
		{
			continue; // what the party missed: for the AI DM, not the player
		}
		++Shown;
		AddText(FString::Printf(TEXT("Day %d %02d:%02d  %s"), Entry.Day, FMath::FloorToInt(Entry.Hour),
			FMath::FloorToInt((Entry.Hour - FMath::FloorToInt(Entry.Hour)) * 60.0), *Entry.Text), AdvWorldUI::Dim, 9);
	}
	AddButton(TEXT("Close (O / Esc)"), [this]() { Close(); });
}
