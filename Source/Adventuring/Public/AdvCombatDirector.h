// Adventuring - greybox combat presentation.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SimCombat.h"
#include "SimContent.h"
#include "SimController.h"
#include "SimState.h"
#include "AdvCombatDirector.generated.h"

class AAdvUnitActor;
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

	/** A player command. False with OutError if the rules reject it. May open a reaction decision. */
	bool SubmitPlayerCommand(const FSimCommand& Command, FString& OutError);

	/** A reaction window for one of the player's units is waiting for an answer. */
	bool HasPendingDecision() const { return bHasPendingDecision; }
	const FSimDecision& GetPendingDecision() const { return PendingDecision; }
	/** Option index, or INDEX_NONE to pass. */
	void AnswerDecision(int32 OptionIndex);

	// ---- Grid and world ----

	/** World position of the top center of a tile. */
	FVector TileToWorld(const FIntPoint& Tile) const;
	/** The tile under a world position (any height). False if off the grid. */
	bool WorldToTile(const FVector& World, FIntPoint& OutTile) const;
	float GetGridTopZ() const;
	FVector GetGridCenter() const;

	/** The player controller sets these every frame. Rebuilt only when they change. */
	void SetHighlights(const TArray<FIntPoint>& MoveTiles, const TArray<FIntPoint>& PathTiles,
		const TArray<FIntPoint>& TargetTiles, const TArray<FIntPoint>& HoverTiles);

	// ---- For the HUD and camera ----

	const TArray<FString>& GetLog() const { return Log; }
	const TArray<FAdvFloatingText>& GetFloatingTexts() const { return FloatingTexts; }
	const FString& GetToast() const { return Toast; }
	float GetToastTimeLeft() const { return ToastTimeLeft; }
	void ShowToast(const FString& Text, float Seconds = 2.5f);
	/** Bumps whenever a unit's turn starts; the camera follows. */
	int32 GetFocusRequest(int32& OutUnitId) const { OutUnitId = FocusUnitId; return FocusCounter; }
	AAdvUnitActor* GetUnitActor(int32 UnitId) const;

	UPROPERTY(EditAnywhere, Category = "Combat")
	FName DefaultScenario = TEXT("bandit_ambush_l1");

	UPROPERTY(EditAnywhere, Category = "Combat")
	int64 DefaultSeed = 1;

	UPROPERTY(EditAnywhere, Category = "Combat")
	float TileSize = 100.f;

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
	TObjectPtr<UMaterialInterface> BaseMaterial;

	FSimContent Content;
	FSimState State;
	FSimBasicAI Ai;
	TArray<FString> Errors;
	bool bReady = false;
	FName ScenarioId;
	int64 Seed = 1;

	bool bAutoParty = false;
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

	/** Move, Path, Target, Hover. */
	TArray<FIntPoint> LastHighlights[4];
};
