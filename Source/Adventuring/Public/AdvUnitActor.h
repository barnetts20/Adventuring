// Adventuring - greybox combat presentation.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AdvUnitActor.generated.h"

struct FSimUnit;
class UMaterialInstanceDynamic;
class UStaticMeshComponent;
class UTextRenderComponent;

/**
 * Placeholder body for one sim unit: a team-colored cylinder, a ring that marks
 * whose turn it is, and a name / HP label that faces the camera. It only shows
 * sim state; it never changes it.
 */
UCLASS()
class ADVENTURING_API AAdvUnitActor : public AActor
{
	GENERATED_BODY()

public:
	AAdvUnitActor();

	/** Size, color and name from the unit. Call once after spawning. */
	void Setup(const FSimUnit& Unit, float InTileSize);

	/**
	 * Refresh from the sim after each command. Home is where the unit stands;
	 * the actor walks there once its queued path is done.
	 */
	void SyncFromSim(const FSimUnit& Unit, const FVector& InHome, bool bActive, bool bControlled);

	/** Walk through these world points in order (a path from a Move event). */
	void QueueMove(const TArray<FVector>& Points);

	bool IsMoving() const;

	virtual void Tick(float DeltaSeconds) override;

private:
	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> Root;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> Body;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> Ring;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UTextRenderComponent> Label;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> BodyMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> RingMaterial;

	TArray<FVector> Waypoints;
	FVector Home = FVector::ZeroVector;
	bool bHasHome = false;
	FLinearColor TeamColor = FLinearColor::Gray;
	FVector BodyScale = FVector(0.6f, 0.6f, 1.4f);
	float TileSize = 100.f;
	float MoveSpeed = 650.f;
	bool bWasAlive = true;
};
