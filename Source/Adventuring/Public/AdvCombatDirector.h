// Adventuring - greybox combat presentation.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SimCampaign.h"
#include "SimCombat.h"
#include "SimContent.h"
#include "SimController.h"
#include "SimGeo.h"
#include "SimSave.h"
#include "SimSite.h"
#include "SimState.h"
#include "SimWorldCampaign.h"
#include "AdvCombatDirector.generated.h"

class AAdvUnitActor;
class AAdvZoneView;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UStaticMesh;

/** A short-lived number or word floating over a unit ("-7", "Miss", "Parry"). Drawn by the HUD. */
struct FAdvFloatingText
{
	FVector World = FVector::ZeroVector;
	FString Text;
	FLinearColor Color = FLinearColor::White;
	float Age = 0.f;
};

/** A Traced event kept on screen (collision combat): a shot, pellet, lob, swing, blast, shrapnel or chain jump. */
struct FAdvTraceMark
{
	FSimEvent Event;
	/** The team that made it (colours the line). */
	ESimTeam Team = ESimTeam::Party;
	/** Whether what it struck stands on the same side (friendly fire shows in yellow). */
	bool bFriendly = false;
	float Age = 0.f;
};

/** How traces are shown (console AdvTraces 0|1|2). */
enum class EAdvTraceMode : uint8
{
	Off,
	/** Each trace fades out after AAdvCombatDirector::TraceSeconds. */
	Fade,
	/** Traces stay until AdvTracesClear or the next fight. */
	Hold
};

/** A circle drawn on the board: a reach (around a unit) or an area (around an aim point), in metres. */
struct FAdvBoardRing
{
	FSimPos Centre;
	double Radius = 0.0;

	bool operator==(const FAdvBoardRing& Other) const { return Centre == Other.Centre && FMath::IsNearlyEqual(Radius, Other.Radius, 1.0e-4); }
};

/** A disc on the board: a unit's footprint (targets, the hover spot), in metres. */
struct FAdvBoardDisc
{
	FSimPos Centre;
	double Radius = 0.0;

	bool operator==(const FAdvBoardDisc& Other) const { return Centre == Other.Centre && FMath::IsNearlyEqual(Radius, Other.Radius, 1.0e-4); }
};

/**
 * What the player controller wants drawn on the board this frame (gridless, Sam 2026-12-01). Each layer is rebuilt
 * only when its part changes.
 */
struct FAdvBoardMarks
{
	/** Centres of the 0.5 m cells the commanded unit can walk to and stop in. */
	TArray<FSimPos> MoveCells;
	/** The previewed walk: the start, then each waypoint. */
	TArray<FSimPos> Path;
	/** Valid targets, or the units an aimed card would hit. */
	TArray<FAdvBoardDisc> Targets;
	/** Where the cursor is: the spot a walk ends on, or the aim point. */
	TArray<FAdvBoardDisc> Hover;
	/** Attack and card reach around the commanded unit. */
	TArray<FAdvBoardRing> Reach;
	/** Area templates: what an aimed card would cover. */
	TArray<FAdvBoardRing> Areas;
};

/**
 * Owns one fight: the sim state, the content, and every actor that shows it.
 *
 * The sim is the authority. Commands go in through SubmitPlayerCommand (or the
 * built-in AI for enemies), events come out, and this actor turns events into
 * movement, floating text and log lines. Nothing here changes rules state
 * except through SimCombat.
 */
UCLASS()
class ADVENTURING_API AAdvCombatDirector : public AActor
{
	GENERATED_BODY()

public:
	AAdvCombatDirector();

	/** The director in this world, if any. */
	static AAdvCombatDirector* Find(const UWorld* World);

	/** Loads SimData and (re)starts a fight. False if content or the scenario fails to load (see GetErrors). */
	bool StartFight(FName ScenarioId, int64 Seed);
	/** Same scenario again, with the next seed if bNewSeed. */
	void Restart(bool bNewSeed);

	bool IsReady() const { return bReady; }
	const TArray<FString>& GetErrors() const { return Errors; }
	const FSimState& GetState() const { return State; }
	const FSimContent& GetContent() const { return Content; }
	FName GetScenarioId() const { return ScenarioId; }
	int64 GetSeed() const { return Seed; }

	// ---- Turn control ----

