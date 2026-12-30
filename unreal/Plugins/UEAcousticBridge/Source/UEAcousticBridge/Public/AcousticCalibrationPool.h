#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AcousticPhysicalMaterial.h"
#include "AcousticCalibrationPool.generated.h"

class AAcousticWaterEnvironment;
class AExponentialHeightFog;
class UAcousticPhysicalMaterial;
class UPointLightComponent;
class UStaticMesh;
class UStaticMeshComponent;

UENUM(BlueprintType)
enum class EAcousticCalibrationPoolPreset : uint8
{
	LegacyConcrete16x12,
	LabGlassTank6x3
};

/**
 * @brief Self-contained 16m x 12m x 5m underwater calibration pool actor.
 * Includes concrete tank walls/floor, 6 acoustic material swatches, canonical sonar
 * targets (cylinder, sphere, 90-deg dihedral reflector, seabed pipeline), underwater
 * lighting, HeightFog, and linked AAcousticWaterEnvironment.
 */
UCLASS(BlueprintType, Blueprintable)
class UEACOUSTICBRIDGE_API AAcousticCalibrationPool : public AActor
{
	GENERATED_BODY()

public:
	AAcousticCalibrationPool();

	virtual void BeginPlay() override;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|CalibrationPool")
	EAcousticCalibrationPoolPreset PoolPreset = EAcousticCalibrationPoolPreset::LegacyConcrete16x12;

	UFUNCTION(BlueprintCallable, Category = "Acoustic|CalibrationPool")
	void BuildPoolGeometry();

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> PoolMeshes;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UAcousticPhysicalMaterial>> OwnedMaterials;

	UPROPERTY(Transient)
	TObjectPtr<AAcousticWaterEnvironment> LinkedWaterEnv = nullptr;

private:
	UStaticMeshComponent* AddShapeComponent(
		const FName& CompName,
		UStaticMesh* Mesh,
		const FVector& RelLocationCm,
		const FRotator& RelRotation,
		const FVector& Scale3D,
		const FLinearColor& VisualColor,
		EAcousticMaterialPreset Preset,
		int32 SemanticOverride = -1);

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USceneComponent> PoolRoot = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UPointLightComponent> FrontLight = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UPointLightComponent> BackLight = nullptr;

	bool bPoolBuilt = false;
};
