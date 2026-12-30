#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "AcousticCatalog.h"
#include "AcousticWorldSubsystem.generated.h"

class USkeletalMeshComponent;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UAcousticPhysicalMaterial;

class UMaterialInterface;

struct FAcousticMaterialRegistry
{
	// The core indexes its material table by ID. Reserve all generated structure slots.
	static constexpr uint32 BuiltInCount = AcousticCatalog::Count;
	TMap<TWeakObjectPtr<const UAcousticPhysicalMaterial>, uint32> CustomMatIds;
	TMap<TPair<TWeakObjectPtr<const UAcousticPhysicalMaterial>, TWeakObjectPtr<UMaterialInterface>>, uint32> VisualMatIds;
	uint32 NextCustomMatId = BuiltInCount;

	void Reset()
	{
		CustomMatIds.Reset();
		VisualMatIds.Reset();
		NextCustomMatId = BuiltInCount;
	}
};

struct FSyncedInstanceRecord
{
	TWeakObjectPtr<USceneComponent> Component;
	uint32 InstanceId = 0;
	uint32 MeshId = 0;
	FTransform LastWorldTransform;
};

struct FSyncedDeformableRecord
{
	TWeakObjectPtr<USkeletalMeshComponent> SkelComp;
	uint32 MeshId = 0;
	uint32 InstanceId = 0;
	uint32 ExpectedNumVerts = 0;
	FTransform LastWorldTransform;
};

struct FSyncedCloudRecord
{
	TWeakObjectPtr<USceneComponent> Comp;
	uint32 CloudId = 0;
	float Density = 0.08f;
	float Attenuation = 0.45f;
};

UCLASS()
class UEACOUSTICBRIDGE_API UAcousticWorldSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Deinitialize() override;

	bool EnsureSceneInitialized(int32 CudaDeviceId, FString& OutError);
	bool SyncWorldGeometryIfNeeded(AActor* IgnoreOwner, bool bForceResync = false);
	bool ApplyWorldWaterEnvironmentIfPresent();
	void TickDynamicActors();

	bool SetEnvironment(const AcousticSSPProfile& Ssp, const AcousticWaterSurfaceDesc* Water = nullptr);
	bool SyncExternalWaterHeightfield(
		const float* HeightsM,
		uint32 Width,
		uint32 Height,
		const FVector2D& OriginAcM,
		const FVector2D& ExtentAcM,
		float MeanZM,
		double SimTimeSec);
	bool UpsertVolumeCloud(uint32 CloudId, const FVector& CenterAcousticM, float RadiusM, float Density, float Attenuation);
	bool CreateSensor(const AcousticSonarConfig& Cfg, AcousticSensorHandle& OutSensor, FString& OutError,
		const AcousticAdvancedPhysicsConfig* Profile = nullptr);
	bool UpdateSensorConfig(AcousticSensorHandle Sensor, const AcousticSonarConfig& Cfg);
	bool RenderPing(
		AcousticSensorHandle Sensor,
		const FTransform& SensorWorldTransform,
		const FVector& WorldLinearVelCm,
		const FVector& WorldAngularVelRad,
		double TimestampSec,
		AcousticRenderOutputs& InOutBuffers,
		FString& OutError,
		const AcousticMediumSnapshot* Medium = nullptr);
	void DestroySensor(AcousticSensorHandle Sensor);

private:
	void UpdateVisualVolumeCloud(uint32 CloudId, const FVector& CenterAcousticM, float RadiusM, float Density);

	AcousticSceneHandle SceneHandle = nullptr;
	bool bWorldGeometrySynced = false;
	uint32 NextMeshId = 1;
	uint64 LastSyncedFrame = 0;
	TArray<FSyncedInstanceRecord> DynamicRecords;
	TArray<FSyncedDeformableRecord> DeformableRecords;
	TArray<FSyncedCloudRecord> CloudRecords;
	FAcousticMaterialRegistry MaterialRegistry;
	TSet<TWeakObjectPtr<AActor>> IgnoredOwners;
	TWeakObjectPtr<AActor> VisualPlumeHostActor;
	TMap<uint32, TWeakObjectPtr<UInstancedStaticMeshComponent>> VisualPlumeISMs;
	TMap<uint32, TWeakObjectPtr<UMaterialInstanceDynamic>> VisualPlumeMids;
	AcousticSSPProfile CachedSsp{};
	TArray<float> CachedSspDepths;
	TArray<float> CachedSspSpeeds;
	bool bHasCachedSsp = false;
};