	/** The active party unit the local player commands, or INDEX_NONE when it isn't the player's turn. */
	int32 GetControlledUnitId() const;
	/** Grouped party turns: switch between the party members acting now. */
	void CycleControlledUnit();
	/** The player can issue a command right now. */
	bool IsPlayerTurn() const;
	/** Something is still animating; AI steps wait for it. */
	bool IsBusy() const;

	bool IsAutoParty() const { return bAutoParty; }
	void SetAutoParty(bool bEnabled) { bAutoParty = bEnabled; }

	/**
	 * Control mode: the player commands every hero (default), or only one, the hero, while the AI plays its
	 * companions and answers their reactions. Autopilot (P) still hands everyone to the AI.
	 */
	bool IsSoloHero() const { return bSoloHero; }
	void SetSoloHero(bool bEnabled);
	/** The hero the player commands in solo mode (INDEX_NONE if the whole party is down). */
	int32 GetHeroUnitId() const { return HeroUnitId; }
	/** Solo mode: make the next living party member the hero. */
	void CycleHero();
	/** The player, not the AI, decides for this unit right now. */
	bool IsPlayerUnit(const FSimUnit& Unit) const;

	/** A player command. False with OutError if the rules reject it. May open a reaction decision. */
	bool SubmitPlayerCommand(const FSimCommand& Command, FString& OutError);

	/** A reaction window for one of the player's units is waiting for an answer. */
	bool HasPendingDecision() const { return bHasPendingDecision; }
	const FSimDecision& GetPendingDecision() const { return PendingDecision; }
	/** Option index, or INDEX_NONE to pass. */
	void AnswerDecision(int32 OptionIndex);

	// ---- Board and world ----

	/**
	 * World position on the board's surface of a sim point (metres). TileSize Unreal units are 1.5 m (one character of
	 * a map), and the board is centred on the actor.
	 */
	FVector SimToWorld(const FSimPos& Point) const;
	/** The sim point under a world position (any height). False if off the board. */
	bool WorldToSim(const FVector& World, FSimPos& OutPoint) const;
	/** Unreal units per sim metre. */
	float GetUnitsPerMetre() const { return TileSize / float(SimGeo::TileSize); }
	/** The board's base surface (flat ground). */
	float GetGridTopZ() const;
	/** World Z of the ground under a sim point. */
	float GetGroundZ(const FSimPos& Point) const { return float(SimToWorld(Point).Z); }
	FVector GetGridCenter() const;

	/** The player controller sets these every frame. Each layer is rebuilt only when its part changes. */
	void SetMarks(const FAdvBoardMarks& Marks);

	// ---- For the HUD and camera ----

	const TArray<FString>& GetLog() const { return Log; }
	const TArray<FAdvFloatingText>& GetFloatingTexts() const { return FloatingTexts; }
	const FString& GetToast() const { return Toast; }
	float GetToastTimeLeft() const { return ToastTimeLeft; }
	void ShowToast(const FString& Text, float Seconds = 2.5f);

	/** Collision traces: off, fading (the default) or held on screen. */
	void SetTraceMode(EAdvTraceMode Mode);
	EAdvTraceMode GetTraceMode() const { return TraceMode; }
	void ClearTraces() { TraceMarks.Reset(); }
	/** Seconds a trace stays up in Fade mode (it thins over the last half). */
	UPROPERTY(EditAnywhere, Category = "Combat")
	float TraceSeconds = 2.5f;

	// ---- Attrition between fights (Sam, 2026-11-29: "stop resetting after each round ... see what attrition feels like") ----

	/** Whether a party is being carried from fight to fight. */
	bool HasParty() const { return bHasParty; }
	const FSimPartyState& GetParty() const { return Party; }
	/** Forgets the carried party: the next fight starts with fresh heroes (AdvReset). */
	void NewParty();
	/** A short rest for the carried party (1d4 exhausted cards back, some HP). False with a reason once the day's rests are used. */
	bool ShortRest(FString& OutMessage);
	/** A long rest: full HP with supplies, one injury healed, every exhausted card back, a new day (Sorcerers draft a new deck). */
	void LongRest(FString& OutMessage);
	/** Multi-line party report for the log (AdvParty). */
	TArray<FString> PartyReport() const;
	/** The post-fight recovery phase of the last fight: prayers, downed heroes getting up, deaths, cards exhausted. */
	const TArray<FString>& GetRecoveryLines() const { return RecoveryLines; }

