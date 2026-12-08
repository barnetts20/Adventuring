// Adventuring - greybox combat presentation.

#include "AdvUnitActor.h"

#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Kismet/GameplayStatics.h"
#include "Camera/PlayerCameraManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Crc.h"
#include "SimUnit.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	const FLinearColor AdvUnitPartyColor(0.10f, 0.35f, 0.95f);
	const FLinearColor AdvUnitEnemyColor(0.85f, 0.18f, 0.12f);
	const FLinearColor AdvUnitBossColor(0.30f, 0.03f, 0.03f);

	/** Heroes by subclass: cool or light colors, a family per class (Warrior blue, Cleric gold/white, Rogue green, Magus violet). */
	FLinearColor AdvHeroColor(ESimPath Path)
	{
		switch (Path)
		{
		case ESimPath::ProtectiveInstinct: return FLinearColor(0.10f, 0.30f, 0.95f); // Guardian
		case ESimPath::RecklessImpulse:    return FLinearColor(0.35f, 0.65f, 1.00f); // Berserker
		case ESimPath::Redemption:     return FLinearColor(0.95f, 0.95f, 0.85f); // Mender
		case ESimPath::RighteousSmite:     return FLinearColor(0.95f, 0.78f, 0.20f); // Zealot
		case ESimPath::ExploitOpening:     return FLinearColor(0.08f, 0.40f, 0.18f); // Assassin
		case ESimPath::SteadyAim:          return FLinearColor(0.40f, 0.85f, 0.30f); // Marksman
		case ESimPath::Overchannel:        return FLinearColor(0.50f, 0.15f, 0.85f); // Evoker
		case ESimPath::BindingWeave:       return FLinearColor(0.90f, 0.50f, 0.95f); // Enchanter
		case ESimPath::WildMagic:          return FLinearColor(0.10f, 0.85f, 0.85f); // Sorcerer
		case ESimPath::BattleCommand:      return FLinearColor(0.75f, 0.20f, 0.15f); // Warlord
		case ESimPath::Sleight:            return FLinearColor(0.85f, 0.65f, 0.10f); // Trickster
		case ESimPath::Forewarn:            return FLinearColor(0.55f, 0.45f, 0.95f); // Oracle
		default:                           return AdvUnitPartyColor;
		}
	}

	/** Enemies by unit type: warm colors, picked from the type's id so the same monster always looks the same. */
	FLinearColor AdvEnemyColor(FName TemplateId)
	{
		static const FLinearColor Palette[] = {
			FLinearColor(0.85f, 0.18f, 0.12f), FLinearColor(0.92f, 0.45f, 0.08f), FLinearColor(0.50f, 0.28f, 0.12f),
			FLinearColor(0.70f, 0.08f, 0.32f), FLinearColor(0.78f, 0.62f, 0.10f), FLinearColor(0.50f, 0.50f, 0.45f),
			FLinearColor(0.60f, 0.35f, 0.30f), FLinearColor(0.95f, 0.30f, 0.45f),
		};
		const uint32 Hash = FCrc::StrCrc32(*TemplateId.ToString());
		return Palette[Hash % UE_ARRAY_COUNT(Palette)];
	}
	const FLinearColor AdvUnitDownColor(0.12f, 0.12f, 0.12f);
	const FLinearColor AdvUnitActiveRing(1.0f, 0.85f, 0.1f);
	const FLinearColor AdvUnitControlledRing(1.0f, 1.0f, 1.0f);
}

AAdvUnitActor::AAdvUnitActor()
{
	PrimaryActorTick.bCanEverTick = true;

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylinderFinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));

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

	Nose = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Nose"));
	Nose->SetupAttachment(Root);
	Nose->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Nose->SetStaticMesh(CubeFinder.Object);
	Nose->SetCastShadow(false);
	Nose->SetVisibility(false);

	Label = CreateDefaultSubobject<UTextRenderComponent>(TEXT("Label"));
	Label->SetupAttachment(Root);
	Label->SetHorizontalAlignment(EHTA_Center);
	Label->SetVerticalAlignment(EVRTA_TextBottom);
	Label->SetWorldSize(22.f);
	Label->SetCastShadow(false);
}

