// Adventuring - greybox world map (world map step 3).

#pragma once

#include "CoreMinimal.h"
#include "Brushes/SlateColorBrush.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "SimJournalView.h"
#include "SimWorld.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SCompoundWidget.h"

class AAdvCombatDirector;
class SAdvWorldMap;
class SVerticalBox;
struct FSimWorldCampaign;

/**
 * The map itself: parchment, the routes the party knows (roads solid, trails dashed, wild crossings dotted, hidden ways
 * red), the zones it has seen or visited, the party's token crawling along its route, and the planned trip in gold.
 * Click a zone to plan a trip to it; hover for its name, kind and danger.
 */
class SAdvWorldMapCanvas : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAdvWorldMapCanvas) {}
		SLATE_ARGUMENT(SAdvWorldMap*, Owner)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect,
		FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual FReply OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual void OnMouseLeave(const FPointerEvent& MouseEvent) override;

private:
	/** Map units to the widget's local space, the whole map fitted in and centered. */
	FVector2D ToLocal(const FVector2D& LocalSize, const FSimWorldPoint& Point) const;
	int32 ZoneAt(const FVector2D& LocalSize, const FVector2D& Local) const;

	SAdvWorldMap* Owner = nullptr;
	int32 HoverZone = INDEX_NONE;
	FVector2D HoverLocal = FVector2D::ZeroVector;

	FSlateColorBrush ParchmentBrush = FSlateColorBrush(FLinearColor(0.86f, 0.80f, 0.66f, 1.f));
	FSlateColorBrush TipBrush = FSlateColorBrush(FLinearColor(0.08f, 0.07f, 0.06f, 0.92f));
	/** Round brushes by radius in pixels (index = radius): a box of twice the radius drawn with one is a circle. */
	TArray<FSlateRoundedBoxBrush> CircleBrushes;
};

/**
 * The world map screen (O): the map on the left; on the right the day and hour, the party, and what the party can do
 * where it stands: in an area its locations, events, searching, the dungeon and rests; out on the map the trip to the
 * zone you clicked; on the road the events as the token reaches them; a fight waiting to be played.
 */
class SAdvWorldMap : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SAdvWorldMap) {}
		SLATE_ARGUMENT(TWeakObjectPtr<AAdvCombatDirector>, Director)
		SLATE_EVENT(FSimpleDelegate, OnClose)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;
	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;

	// ---- Read by the canvas ----
	FSimWorldCampaign* Campaign() const;
	/** What the map shows: while a chunk of travel plays, what the party knew when it set out. */
	const FSimWorldKnowledge* ShownKnowledge() const;
	/** The party token's place on the map. */
	FSimWorldPoint TokenPosition() const;
	int32 GetSelectedZone() const { return SelectedZone; }
	const TArray<int32>& GetPlannedPath() const { return PlannedPath; }
	/** A click on the map. */
	void ClickZone(int32 Zone);
	/**
	 * In a walkable zone: the map steps aside (no parchment, clicks pass through to the 3D zone) and only the panel stays,
	 * with the people within reach and what you can do.
	 */
	bool IsZoneMode() const;

	/** Hours of travel the map plays per second (AdvWorldSpeed). */
	static float HoursPerSecond;

private:
	void RebuildPanel();
	/** The journal in place of the actions (J): quests, threats, history, the party and the profile's legacy, a page at a time. */
	void RebuildJournal(FSimWorldCampaign& World, AAdvCombatDirector& Owner);
	void ToggleJournal();
	void AddText(const FString& Text, const FLinearColor& Color, int32 Size = 10, bool bBold = false, int32 Indent = 0);
	void AddButton(const FString& Label, TFunction<void()> OnClick, bool bEnabled = true, const FString& ToolTip = FString());
	void Act(bool bOk, const FString& Message);
	FString ClockText() const;
	FReply Close();

	TWeakObjectPtr<AAdvCombatDirector> Director;
	FSimpleDelegate OnClose;
	TSharedPtr<SVerticalBox> Panel;

	int32 SelectedZone = INDEX_NONE;
	TArray<int32> PlannedPath;
	/** The NPC whose card is open in the area panel (index into the campaign's Npcs). */
	int32 SelectedNpc = INDEX_NONE;
	FString Status;
	bool bStatusError = false;
	/** The journal is open in the panel, at this page. */
	bool bJournal = false;
	ESimJournalTab JournalTab = ESimJournalTab::Quests;

	/** Hours of the current travel chunk shown so far, and how many of its events the token has passed. */
	double ChunkShown = 0.0;
	int32 EventsShown = 0;
	bool bHurry = false;

	int32 LastRevision = -1;
	int32 LastPhase = -1;
	int32 LastSelected = -2;
	int32 LastEventsShown = -1;

	FSlateColorBrush BackgroundBrush = FSlateColorBrush(FLinearColor(0.015f, 0.017f, 0.022f, 0.97f));
	FSlateColorBrush ClearBrush = FSlateColorBrush(FLinearColor(0.f, 0.f, 0.f, 0.f));
	FSlateColorBrush PanelBrush = FSlateColorBrush(FLinearColor(0.05f, 0.055f, 0.07f, 1.f));
};