	// ---- Control modes ----

	/** 0: you command every hero, 1: you play one hero and the AI its companions, 2: the AI plays the whole party. */
	int32 GetControlMode() const { return bAutoParty ? 2 : (bSoloHero ? 1 : 0); }
	void SetControlMode(int32 Mode);
	FString ControlModeText() const;
	// ---- World map (world map step 3, Sam 2026-11-29: a graph of zones, timed travel, areas explored on foot) ----

	/** The world campaign, started from WorldSeed the first time it's asked for. Null if SimData's world files fail to load. */
	FSimWorldCampaign* GetWorldCampaign(bool bStartIfNone = true);
	/**
	 * A new world from a seed (AdvWorldNew). The carried party goes along. Its story is generated from the same seed
	 * (SimSaga: a story shape, threats, side situations and a personal hook per hero), unless the hand-written Missing
	 * Folk story was chosen (AdvMissingFolk).
	 */
	bool StartWorldCampaign(int64 InWorldSeed);
	/** Starts a world campaign with a generated story (AdvSaga) or the hand-written Missing Folk one (AdvMissingFolk); seed 0: a fresh one. */
	bool StartStoryCampaign(bool bGenerated, int64 InSeed);
	/** The generated story's summary: shape, tone, threats, side situations, personal hooks (one line each). Empty for a hand-written story. */
	TArray<FString> SagaSummary() const;
	/**
	 * Debug (AdvPartyLevel): the world party at another level (max HP and resources rebuilt for it; personalities,
	 * backgrounds, injuries and cards kept); zones' danger follows it (world.json dangerByPartyLevel).
	 */
	bool SetWorldPartyLevel(int32 Level, FString& OutMessage);
	/** Each zone on the party's map: its danger (distance and warning signs, then with campaign progress) and fight level. */
	TArray<FString> DangerSummary() const;
	bool HasGeneratedStory() const { return bHasWorld && bHasSaga; }
	/** The generated story's bible (premise, vow; the journal shows them), or null for a hand-written story. */
	const FSimSagaBible* GetSaga() const { return HasGeneratedStory() ? &Saga : nullptr; }
	/** After the epilogue: whether the party may play on (below the level cap) or can only close the campaign. */
	bool CanPlayOnAfterEpilogue() const { return bHasWorld && WorldCampaign.CanContinueAfterEpilogue(PartyLevel); }
	bool HasWorldCampaign() const { return bHasWorld; }
	/** Plays the campaign's pending fight on the board (the map closes first). */
	bool StartWorldFight();
	/** The fight on the board came from the world map: R and the HUD go back to the map. */
	bool IsWorldFight() const { return bWorldFight; }
	/** World actions that use the party (checks with utility cards, rests, the end of a travel chunk). */
	bool WorldTakeOnEvent(FString& OutMessage);
	/** Pick a dialogue option in the talk under way (checks use the party's sheets and utility cards). */
	bool WorldChooseOption(int32 Option, FString& OutMessage);
	/** Use an interaction verb on an NPC at the party's place. */
	bool WorldInteract(int32 NpcIndex, FName Verb, FString& OutMessage);
	/**
	 * Walk to a place in the current area, with the party's senses up to date for the perception roll there. In a
	 * walkable zone the token walks to its door (WorldWalkTo).
	 */
	bool WorldGoTo(int32 InLocation, FString& OutMessage);

	// ---- Walkable zones (zone layouts step 1, Sam 2026-11-30: "zones as walkable areas instead of just descriptions") ----

