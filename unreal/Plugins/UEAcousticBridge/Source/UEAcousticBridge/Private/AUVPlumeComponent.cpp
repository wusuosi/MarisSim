#include "AUVPlumeComponent.h"
#include "AcousticWorldSubsystem.h"
#include "Adapters/UEAcousticCoords.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

UAUVPlumeComponent::UAUVPlumeComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
}

void UAUVPlumeComponent::TickComponent(
	float DeltaTime,
	ELevelTick TickType,
	FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	AActor* Owner = GetOwner();
	UWorld* World = GetWorld();
	if (!Owner || !World)
	{
		return;
	}

	UAcousticWorldSubsystem* Sub = World->GetSubsystem<UAcousticWorldSubsystem>();
	if (!Sub)
	{
		return;
	}

	const FVector OwnerLocCm = Owner->GetActorLocation();
	const FVector OwnerVelCm = Owner->GetVelocity();
	const float SpeedMps = static_cast<float>(OwnerVelCm.Size()) * UEAcousticCoords::kCmToM;

	// 1) Downward trace for seabed altitude -> benthic silt cloud
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(AUVPlumeTrace), false, Owner);
	const FVector TraceEnd = OwnerLocCm - FVector(0.0, 0.0, MaxTraceDistanceCm);
	const bool bHitFloor = World->LineTraceSingleByChannel(Hit, OwnerLocCm, TraceEnd, ECC_Visibility, Params);

	if (bHitFloor)
	{
		MeasuredAltitudeM = static_cast<float>(Hit.Distance) * UEAcousticCoords::kCmToM;
		if (MeasuredAltitudeM < GroundEffectHeightM)
		{
			const float HeightFactor = 1.0f - (MeasuredAltitudeM / FMath::Max(0.1f, GroundEffectHeightM));
			const float SpeedFactor = FMath::Clamp(SpeedMps / 1.5f, 0.25f, 1.0f);
			BottomSiltIntensity = FMath::Clamp(HeightFactor * SpeedFactor, 0.0f, 1.0f);
		}
		else
		{
			BottomSiltIntensity = 0.0f;
		}
	}
	else
	{
		MeasuredAltitudeM = MaxTraceDistanceCm * UEAcousticCoords::kCmToM;
		BottomSiltIntensity = 0.0f;
	}

	if (BottomSiltIntensity > 0.01f && bHitFloor)
	{
		float SiltCenterM[3]{};
		UEAcousticCoords::PositionCmToAcousticM(Hit.ImpactPoint + FVector(0.0, 0.0, 35.0), SiltCenterM);
		const float Density = 0.04f + 0.16f * BottomSiltIntensity;
		const float Atten = 0.20f + 0.65f * BottomSiltIntensity;
		Sub->UpsertVolumeCloud(
			static_cast<uint32>(FMath::Max(1, SiltCloudId)),
			FVector(SiltCenterM[0], SiltCenterM[1], SiltCenterM[2]),
			SiltCloudRadiusM * (0.65f + 0.50f * BottomSiltIntensity),
			Density,
			Atten);
	}
	else
	{
		Sub->UpsertVolumeCloud(static_cast<uint32>(FMath::Max(1, SiltCloudId)), FVector::ZeroVector, 0.0f, 0.0f, 0.0f);
	}

	// 2) Thruster wake bubble cloud behind the AUV
	if (SpeedMps >= SpeedThresholdMps)
	{
		ThrusterBubbleIntensity = FMath::Clamp((SpeedMps - SpeedThresholdMps) / 1.5f, 0.0f, 1.0f);
		const FVector BubbleWorldCm = Owner->GetActorTransform().TransformPosition(ThrusterOffsetLocalCm);
		float BubbleCenterM[3]{};
		UEAcousticCoords::PositionCmToAcousticM(BubbleWorldCm, BubbleCenterM);
		const float Density = 0.05f + 0.18f * ThrusterBubbleIntensity;
		const float Atten = 0.25f + 0.60f * ThrusterBubbleIntensity;
		Sub->UpsertVolumeCloud(
			static_cast<uint32>(FMath::Max(1, BubbleCloudId)),
			FVector(BubbleCenterM[0], BubbleCenterM[1], BubbleCenterM[2]),
			BubbleCloudRadiusM * (0.60f + 0.60f * ThrusterBubbleIntensity),
			Density,
			Atten);
	}
	else
	{
		ThrusterBubbleIntensity = 0.0f;
		Sub->UpsertVolumeCloud(static_cast<uint32>(FMath::Max(1, BubbleCloudId)), FVector::ZeroVector, 0.0f, 0.0f, 0.0f);
	}
}
