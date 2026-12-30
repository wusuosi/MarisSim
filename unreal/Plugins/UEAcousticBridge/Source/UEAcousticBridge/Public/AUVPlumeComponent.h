#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "AUVPlumeComponent.generated.h"

/**
 * @brief Dynamically couples AUV altitude & speed into transient benthic silt
 * and thruster bubble volumetric clouds inside AcousticWorldSubsystem.
 */
UCLASS(ClassGroup = (Acoustic), meta = (BlueprintSpawnableComponent))
class UEACOUSTICBRIDGE_API UAUVPlumeComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UAUVPlumeComponent();

	virtual void TickComponent(
		float DeltaTime,
		ELevelTick TickType,
		FActorComponentTickFunction* ThisTickFunction) override;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Plume", meta = (ClampMin = "50.0"))
	float MaxTraceDistanceCm = 300.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Plume", meta = (ClampMin = "0.2"))
	float GroundEffectHeightM = 1.6f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Plume", meta = (ClampMin = "0.01"))
	float SpeedThresholdMps = 0.08f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Plume", meta = (ClampMin = "0.2"))
	float SiltCloudRadiusM = 1.8f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Plume", meta = (ClampMin = "0.2"))
	float BubbleCloudRadiusM = 0.9f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Plume")
	FVector ThrusterOffsetLocalCm = FVector(-60.0, 0.0, 0.0);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Plume")
	int32 SiltCloudId = 9001;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Plume")
	int32 BubbleCloudId = 9002;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Acoustic|Plume")
	float BottomSiltIntensity = 0.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Acoustic|Plume")
	float ThrusterBubbleIntensity = 0.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Acoustic|Plume")
	float MeasuredAltitudeM = 3.0f;
};
