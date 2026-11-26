// Adventuring - greybox combat presentation.

#include "AdvCameraPawn.h"

#include "Camera/CameraComponent.h"
#include "GameFramework/SpringArmComponent.h"

AAdvCameraPawn::AAdvCameraPawn()
{
	PrimaryActorTick.bCanEverTick = true;
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;
	SetActorEnableCollision(false);

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	Arm = CreateDefaultSubobject<USpringArmComponent>(TEXT("Arm"));
	Arm->SetupAttachment(Root);
	Arm->bDoCollisionTest = false;
	Arm->bUsePawnControlRotation = false;
	Arm->bEnableCameraLag = false;
	Arm->TargetArmLength = TargetArmLength;
	Arm->SetRelativeRotation(FRotator(Pitch, CurrentYaw, 0.f));

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(Arm, USpringArmComponent::SocketName);
	// A narrow field of view flattens perspective toward the classic isometric look.
	Camera->SetFieldOfView(35.f);
}

void AAdvCameraPawn::Pan(const FVector2D& Input, float DeltaSeconds)
{
	if (Input.IsNearlyZero())
	{
		return;
	}
	bHasFocusTarget = false;
	const FRotator YawOnly(0.f, CurrentYaw, 0.f);
	const FVector Forward = YawOnly.Vector();
	const FVector Right = FRotator(0.f, CurrentYaw + 90.f, 0.f).Vector();
	// Pan faster when zoomed out so the screen speed feels constant.
	const float Speed = PanSpeed * (Arm->TargetArmLength / 2600.f);
	AddActorWorldOffset((Forward * Input.Y + Right * Input.X) * Speed * DeltaSeconds);
}

void AAdvCameraPawn::Zoom(float Steps)
{
	TargetArmLength = FMath::Clamp(TargetArmLength - Steps * ZoomStep, MinArmLength, MaxArmLength);
}

void AAdvCameraPawn::RotateStep(int32 Steps)
{
	TargetYaw += 90.f * Steps;
}

void AAdvCameraPawn::FocusOn(const FVector& Location, bool bInstant)
{
	if (bInstant)
	{
		SetActorLocation(Location);
		bHasFocusTarget = false;
		return;
	}
	FocusTarget = Location;
	bHasFocusTarget = true;
}

void AAdvCameraPawn::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	CurrentYaw = FMath::FInterpTo(CurrentYaw, TargetYaw, DeltaSeconds, 10.f);
	Arm->SetRelativeRotation(FRotator(Pitch, CurrentYaw, 0.f));
	Arm->TargetArmLength = FMath::FInterpTo(Arm->TargetArmLength, TargetArmLength, DeltaSeconds, 10.f);

	if (bHasFocusTarget)
	{
		const FVector Next = FMath::VInterpTo(GetActorLocation(), FocusTarget, DeltaSeconds, 4.f);
		SetActorLocation(Next);
		if (Next.Equals(FocusTarget, 2.f))
		{
			bHasFocusTarget = false;
		}
	}
}
