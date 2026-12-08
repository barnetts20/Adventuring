// Adventuring - greybox combat presentation.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "AdvCameraPawn.generated.h"

class UCameraComponent;
class USpringArmComponent;

/**
 * Isometric CRPG camera: looks down at a fixed pitch from one of four diagonal
 * yaws (90 degree snaps), pans over the ground, zooms by arm length. The pawn's
 * location is the point on the ground the camera looks at.
 */
UCLASS()
class ADVENTURING_API AAdvCameraPawn : public APawn
{
	GENERATED_BODY()

public:
	AAdvCameraPawn();

	/** Input.X = right, Input.Y = forward, in screen terms. */
	void Pan(const FVector2D& Input, float DeltaSeconds);
	/** Positive zooms in. */
	void Zoom(float Steps);
	/** +1 / -1 rotates by 90 degrees. */
	void RotateStep(int32 Steps);
	/** Glide to look at Location (or jump there). */
	void FocusOn(const FVector& Location, bool bInstant = false);

	virtual void Tick(float DeltaSeconds) override;

	UPROPERTY(EditAnywhere, Category = "Camera")
	float Pitch = -55.f;

	UPROPERTY(EditAnywhere, Category = "Camera")
	float PanSpeed = 1500.f;

	UPROPERTY(EditAnywhere, Category = "Camera")
	float MinArmLength = 1200.f;

	UPROPERTY(EditAnywhere, Category = "Camera")
	float MaxArmLength = 9000.f;

	UPROPERTY(EditAnywhere, Category = "Camera")
	float ZoomStep = 450.f;

private:
	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> Root;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USpringArmComponent> Arm;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UCameraComponent> Camera;

	float TargetYaw = 45.f;
	float CurrentYaw = 45.f;
	float TargetArmLength = 4800.f;
	FVector FocusTarget = FVector::ZeroVector;
	bool bHasFocusTarget = false;
};