	/** The greybox of the current zone, spawned beside the board the first time. */
	AAdvZoneView* GetZoneView(bool bSpawn = true);
	/** Builds (or keeps) the greybox of the zone the party is in. Null if the campaign isn't walkable or isn't in an area. */
	AAdvZoneView* ShowCurrentZone();
	/**
	 * Starts the token walking to a point (metres) on a level in straight legs (SimZoneLayout::FindWalk), up and down
	 * stairs as needed, then talking to TalkNpc if set (walking towards them, stopping once they're within reach). A point
	 * nobody can stand on walks to the nearest cell that can be.
	 */
	bool WorldWalkTo(const FSimPos& Point, int32 Level, int32 TalkNpc, FString& OutMessage);
	/** The same, to the middle of a cell. */
	bool WorldWalkTo(const FIntVector& Cell, int32 TalkNpc, FString& OutMessage);
	/** One stretch of a leg, as the token gets there: the campaign moves the party (places, perception, sinkholes, fights). */
	bool WorldWalkStep(const FSimPos& Point, FSimWalkStep& OutStep);
	/** A leg along a link (stairs, a ladder, a trap door, a found secret door) the party stands at. */
	bool WorldTakeLink(int32 LinkIndex, FSimWalkStep& OutStep);
	/** Toasts a step's news (a place reached, a way out, a link, a fall, something found, or why it couldn't). */
	void ShowWalkNews(const FSimWalkStep& Step);
	/** Talks to an NPC within reach. */
	bool WorldTalk(int32 NpcIndex, FString& OutMessage);
	/** Leaves by the road, gate or found hidden way the party stands on (gates and hidden ways go straight into the other zone). */
	bool WorldLeaveBy(int32 Entry, FString& OutMessage);

	/** Zones are walked, gridless (SimData/buildings.json). Off: areas are lists of places (?Walk=off). */
	UPROPERTY(EditAnywhere, Category = "World")
	bool bWalkableZones = true;
	/** A long rest on the world map; the campaign is autosaved after it (the "Autosave" slot). */
	bool WorldLongRest(FString& OutMessage);
	bool WorldEnterDungeon(FString& OutMessage);

	// ---- Saving (narrative foundations step 1, Sam 2026-12-04) ----

	/**
	 * Saves the world campaign and the carried party to a slot (UAdvCampaignSaveGame::ManualSlot or AutoSlot), and
	 * updates this campaign's record in the profile. False with a reason when it can't be saved now (on the road, mid-fight).
	 */
	bool SaveWorldCampaign(const FString& Slot, FString& OutMessage);
	/** Loads a slot's campaign: the world is rebuilt from its seed with today's SimData and the saved state laid over it. */
	bool LoadWorldCampaign(const FString& Slot, FString& OutMessage);
	/**
	 * Writes this campaign's record (heroes, days, outcome) into the profile save. Outcome: how it ended (Ongoing: still
	 * running; a record that already ended keeps its outcome). Once it has ended (won, wiped, doomed, abandoned) the
	 * party is kept in the profile too: heroes, level, personalities, backgrounds and combat decks, for a later campaign.
	 */
	void RecordCampaignInProfile(ESimCampaignOutcome Outcome = ESimCampaignOutcome::Ongoing);
	/** The player ends the campaign here (AdvEndCampaign): recorded as abandoned and the party kept in the profile. */
	bool EndWorldCampaign(FString& OutMessage);
	/**
	 * After the epilogue (the main vow fulfilled): play on (below level 20) or end the campaign. Records the campaign
	 * in the profile either way. False with a reason if no epilogue is waiting or the party can't play on.
	 */
	bool ChooseAfterEpilogue(bool bContinue, FString& OutMessage);
	/** The player sets a hero's trait on a personality axis (-3 to 3; flavour only). Hero by name or template id. */
	bool SetHeroTrait(const FString& HeroName, FName Axis, int32 Value, FString& OutMessage);
	/** The player sets a hero's background (npcs.json "backgrounds"; flavour, dialogue options and hooks). None or unknown: lists them. */
	bool SetHeroBackground(const FString& HeroName, FName Background, FString& OutMessage);
	void WorldCommitTravel();
	const FSimSiteTemplates& GetSites() const { return Sites; }

	/** World map seed (?World=N on the URL, AdvWorldNew N). */
	UPROPERTY(EditAnywhere, Category = "World")
	int64 WorldSeed = 1;
	/** Open the world map when play starts (?World=N). */
	UPROPERTY(EditAnywhere, Category = "World")
	bool bOpenWorldOnStart = false;

	/** Bumps whenever a unit's turn starts; the camera follows. */
	int32 GetFocusRequest(int32& OutUnitId) const { OutUnitId = FocusUnitId; return FocusCounter; }
	AAdvUnitActor* GetUnitActor(int32 UnitId) const;

	UPROPERTY(EditAnywhere, Category = "Combat")
	FName DefaultScenario = TEXT("bandit_ambush_l1");

