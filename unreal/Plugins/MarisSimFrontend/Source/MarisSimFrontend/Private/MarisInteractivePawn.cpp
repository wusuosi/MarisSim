#include "MarisInteractivePawn.h"
#include "MarisFrontendSubsystem.h"
#include "Camera/CameraComponent.h"
#include "Components/SphereComponent.h"
#include "Components/SpotLightComponent.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"

AMarisInteractivePawn::AMarisInteractivePawn()
{
	PrimaryActorTick.bCanEverTick = true;

	CollisionSphere = CreateDefaultSubobject<USphereComponent>(TEXT("CollisionSphere"));
	CollisionSphere->InitSphereRadius(24.0f);
	CollisionSphere->SetCollisionProfileName(TEXT("Pawn"));
	CollisionSphere->SetEnableGravity(false);
	SetRootComponent(CollisionSphere);

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("PilotCamera"));
	Camera->SetupAttachment(CollisionSphere);
	Camera->FieldOfView = 90.0f;
	Camera->bUsePawnControlRotation = false;

	LeftLed = CreateDefaultSubobject<USpotLightComponent>(TEXT("LeftLedLight"));
	LeftLed->SetupAttachment(CollisionSphere);
	LeftLed->SetRelativeLocation(FVector(25.0, -14.0, -4.0));
	LeftLed->SetIntensity(26000.0f);
	LeftLed->SetAttenuationRadius(3500.0f);
	LeftLed->SetOuterConeAngle(42.0f);
	LeftLed->SetInnerConeAngle(20.0f);
	LeftLed->SetLightColor(FLinearColor(0.84f, 0.96f, 1.0f));
	LeftLed->SetVolumetricScatteringIntensity(3.5f);

	RightLed = CreateDefaultSubobject<USpotLightComponent>(TEXT("RightLedLight"));
	RightLed->SetupAttachment(CollisionSphere);
	RightLed->SetRelativeLocation(FVector(25.0, 14.0, -4.0));
	RightLed->SetIntensity(26000.0f);
	RightLed->SetAttenuationRadius(3500.0f);
	RightLed->SetOuterConeAngle(42.0f);
	RightLed->SetInnerConeAngle(20.0f);
	RightLed->SetLightColor(FLinearColor(0.84f, 0.96f, 1.0f));
	RightLed->SetVolumetricScatteringIntensity(3.5f);
}

void AMarisInteractivePawn::BeginPlay()
{
	Super::BeginPlay();
	SetLedEnabled(bLedsEnabled);
}

void AMarisInteractivePawn::SetFrontendSubsystem(UMarisFrontendSubsystem* InSubsystem)
{
	FrontendSubsystem = InSubsystem;
}

void AMarisInteractivePawn::SetLedEnabled(bool bEnable)
{
	bLedsEnabled = bEnable;
	if (LeftLed)
	{
		LeftLed->SetVisibility(bLedsEnabled);
	}
	if (RightLed)
	{
		RightLed->SetVisibility(bLedsEnabled);
	}
}

void AMarisInteractivePawn::SetSpawnTransform(const FVector& LocationCm, const FRotator& Rotation)
{
	SpawnLocationCm = LocationCm;
	SpawnRotation = Rotation;
	SetActorLocationAndRotation(SpawnLocationCm, SpawnRotation);
	VelocityCm = FVector::ZeroVector;
}

void AMarisInteractivePawn::ResetToSpawn()
{
	SetActorLocationAndRotation(SpawnLocationCm, SpawnRotation);
	VelocityCm = FVector::ZeroVector;
	CurrentSpeedMps = 0.0f;
}

float AMarisInteractivePawn::GetDepthMeters() const
{
	// Z=0 cm is sea surface; positive depth downward
	return FMath::Max(0.0f, static_cast<float>(-GetActorLocation().Z * 0.01));
}

float AMarisInteractivePawn::GetHeadingDegrees() const
{
	float Yaw = FMath::Fmod(GetActorRotation().Yaw, 360.0f);
	if (Yaw < 0.0f)
	{
		Yaw += 360.0f;
	}
	return Yaw;
}

