#pragma once

#include "CoreMinimal.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "acoustic_c_api.h"
#include "AcousticPhysicalMaterial.generated.h"

class UTexture2D;

UENUM(BlueprintType)
enum class EAcousticMaterialPreset : uint8
{
	Concrete          UMETA(DisplayName = "Concrete / Pool Wall"),
	Steel             UMETA(DisplayName = "Steel / Titanium / Hull"),
	WaterAirInterface UMETA(DisplayName = "Water-Air Surface (Pi Flip)"),
	Rock              UMETA(DisplayName = "Rock / Reef / Coral"),
	Sand              UMETA(DisplayName = "Seabed Sand"),
	Mud               UMETA(DisplayName = "Soft Mud / Silt"),
	Rubber            UMETA(DisplayName = "Anechoic Rubber Absorber"),
	Wood              UMETA(DisplayName = "Submerged Timber / Wreck"),
	KelpOrNet         UMETA(DisplayName = "Kelp / Fishing Net / Bio"),
	FishSwimBladder   UMETA(DisplayName = "Fish / Marine Life (Swim Bladder)"),
	Custom            UMETA(DisplayName = "Custom Physical Parameters"),
	Glass             UMETA(DisplayName = "Glass Wall")
};

/**
 * @brief PhysicalMaterial subclass carrying underwater acoustic & semantic properties.
 * Assign directly in any UE Material / Material Instance or Landscape Layer's Phys Material slot.
 */
UCLASS(BlueprintType, Blueprintable)
class UEACOUSTICBRIDGE_API UAcousticPhysicalMaterial : public UPhysicalMaterial
{
	GENERATED_BODY()

public:
	UAcousticPhysicalMaterial();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Textures")
	UTexture2D* AcousticNormalMap = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Textures")
	UTexture2D* AcousticRoughnessMap = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Textures")
	UTexture2D* AcousticImpedanceMap = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Textures")
	bool bAutoExtractFromVisualPBR = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Textures", meta = (ClampMin = "1"))
	int32 AcousticTextureMaxSize = 512;



	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic")
	EAcousticMaterialPreset Preset = EAcousticMaterialPreset::Concrete;

	/** Optional exact YAML key. Select a bulk, interface or backed structure. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic")
	FName CatalogKey = NAME_None;

	/** Acoustic impedance Z = rho * c in Rayls (kg/(m^2*s)), water ~ 1.5e6 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic", meta = (ClampMin = "10.0"))
	float AcousticImpedance = 9.0e6f;

	/** Longitudinal wave speed in meters per second. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic", meta = (ClampMin = "1.0"))
	float LongitudinalSpeedMps = 4000.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float SpecularWeight = 0.40f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float DiffuseWeight = 0.60f;

	/** Surface RMS micro-roughness in meters */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic", meta = (ClampMin = "0.0001"))
	float RoughnessRmsM = 0.015f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic", meta = (ClampMin = "0.001"))
	float CorrLengthM = 0.05f;

	/** Fractional absorption / transmission pass-through loss [0..1] */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float TransmissionLoss = 0.0f;

	/** Marks a free surface. The impedance contrast supplies the phase inversion. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic")
	bool bIsWaterAirInterface = false;

	/** Default semantic ground-truth ID for surfaces using this material */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic", meta = (ClampMin = "1"))
	int32 SemanticId = 100;

	UFUNCTION(BlueprintCallable, Category = "Acoustic")
	void ApplyPreset(EAcousticMaterialPreset InPreset);

	AcousticMaterialDesc ToAcousticMaterialDesc(uint32 AssignedMaterialId) const;

#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif
};