	UPROPERTY(EditAnywhere, Category = "Combat")
	int64 DefaultSeed = 1;

	/** Heroes in place of the scenario's party (unit ids, front line first). Empty: the scenario's own. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	TArray<FName> DefaultParty;

	/** Start in solo mode: the player commands only the first hero, the AI plays the rest. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bDefaultSoloHero = false;

	/** Start with the AI playing the whole party (control mode 2). */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bDefaultAutoParty = false;

	/**
	 * Attrition: the party keeps its HP, injuries, deaths and exhausted cards from one fight to the next (R plays the next
	 * fight; AdvReset starts over; AdvShortRest / AdvLongRest rest). Off: every fight starts fresh. URL: ?Attrition=off.
	 */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bAttrition = true;

	/**
	 * Fight as the balance sim does: campaign difficulty, enemies scaled to the party's size and the sites.json encounter
	 * tuning. Off: the scenario exactly as written. URL: ?Tuned=off.
	 */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bTunedEncounters = true;

	/**
	 * Generated ground for every fight in place of the scenario's map: wilds, cave or ruin (phase 4 generators, seeded by
	 * the fight seed). Empty or "off": the scenario's own map. URL: ?Terrain=cave; console: AdvTerrain cave.
	 */
	UPROPERTY(EditAnywhere, Category = "Combat")
	FString Terrain;

	/** Give each hero the creation roll (d20 + Luck per deck slot, seeded by the fight seed) before the fight. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bRollDecks = false;

	/** Give each hero its subclass's active deck from the deck manager (save slot "Decks"). Off: the presets' decks. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	bool bUseSavedDecks = true;

	UPROPERTY(EditAnywhere, Category = "Combat")
	float TileSize = 200.f; // playtest 1: doubled for room around the units (rules unchanged)

	/** Pause between AI commands so you can follow them. */
	UPROPERTY(EditAnywhere, Category = "Combat")
	float AiStepSeconds = 0.45f;

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	/** Applies a command, routing reaction decisions to the AI or (party, not auto) to the player. */
	ESimApplyResult Execute(FSimCommand Command, FString& OutError);
	void RunAiStep(int32 UnitId);
	void HandleEvents(const FSimCommand& Command, const TArray<FSimEvent>& Events);
	/** Before the board is built: makes the party if there is none, then writes its condition onto the fight (ApplyToFight). */
	bool PrepareCampaignFight();
	/** After the fight: takes the party's condition back, exhausts played cards, runs the recovery phase. */
	void FinishCampaignFight(ESimTeam Winner);
	FSimCampaignRules MakeFightRules(int32 Level) const;
	int32 FindHeroUnit(FName TemplateId) const;
	void AddFloatingText(int32 UnitId, const FString& Text, const FLinearColor& Color, TMap<int32, int32>& StackCounts);
	void SyncUnits();
	void BuildBoard();
	void ClearBoard();
	void EnsureLighting();
	UInstancedStaticMeshComponent* MakeLayer(const TCHAR* Name);
	void SetLayerColor(UInstancedStaticMeshComponent* Layer, const FLinearColor& Color);

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> Root;

	UPROPERTY()
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> TileLayers;

	UPROPERTY()
	TArray<TObjectPtr<UInstancedStaticMeshComponent>> HighlightLayers;

	UPROPERTY()
	TMap<int32, TObjectPtr<AAdvUnitActor>> UnitActors;

	UPROPERTY()
	TObjectPtr<UStaticMesh> CubeMesh;

	UPROPERTY()
	TObjectPtr<UStaticMesh> CylinderMesh;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseMaterial;

	/**
	 * The world map's party: makes it from the heroes on the board if none is carried yet, with utility decks, and tells
	 * the world campaign who is best at each skill (perception when a zone is first entered).
	 */
	bool EnsureWorldParty(FString& OutError);
	/**
	 * Tells the world campaign who the party is now: the living heroes' backgrounds (dialogue options) and, for a
	 * story with personal hooks, who holds each hook (a dead hero's hook passes to one who fits, or closes).
	 */
	void SyncPartyToStory();
	/** Loads and checks the world's SimData rules (buildings only when bWithBuildings). Problems go in OutErrors. */
	bool LoadWorldRules(bool bWithBuildings, FSimWorldRules& OutWorld, FSimAreaRules& OutAreas, FSimNpcRules& OutNpcs, FSimStoryRules& OutStory,
		FSimBuildingRules& OutBuildings, TArray<FString>& OutErrors);
	/** The party's check sheets at its level. */
	bool BuildWorldSheets(TArray<FSimHeroSheet>& OutSheets);
	/** The party's campaign rules (rests, HP, exhaustion), as fights use them. */
	FSimCampaignRules WorldPartyRules() const;