void AMarisInteractivePawn::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC)
	{
		return;
	}

	if (PC->WasInputKeyJustPressed(EKeys::Escape))
	{
		if (FrontendSubsystem.IsValid())
		{
			FrontendSubsystem->TogglePauseMenu();
		}
		return;
	}

	if (FrontendSubsystem.IsValid() && FrontendSubsystem->IsPauseMenuOpen())
	{
		return;
	}

	if (PC->WasInputKeyJustPressed(EKeys::F2) && FrontendSubsystem.IsValid())
	{
		FrontendSubsystem->ToggleEngineeringOverlay();
	}
	if (PC->WasInputKeyJustPressed(EKeys::L))
	{
		SetLedEnabled(!bLedsEnabled);
	}
	if (PC->WasInputKeyJustPressed(EKeys::R))
	{
		ResetToSpawn();
	}

	// Mouse look while right mouse button is held
	if (PC->IsInputKeyDown(EKeys::RightMouseButton))
	{
		float MouseX = 0.0f;
		float MouseY = 0.0f;
		PC->GetInputMouseDelta(MouseX, MouseY);
		FRotator Rot = GetActorRotation();
		Rot.Yaw += MouseX * 1.8f;
		Rot.Pitch = FMath::Clamp(Rot.Pitch + MouseY * 1.8f, -75.0f, 75.0f);
		Rot.Roll = 0.0f;
		SetActorRotation(Rot);
	}

	// Arrow keys yaw/pitch backup for trackpad convenience
	FRotator KeyRot = GetActorRotation();
	if (PC->IsInputKeyDown(EKeys::Left)) KeyRot.Yaw -= 65.0f * DeltaTime;
	if (PC->IsInputKeyDown(EKeys::Right)) KeyRot.Yaw += 65.0f * DeltaTime;
	if (PC->IsInputKeyDown(EKeys::Up)) KeyRot.Pitch = FMath::Clamp(KeyRot.Pitch + 50.0f * DeltaTime, -75.0f, 75.0f);
	if (PC->IsInputKeyDown(EKeys::Down)) KeyRot.Pitch = FMath::Clamp(KeyRot.Pitch - 50.0f * DeltaTime, -75.0f, 75.0f);
	SetActorRotation(KeyRot);

	// 6-DoF underwater movement
	FVector InputDir = FVector::ZeroVector;
	if (PC->IsInputKeyDown(EKeys::W)) InputDir += GetActorForwardVector();
	if (PC->IsInputKeyDown(EKeys::S)) InputDir -= GetActorForwardVector();
	if (PC->IsInputKeyDown(EKeys::D)) InputDir += GetActorRightVector();
	if (PC->IsInputKeyDown(EKeys::A)) InputDir -= GetActorRightVector();
	if (PC->IsInputKeyDown(EKeys::E) || PC->IsInputKeyDown(EKeys::SpaceBar)) InputDir += FVector::UpVector;
	if (PC->IsInputKeyDown(EKeys::Q) || PC->IsInputKeyDown(EKeys::C)) InputDir -= FVector::UpVector;

	const float MaxSpeedCm = PC->IsInputKeyDown(EKeys::LeftShift) ? 360.0f : 180.0f;
	const FVector TargetVel = InputDir.GetSafeNormal() * MaxSpeedCm;
	VelocityCm = FMath::VInterpTo(VelocityCm, TargetVel, DeltaTime, 5.5f);

	if (!VelocityCm.IsNearlyZero(0.5f))
	{
		FHitResult Hit;
		AddActorWorldOffset(VelocityCm * DeltaTime, true, &Hit);
		if (Hit.bBlockingHit)
		{
			// Slide smoothly along walls
			const FVector Slide = FVector::VectorPlaneProject(VelocityCm, Hit.ImpactNormal);
			AddActorWorldOffset(Slide * DeltaTime * 0.5f, true);
		}
	}
	CurrentSpeedMps = static_cast<float>(VelocityCm.Size() * 0.01);
}
