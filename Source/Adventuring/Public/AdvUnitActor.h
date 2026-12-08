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
 * Placeholder body for one sim unit: a team-colored cylinder as wide as its footprint
 * (the circle the sim uses for blocking and reach), a ring that marks whose turn it is,
 * a nose on the side it faces, and a name / HP label that faces the camera. It only
 * shows sim state; it never changes it.
 */
UCLASS()
class ADVENTURING_API AAdvUnitActor : public AActor
{
	GENERATED_BODY()

public:
	AAdvUnitActor();

	/** Size, color and name from the unit. Call once after spawning. UnitsPerMetre maps the sim's metres to the board. */
	void Setup(const FSimUnit& Unit, float InUnitsPerMetre);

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

	/** Small block on the side the unit faces (sim Facing), so you can line up attacks from behind. The actor turns; the nose rides along. */
	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> Nose;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> BodyMaterial;

	UPROPERTY()
	TObjectPtr<UMaterialInstanceDynamic> RingMaterial;

	TArray<FVector> Waypoints;
	FVector Home = FVector::ZeroVector;
	bool bHasHome = false;
	FLinearColor TeamColor = FLinearColor::Gray;
	FVector BodyScale = FVector(0.6f, 0.6f, 1.4f);
	float UnitsPerMetre = 133.3f;
	float MoveSpeed = 650.f;
	/** Yaw the unit settles to when it isn't walking (the sim's Facing). */
	float FacingYaw = 0.f;
	bool bHasFacing = false;
	bool bWasAlive = true;
};
