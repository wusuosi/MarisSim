#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AcousticWaterEnvironment.generated.h"

class AExponentialHeightFog;
class APostProcessVolume;
class AStaticMeshActor;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;

UENUM(BlueprintType)
enum class EAcousticWaterClarityPreset : uint8
{
	PoolClear     UMETA(DisplayName = "Clear Indoor Tank / Pool"),
	OpenOcean     UMETA(DisplayName = "Clear Open Ocean"),
	CoastalHarbor UMETA(DisplayName = "Coastal Harbor / Reef"),
	TurbidEstuary UMETA(DisplayName = "Turbid River / Estuary"),
	SiltStorm     UMETA(DisplayName = "Heavy Silt Plume / Storm"),
	Custom        UMETA(DisplayName = "Custom Water Physics")
};

USTRUCT(BlueprintType)
struct FAcousticSSPSample
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|SSP", meta = (ClampMin = "0.0"))
	float DepthM = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|SSP", meta = (ClampMin = "1000.0", ClampMax = "1800.0"))
	float SoundSpeedMps = 1500.0f;
};

/**
 * @brief Single source of truth for underwater medium properties.
 * Drives UE optical visibility/scatter (HeightFog / Blueprints) and OptiX acoustic SSP,
 * absorption, volume turbidity reverberation, and dynamic Gerstner water surface waves together.
 */
UCLASS(BlueprintType, Blueprintable)
class UEACOUSTICBRIDGE_API AAcousticWaterEnvironment : public AActor
{
	GENERATED_BODY()

public:
	AAcousticWaterEnvironment();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Preset")
	EAcousticWaterClarityPreset ClarityPreset = EAcousticWaterClarityPreset::CoastalHarbor;

	/** Free-surface Z height in UE world centimeters (0 cm = sea level) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Hydrology")
	float WaterSurfaceZCm = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Hydrology", meta = (ClampMin = "-2.0", ClampMax = "40.0"))
	float TemperatureC = 15.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Hydrology", meta = (ClampMin = "0.0", ClampMax = "45.0"))
	float SalinityPsu = 35.0f;

	/** Wenz ambient sea state [0..6] */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Hydrology", meta = (ClampMin = "0.0", ClampMax = "6.0"))
	float SeaState = 2.0f;

	/** Piecewise-linear sound speed profile c(z); empty uses Mackenzie c(T,S,z) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|SSP")
	TArray<FAcousticSSPSample> SSPProfile;

	/** Optical underwater visibility range in meters (drives ExponentialHeightFog extinction) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility", meta = (ClampMin = "0.5", ClampMax = "80.0"))
	float OpticalVisibilityM = 9.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility")
	FLinearColor WaterScatterColor = FLinearColor(0.03f, 0.16f, 0.20f, 1.0f);

	/** Beer-Lambert spectral extinction (1/m) for R, G, B channels (red absorbs fastest underwater) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility")
	FLinearColor ExtinctionRGB = FLinearColor(0.42f, 0.19f, 0.22f, 1.0f);

	/** Akkaynak-Treibitz backscatter coefficient beta_B (1/m), typically < beta_D per channel */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility")
	FLinearColor BackscatterCoeffRGB = FLinearColor(0.20f, 0.10f, 0.12f, 1.0f);

	/** Forward-scattering optical thickness scale driving the depth-aware PSF blur (rises with turbidity) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float ForwardScatterStrength = 0.35f;

	/** Extinction scale for the volumetric fog scattering channel (skylight shafts / LED cones) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility", meta = (ClampMin = "0.0", ClampMax = "6.0"))
	float VolumetricExtinctionScale = 0.9f;

	/** Downwelling diffuse attenuation Kd (1/m) modulating background brightness & caustics vs depth */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float KdDownwelling = 0.18f;

	/** Dome-port radial chromatic aberration strength (0 disables) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Lens", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float ChromaticAberrationStrength = 0.35f;

	/** Dome-port vignette strength (0 disables) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Lens", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float VignetteStrength = 0.22f;

	/** High-ISO shadow grain strength (0 disables) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Lens", meta = (ClampMin = "0.0", ClampMax = "0.1"))
	float SensorNoiseStrength = 0.010f;

	/** Route extinction through the volumetric fog scattering channel instead of distant height fog */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility")
	bool bEnableVolumetricFog = true;

	/** Optional optical surface material (e.g. M_UnderwaterSurface) applied to actors tagged "AcousticWater" */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|WaterSurface")
	TObjectPtr<UMaterialInterface> SurfaceMaterialOverride = nullptr;

	/** Optical-only fallback surface spawned when the level has no "AcousticWater"-tagged plane */
	UPROPERTY(Transient)
	TObjectPtr<AStaticMeshActor> OpticalSurfaceActor = nullptr;
	bool bFixtureLightsNeutralized = false;

	/** Forward-light backscatter haze veil in turbid water [0..1] */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float BackscatterVeilStrength = 0.22f;

	/** Subtle animated underwater caustic shimmer strength [0..1] */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float CausticsStrength = 0.10f;

	/** Suspended particulate / silt concentration in mg/L (couples optical & acoustic backscatter) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Particles", meta = (ClampMin = "0.0", ClampMax = "500.0"))
	float SuspendedSedimentMgL = 12.0f;

	/** Optional direct acoustic turbidity override (>= 0 disables sediment auto-mapping) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|Particles")
	float AcousticTurbidityOverride = -1.0f;

	/** Standardized density scalar [0..1] for Blueprint camera-following Niagara Marine Snow */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Particles", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float MarineSnowDensity = 0.30f;

	/** Enables procedural dynamic Gerstner water-air interface in OptiX */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|WaterSurface")
	bool bEnableDynamicWaveSurface = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|WaterSurface", meta = (ClampMin = "0.0", ClampMax = "4.0"))
	float WaveAmplitudeM = 0.12f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|WaterSurface", meta = (ClampMin = "0.0", ClampMax = "30.0"))
	float WaveWindSpeedMps = 3.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|WaterSurface")
	FVector2D WaveDomainExtentM = FVector2D(120.0f, 120.0f);

	/** If true, includes non-colliding underwater StaticMeshes in acoustic scene extraction */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Acoustic|SceneExtraction")
	bool bIncludeNoCollisionStaticMeshes = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility")
	bool bDriveSceneHeightFog = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility")
	bool bDrivePostProcessVolume = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Particles")
	bool bEnableMarineSnow = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility")
	TObjectPtr<AExponentialHeightFog> TargetHeightFog = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Optical|Visibility")
	TObjectPtr<APostProcessVolume> TargetPostProcessVolume = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> UnderwaterPPMid = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> MarineSnowISM = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> MarineSnowMid = nullptr;

	int32 BoundCaptureCount = 0;
	int32 OpticalWarmupTicksRemaining = 12;

	UFUNCTION(BlueprintCallable, Category = "Acoustic|Water")
	void ApplyClarityPreset(EAcousticWaterClarityPreset InPreset);

	UFUNCTION(BlueprintPure, Category = "Acoustic|Water")
	float ComputeAcousticTurbidity() const;

	UFUNCTION(BlueprintPure, Category = "Acoustic|Water")
	float ComputeOpticalFogDensity() const;

	UFUNCTION(BlueprintCallable, Category = "Optical|Water")
	void ApplyOpticalParameters();

	void UpdateMarineSnow(double SimTimeSec);

	UFUNCTION(BlueprintCallable, Category = "Acoustic|Water")
	bool ApplyEnvironmentToWorld(double SimTimeSec = 0.0);

#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif
};