	FSimWorldCampaign WorldCampaign;
	bool bHasWorld = false;
	/** New world campaigns get the hand-written story (quests.json, Missing Folk) instead of a generated one. */
	bool bHandWrittenStory = false;
	/** The generated story's bible (bHasSaga), and the trope library it came from (loaded once). */
	FSimSagaBible Saga;
	bool bHasSaga = false;
	FSimSagaLibrary SagaLibrary;
	bool bSagaLibraryLoaded = false;
	/**
	 * Generates the story for a world seed against the base NPC rules, and applies it: the NPC and story rules the campaign
	 * runs on. Heroes: the party, for the personal hooks. Ledger: the player's recent campaigns (null: none).
	 */
	bool GenerateSaga(uint64 InSeed, const FSimWorldRules& InWorldRules, const FSimNpcRules& BaseNpcs, const FSimSagaLedger* Ledger,
		const TArray<FSimHookHero>& Heroes, FSimSagaBible& OutBible, FSimNpcRules& OutNpcs, FSimStoryRules& OutStory, TArray<FString>& OutErrors);
	/** The story ending this campaign last recorded in the profile (Tick records a new one: won or doomed). */
	ESimCampaignEnding RecordedEnding = ESimCampaignEnding::None;
	uint64 RecordedEndingSeed = 0;

	UPROPERTY()
	TObjectPtr<AAdvZoneView> ZoneView;
	bool bWorldFight = false;
	FSimUtilityContent Utility;
	bool bUtilityLoaded = false;

	FSimContent Content;
	FSimSiteTemplates Sites;
	bool bSitesLoaded = false;
	FSimState State;

	FSimPartyState Party;
	bool bHasParty = false;
	int32 PartyLevel = 1;
	/** The rules this fight was set up with (ReadFromFight and the recovery phase use the same). */
	FSimCampaignRules FightRules;
	/** Whether this fight's condition came from Party (and so goes back to it at the end). */
	bool bCampaignFight = false;
	bool bFightFinished = false;
	/** Card events of this fight, for card exhaustion. */
	TArray<FSimEvent> FightEvents;
	TArray<FString> RecoveryLines;
	FSimBasicAI Ai;
	TArray<FString> Errors;
	bool bReady = false;
	FName ScenarioId;
	int64 Seed = 1;

	bool bAutoParty = false;
	bool bSoloHero = false;
	int32 HeroUnitId = INDEX_NONE;
	int32 ControlledUnitId = INDEX_NONE;
	float AiCooldown = 0.f;
	TMap<int32, int32> AiCommandsThisTurn;

	bool bHasPendingDecision = false;
	FSimCommand PendingCommand;
	FSimDecision PendingDecision;

	TArray<FString> Log;
	TArray<FAdvFloatingText> FloatingTexts;
	FString Toast;
	float ToastTimeLeft = 0.f;
	int32 FocusCounter = 0;
	int32 FocusUnitId = INDEX_NONE;

	/** What the highlight layers show now. */
	FAdvBoardMarks LastMarks;
	/** Adds flat boxes along a polyline (path) or round a circle (rings) to a highlight layer. */
	void AddSegments(UInstancedStaticMeshComponent* Layer, const TArray<FSimPos>& Points, bool bClosed, float Width, float Lift);
	void AddRing(UInstancedStaticMeshComponent* Layer, const FAdvBoardRing& Ring, float Width, float Lift);

	/** Traces on screen, oldest first. */
	TArray<FAdvTraceMark> TraceMarks;
	EAdvTraceMode TraceMode = EAdvTraceMode::Fade;
	/** Ages the traces and draws them (debug lines: visible in editor and development builds, not shipping). */
	void DrawTraces(float DeltaSeconds);
	void DrawTrace(const FAdvTraceMark& Mark, float Thin) const;
	/** A board point lifted Lift metres above the ground. */
	FVector TracePoint(const FSimPos& Point, double Lift) const;
};