void AAdvUnitActor::Setup(const FSimUnit& Unit, float InUnitsPerMetre)
{
	UnitsPerMetre = InUnitsPerMetre;
	// Gridless (Sam, 2026-12-01): the body is the sim's footprint circle, so what you see touching is what the rules
	// call touching. Heights stay in unit scale.
	const float Diameter = float(2.0 * Unit.Radius) * UnitsPerMetre / 100.f;
	float Height = 1.4f;
	switch (Unit.Size)
	{
	case ESimSize::Small: Height = 1.0f; break;
	case ESimSize::Large: Height = 2.0f; break;
	default: break;
	}
	BodyScale = FVector(Diameter * 0.9f, Diameter * 0.9f, Height);

	// The engine cylinder is 100 units tall and across, with its pivot in the middle.
	Body->SetRelativeScale3D(BodyScale);
	Body->SetRelativeLocation(FVector(0.f, 0.f, BodyScale.Z * 50.f));
	Ring->SetRelativeScale3D(FVector(Diameter * 1.25f, Diameter * 1.25f, 0.03f));
	Ring->SetRelativeLocation(FVector(0.f, 0.f, 2.f));
	Label->SetRelativeLocation(FVector(0.f, 0.f, BodyScale.Z * 100.f + 20.f));
	Nose->SetRelativeScale3D(FVector(0.16f, 0.16f, 0.16f));
	// The nose sits on the actor's +X side; the actor turns to face.
	Nose->SetRelativeLocation(FVector(BodyScale.X * 50.f + 8.f, 0.f, BodyScale.Z * 70.f));

	if (Unit.Team == ESimTeam::Party)
	{
		TeamColor = AdvHeroColor(Unit.Path);
	}
	else
	{
		TeamColor = Unit.Tier == ESimTier::Boss ? AdvUnitBossColor : AdvEnemyColor(Unit.TemplateId);
	}

	if (UMaterialInterface* Material = Body->GetMaterial(0))
	{
		BodyMaterial = UMaterialInstanceDynamic::Create(Material, this);
		BodyMaterial->SetVectorParameterValue(TEXT("Color"), TeamColor);
		Body->SetMaterial(0, BodyMaterial);
		Nose->SetMaterial(0, BodyMaterial);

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

	// Facing: any angle. Sim (X right, Y down) maps to world (+Y, -X); see AAdvCombatDirector::SimToWorld.
	const bool bShowNose = bAlive && !Unit.Facing.IsZero();
	Nose->SetVisibility(bShowNose);
	if (bShowNose)
	{
		const FVector Direction(-Unit.Facing.Y, Unit.Facing.X, 0.0);
		FacingYaw = float(FMath::RadiansToDegrees(FMath::Atan2(Direction.Y, Direction.X)));
		if (!bHasFacing)
		{
			SetActorRotation(FRotator(0.f, FacingYaw, 0.f));
			bHasFacing = true;
		}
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
	float WantedYaw = FacingYaw;
	if (bHasHome || Waypoints.Num() > 0)
	{
		const FVector Here = GetActorLocation();
		const FVector Next = FMath::VInterpConstantTo(Here, Target, DeltaSeconds, MoveSpeed);
		// Walking: face the way it walks. Standing: the sim's facing.
		const FVector Step = Target - Here;
		if (Step.SizeSquared2D() > 1.f)
		{
			WantedYaw = float(FMath::RadiansToDegrees(FMath::Atan2(Step.Y, Step.X)));
		}
		SetActorLocation(Next);
		if (Waypoints.Num() > 0 && Next.Equals(Target, 1.f))
		{
			Waypoints.RemoveAt(0);
		}
	}
	if (bHasFacing)
	{
		const FRotator Current = GetActorRotation();
		const FRotator Wanted(0.f, WantedYaw, 0.f);
		SetActorRotation(FMath::RInterpConstantTo(Current, Wanted, DeltaSeconds, 540.f));
	}

	// Keep the label readable from wherever the camera is.
	if (const APlayerCameraManager* CameraManager = UGameplayStatics::GetPlayerCameraManager(this, 0))
	{
		const FVector ToCamera = CameraManager->GetCameraLocation() - Label->GetComponentLocation();
		Label->SetWorldRotation(FRotator(0.f, ToCamera.Rotation().Yaw, 0.f));
	}
}
