// Adventuring - greybox combat presentation.

#include "AdvUnitActor.h"

#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Kismet/GameplayStatics.h"
#include "Camera/PlayerCameraManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "SimUnit.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	const FLinearColor AdvUnitPartyColor(0.10f, 0.35f, 0.95f);
	const FLinearColor AdvUnitEnemyColor(0.85f, 0.18f, 0.12f);
	const FLinearColor AdvUnitBossColor(0.55f, 0.10f, 0.65f);
	const FLinearColor AdvUnitDownColor(0.12f, 0.12f, 0.12f);
	const FLinearColor AdvUnitActiveRing(1.0f, 0.85f, 0.1f);
	const FLinearColor AdvUnitControlledRing(1.0f, 1.0f, 1.0f);
}

AAdvUnitActor::AAdvUnitActor()
{
	PrimaryActorTick.bCanEverTick = true;

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderFinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	SetRootComponent(Root);

	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(Root);
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Body->SetStaticMesh(CylinderFinder.Object);

	Ring = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Ring"));
	Ring->SetupAttachment(Root);
	Ring->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Ring->SetStaticMesh(CylinderFinder.Object);
	Ring->SetCastShadow(false);
	Ring->SetVisibility(false);

	Label = CreateDefaultSubobject<UTextRenderComponent>(TEXT("Label"));
	Label->SetupAttachment(Root);
	Label->SetHorizontalAlignment(EHTA_Center);
	Label->SetVerticalAlignment(EVRTA_TextBottom);
	Label->SetWorldSize(22.f);
	Label->SetCastShadow(false);
}

void AAdvUnitActor::Setup(const FSimUnit& Unit, float InTileSize)
{
	TileSize = InTileSize;
	const float TileScale = TileSize / 100.f;
	switch (Unit.Size)
	{
	case ESimSize::Small: BodyScale = FVector(0.45f, 0.45f, 1.0f) * TileScale; break;
	case ESimSize::Large: BodyScale = FVector(0.85f, 0.85f, 2.0f) * TileScale; break;
	default:              BodyScale = FVector(0.6f, 0.6f, 1.4f) * TileScale; break;
	}

	// The engine cylinder is 100 units tall with its pivot in the middle.
	Body->SetRelativeScale3D(BodyScale);
	Body->SetRelativeLocation(FVector(0.f, 0.f, BodyScale.Z * 50.f));
	Ring->SetRelativeScale3D(FVector(0.95f * TileScale, 0.95f * TileScale, 0.03f));
	Ring->SetRelativeLocation(FVector(0.f, 0.f, 2.f));
	Label->SetRelativeLocation(FVector(0.f, 0.f, BodyScale.Z * 100.f + 20.f));

	if (Unit.Team == ESimTeam::Party)
	{
		TeamColor = AdvUnitPartyColor;
	}
	else
	{
		TeamColor = Unit.Tier == ESimTier::Boss ? AdvUnitBossColor : AdvUnitEnemyColor;
	}

	if (UMaterialInterface* Material = Body->GetMaterial(0))
	{
		BodyMaterial = UMaterialInstanceDynamic::Create(Material, this);
		BodyMaterial->SetVectorParameterValue(TEXT("Color"), TeamColor);
		Body->SetMaterial(0, BodyMaterial);

		RingMaterial = UMaterialInstanceDynamic::Create(Material, this);
		RingMaterial->SetVectorParameterValue(TEXT("Color"), AdvUnitActiveRing);
		Ring->SetMaterial(0, RingMaterial);
	}
	Label->SetTextRenderColor(Unit.Team == ESimTeam::Party ? FColor(170, 205, 255) : FColor(255, 175, 160));
}

void AAdvUnitActor::SyncFromSim(const FSimUnit& Unit, const FVector& InHome, bool bActive, bool bControlled)
{
	Home = InHome;
	if (!bHasHome)
	{
		SetActorLocation(Home);
		bHasHome = true;
	}

	const bool bAlive = Unit.IsAlive();
	FString Text = FString::Printf(TEXT("%s  %d/%d"), *Unit.Name, FMath::Max(0, Unit.HP), Unit.Stats.MaxHP);
	if (Unit.Guard > 0)
	{
		Text += FString::Printf(TEXT(" +%d"), Unit.Guard);
	}
	if (!bAlive)
	{
		Text = FString::Printf(TEXT("%s (down)"), *Unit.Name);
	}
	Label->SetText(FText::FromString(Text));

	if (bAlive != bWasAlive)
	{
		bWasAlive = bAlive;
		if (BodyMaterial)
		{
			BodyMaterial->SetVectorParameterValue(TEXT("Color"), bAlive ? TeamColor : AdvUnitDownColor);
		}
		// A downed unit lies flat.
		const FVector Scale = bAlive ? BodyScale : FVector(BodyScale.X, BodyScale.Y, 0.12f);
		Body->SetRelativeScale3D(Scale);
		Body->SetRelativeLocation(FVector(0.f, 0.f, Scale.Z * 50.f));
	}

	Ring->SetVisibility(bAlive && (bActive || bControlled));
	if (RingMaterial)
	{
		RingMaterial->SetVectorParameterValue(TEXT("Color"), bControlled ? AdvUnitControlledRing : AdvUnitActiveRing);
	}
}

void AAdvUnitActor::QueueMove(const TArray<FVector>& Points)
{
	Waypoints.Append(Points);
}

bool AAdvUnitActor::IsMoving() const
{
	return Waypoints.Num() > 0 || (bHasHome && !GetActorLocation().Equals(Home, 1.f));
}

void AAdvUnitActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	const FVector Target = Waypoints.Num() > 0 ? Waypoints[0] : Home;
	if (bHasHome || Waypoints.Num() > 0)
	{
		const FVector Next = FMath::VInterpConstantTo(GetActorLocation(), Target, DeltaSeconds, MoveSpeed);
		SetActorLocation(Next);
		if (Waypoints.Num() > 0 && Next.Equals(Target, 1.f))
		{
			Waypoints.RemoveAt(0);
		}
	}

	// Keep the label readable from wherever the camera is.
	if (const APlayerCameraManager* CameraManager = UGameplayStatics::GetPlayerCameraManager(this, 0))
	{
		const FVector ToCamera = CameraManager->GetCameraLocation() - Label->GetComponentLocation();
		Label->SetWorldRotation(FRotator(0.f, ToCamera.Rotation().Yaw, 0.f));
	}
}
