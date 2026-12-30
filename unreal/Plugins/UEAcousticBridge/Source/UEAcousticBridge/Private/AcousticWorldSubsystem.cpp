#include "AcousticWorldSubsystem.h"
#include "AcousticCoreLoader.h"
#include "AcousticWaterEnvironment.h"
#include "UEAcousticBridgeModule.h"
#include "Adapters/UEAcousticCoords.h"
#include "Adapters/UEMeshExtractorAdapter.h"
#include "Adapters/UEDynamicSyncAdapter.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"

void UAcousticWorldSubsystem::Deinitialize()
{
	DynamicRecords.Reset();
	DeformableRecords.Reset();
	CloudRecords.Reset();
	MaterialRegistry.Reset();
	IgnoredOwners.Reset();
	VisualPlumeISMs.Reset();
	VisualPlumeMids.Reset();
	VisualPlumeHostActor.Reset();
	if (SceneHandle && FAcousticCoreLoader::Get().IsLoaded())
	{
		FAcousticCoreLoader::Get().GetApi().destroy_scene(SceneHandle);
	}
	SceneHandle = nullptr;
	bWorldGeometrySynced = false;
	Super::Deinitialize();
}

bool UAcousticWorldSubsystem::EnsureSceneInitialized(int32 CudaDeviceId, FString& OutError)
{
	if (!FAcousticCoreLoader::Get().EnsureLoaded(OutError))
	{
		return false;
	}
	if (SceneHandle)
	{
		return true;
	}

	const FAcousticCoreAPI& Api = FAcousticCoreLoader::Get().GetApi();
	const int Rc = Api.create_scene(CudaDeviceId, &SceneHandle);
	if (Rc != 0 || !SceneHandle)
	{
		OutError = FString::Printf(TEXT("acoustic_create_scene_v2 failed (%d): %s"),
			Rc, *FAcousticCoreLoader::Get().GetLastErrorString());
		SceneHandle = nullptr;
		return false;
	}

	if (!FUEMeshExtractorAdapter::RegisterDefaultMaterials(Api, SceneHandle))
	{
		OutError = FAcousticCoreLoader::Get().GetLastErrorString();
		Api.destroy_scene(SceneHandle);
		SceneHandle = nullptr;
		return false;
	}
	UE_LOG(LogUEAcousticBridge, Log, TEXT("Initialized OptiX acoustic scene on CUDA device %d."), CudaDeviceId);
	return true;
}

bool UAcousticWorldSubsystem::SyncWorldGeometryIfNeeded(AActor* IgnoreOwner, bool bForceResync)
{
	if (!SceneHandle || !FAcousticCoreLoader::Get().IsLoaded())
	{
		return false;
	}
	if (IgnoreOwner)
	{
		IgnoredOwners.Add(IgnoreOwner);
	}
	if (bWorldGeometrySynced && !bForceResync)
	{
		return true;
	}

	bool bIncludeNoCollisionStatic = false;
	if (UWorld* World = GetWorld())
	{
		if (TActorIterator<AAcousticWaterEnvironment> It(World); It)
		{
			bIncludeNoCollisionStatic = It->bIncludeNoCollisionStaticMeshes;
		}
	}

	const FAcousticCoreAPI& Api = FAcousticCoreLoader::Get().GetApi();
	const bool bOk = FUEMeshExtractorAdapter::ExtractAndUploadWorld(
		GetWorld(), Api, SceneHandle, IgnoreOwner, MaterialRegistry,
		DynamicRecords, DeformableRecords, CloudRecords, NextMeshId, bIncludeNoCollisionStatic);
	bWorldGeometrySynced = bOk;
	return bOk;
}

bool UAcousticWorldSubsystem::ApplyWorldWaterEnvironmentIfPresent()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}
	if (TActorIterator<AAcousticWaterEnvironment> It(World); It)
	{
		if (AAcousticWaterEnvironment* Env = *It)
		{
			return Env->ApplyEnvironmentToWorld(World->GetTimeSeconds());
		}
	}
	return false;
}

void UAcousticWorldSubsystem::TickDynamicActors()
{
	if (!SceneHandle || !FAcousticCoreLoader::Get().IsLoaded())
	{
		return;
	}
	const uint64 FrameNum = GFrameCounter;
	if (FrameNum == LastSyncedFrame && FrameNum != 0)
	{
		return;
	}
	LastSyncedFrame = FrameNum;
	const FAcousticCoreAPI& Api = FAcousticCoreLoader::Get().GetApi();
	FUEDynamicSyncAdapter::SyncMovedInstances(Api, SceneHandle, DynamicRecords);
	FUEDynamicSyncAdapter::SyncDeformableMeshes(Api, SceneHandle, DeformableRecords);
	FUEDynamicSyncAdapter::SyncVolumeClouds(Api, SceneHandle, CloudRecords);
}

bool UAcousticWorldSubsystem::SetEnvironment(const AcousticSSPProfile& Ssp, const AcousticWaterSurfaceDesc* Water)
{
	if (!SceneHandle || !FAcousticCoreLoader::Get().IsLoaded())
	{
		return false;
	}
	// Never cache a rejected descriptor or a borrowed snapshot pointer.
	if (FAcousticCoreLoader::Get().GetApi().set_environment(SceneHandle, &Ssp, Water) != 0)
	{
		return false;
	}
	CachedSsp = Ssp;
	CachedSsp.medium = nullptr;
	CachedSspDepths.Reset();
	CachedSspSpeeds.Reset();
	if (Ssp.num_samples && Ssp.sound_speeds_mps)
	{
		if (Ssp.depths_m) CachedSspDepths.Append(Ssp.depths_m, Ssp.num_samples);
		CachedSspSpeeds.Append(Ssp.sound_speeds_mps, Ssp.num_samples);
		CachedSsp.depths_m = Ssp.depths_m ? CachedSspDepths.GetData() : nullptr;
		CachedSsp.sound_speeds_mps = CachedSspSpeeds.GetData();
	}
	else
	{
		CachedSsp.depths_m = nullptr;
		CachedSsp.sound_speeds_mps = nullptr;
		CachedSsp.num_samples = 0;
	}
	bHasCachedSsp = true;
	return true;
}

bool UAcousticWorldSubsystem::SyncExternalWaterHeightfield(
	const float* HeightsM,
	uint32 Width,
	uint32 Height,
	const FVector2D& OriginAcM,
	const FVector2D& ExtentAcM,
	float MeanZM,
	double SimTimeSec)
{
	if (!SceneHandle || !FAcousticCoreLoader::Get().IsLoaded() || !HeightsM || Width < 2 || Height < 2)
	{
		return false;
	}

	if (!bHasCachedSsp)
	{
		CachedSsp = AcousticSSPProfile{};
		CachedSsp.temperature_c = 15.0f;
		CachedSsp.salinity_psu = 35.0f;
		CachedSsp.turbidity_backscatter = 0.002f;
		CachedSsp.sea_state = 2.0f;
		bHasCachedSsp = true;
	}

	AcousticWaterSurfaceDesc Water{};
	Water.enabled = 1u;
	Water.mean_z_m = MeanZM;
	Water.heightfield_data = HeightsM;
	Water.hf_width = Width;
	Water.hf_height = Height;
	Water.hf_world_origin_xy[0] = static_cast<float>(OriginAcM.X);
	Water.hf_world_origin_xy[1] = static_cast<float>(OriginAcM.Y);
	Water.hf_world_extent_xy[0] = FMath::Max(1.0f, static_cast<float>(ExtentAcM.X));
	Water.hf_world_extent_xy[1] = FMath::Max(1.0f, static_cast<float>(ExtentAcM.Y));
	Water.sim_time_sec = SimTimeSec;

	return FAcousticCoreLoader::Get().GetApi().set_environment(SceneHandle, &CachedSsp, &Water) == 0;
}

bool UAcousticWorldSubsystem::UpsertVolumeCloud(
	uint32 CloudId,
	const FVector& CenterAcousticM,
	float RadiusM,
	float Density,
	float Attenuation)
{
	if (!SceneHandle || !FAcousticCoreLoader::Get().IsLoaded())
	{
		return false;
	}
	const FAcousticCoreAPI& Api = FAcousticCoreLoader::Get().GetApi();
	if (!Api.update_volume_clouds)
	{
		return false;
	}

	if (RadiusM <= 0.0f || Density <= 0.0f)
	{
		AcousticVolumeCloudDesc ClearDesc{};
		ClearDesc.cloud_id = CloudId;
		ClearDesc.num_spheres = 0;
		UpdateVisualVolumeCloud(CloudId, CenterAcousticM, 0.0f, 0.0f);
		return Api.update_volume_clouds(SceneHandle, &ClearDesc, 1) == 0;
	}

	float Sphere4[4] = {
		static_cast<float>(CenterAcousticM.X),
		static_cast<float>(CenterAcousticM.Y),
		static_cast<float>(CenterAcousticM.Z),
		FMath::Max(0.05f, RadiusM)
	};
	AcousticVolumeCloudDesc Desc{};
	Desc.cloud_id = CloudId;
	Desc.centers_xyz_radius = Sphere4;
	Desc.backscatter_density = &Density;
	Desc.attenuation_coeff = &Attenuation;
	Desc.num_spheres = 1;
	UpdateVisualVolumeCloud(CloudId, CenterAcousticM, RadiusM, Density);
	return Api.update_volume_clouds(SceneHandle, &Desc, 1) == 0;
}

void UAcousticWorldSubsystem::UpdateVisualVolumeCloud(
	uint32 CloudId,
	const FVector& CenterAcousticM,
	float RadiusM,
	float Density)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	UInstancedStaticMeshComponent* ISM = nullptr;
	if (TWeakObjectPtr<UInstancedStaticMeshComponent>* Found = VisualPlumeISMs.Find(CloudId))
	{
		ISM = Found->Get();
	}

	if (RadiusM <= 0.0f || Density <= 0.0f)
	{
		if (ISM)
		{
			ISM->ClearInstances();
			ISM->SetVisibility(false);
		}
		return;
	}

	AActor* Host = VisualPlumeHostActor.Get();
	if (!Host)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Host = World->SpawnActor<AActor>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
		if (Host)
		{
			USceneComponent* Root = NewObject<USceneComponent>(Host, TEXT("PlumeHostRoot"));
			Host->SetRootComponent(Root);
			Root->RegisterComponent();
			Host->Tags.AddUnique(TEXT("AcousticIgnore"));
			VisualPlumeHostActor = Host;
		}
	}
	if (!Host)
	{
		return;
	}

	if (!ISM)
	{
		const FName CompName(*FString::Printf(TEXT("VisualPlumeISM_%u"), CloudId));
		ISM = NewObject<UInstancedStaticMeshComponent>(Host, CompName);
		if (!ISM)
		{
			return;
		}
		ISM->SetupAttachment(Host->GetRootComponent());
		ISM->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ISM->SetCastShadow(false);
		ISM->ComponentTags.AddUnique(TEXT("AcousticIgnore"));
		if (UStaticMesh* SphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere")))
		{
			ISM->SetStaticMesh(SphereMesh);
		}
		ISM->RegisterComponent();
		VisualPlumeISMs.Add(CloudId, ISM);
	}

	UMaterialInstanceDynamic* Mid = nullptr;
	if (TWeakObjectPtr<UMaterialInstanceDynamic>* FoundMid = VisualPlumeMids.Find(CloudId))
	{
		Mid = FoundMid->Get();
	}
	if (!Mid)
	{
		UMaterialInterface* BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/UEAcousticBridge/Materials/M_UnderwaterParticle.M_UnderwaterParticle"));
		if (!BaseMat)
		{
			BaseMat = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		}
		if (BaseMat)
		{
			Mid = UMaterialInstanceDynamic::Create(BaseMat, Host);
			ISM->SetMaterial(0, Mid);
			VisualPlumeMids.Add(CloudId, Mid);
		}
	}

	if (Mid)
	{
		const bool bIsBubbleCloud = (CloudId == 9002u);
		const FLinearColor CloudColor = bIsBubbleCloud
			? FLinearColor(0.22f, 0.30f, 0.36f, 1.0f)
			: FLinearColor(0.11f, 0.09f, 0.045f, 1.0f);
		Mid->SetVectorParameterValue(TEXT("ParticleColor"), CloudColor);
		Mid->SetVectorParameterValue(TEXT("Color"), CloudColor);
		Mid->SetScalarParameterValue(TEXT("Opacity"), FMath::Clamp(Density * 1.15f, 0.14f, 0.42f));
	}

	// Convert Acoustic right-handed meters -> UE left-handed centimeters
	const FVector CenterCm(CenterAcousticM.X * 100.0, -CenterAcousticM.Y * 100.0, CenterAcousticM.Z * 100.0);
	const float RadiusCm = RadiusM * 100.0f;

	ISM->ClearInstances();
	ISM->SetVisibility(true);
	constexpr int32 kNumPuffs = 24;
	TArray<FTransform> PuffTransforms;
	PuffTransforms.Reserve(kNumPuffs);
	for (int32 i = 0; i < kNumPuffs; ++i)
	{
		const uint32 H1 = HashCombine(CloudId, static_cast<uint32>(i * 73 + 17));
		const uint32 H2 = HashCombine(H1, 0x27D4EB2Du);
		const uint32 H3 = HashCombine(H2, 0x165667B1u);
		const float Rx = (static_cast<float>(H1 & 0xFFFFu) / 32767.5f) - 1.0f;
		const float Ry = (static_cast<float>(H2 & 0xFFFFu) / 32767.5f) - 1.0f;
		const float Rz = (static_cast<float>(H3 & 0xFFFFu) / 32767.5f) - 1.0f;
		FVector Dir(Rx, Ry, Rz);
		if (!Dir.Normalize())
		{
			Dir = FVector(1.0, 0.0, 0.0);
		}
		const float RadialFrac = 0.20f + 0.65f * (static_cast<float>((H3 >> 16) & 0xFFFFu) / 65535.0f);
		const FVector Loc = CenterCm + Dir * (RadiusCm * RadialFrac);
		const float PuffScale = FMath::Max(0.15f, RadiusM * (0.42f + 0.30f * (1.0f - RadialFrac)));
		PuffTransforms.Add(FTransform(FRotator::ZeroRotator, Loc, FVector(PuffScale)));
	}
	ISM->AddInstances(PuffTransforms, /*bShouldReturnIndices=*/false, /*bWorldSpace=*/true);
}

bool UAcousticWorldSubsystem::CreateSensor(const AcousticSonarConfig& Cfg, AcousticSensorHandle& OutSensor, FString& OutError,
	const AcousticAdvancedPhysicsConfig* Profile)
{
	if (!SceneHandle || !FAcousticCoreLoader::Get().IsLoaded())
	{
		OutError = TEXT("AcousticScene is not initialized");
		return false;
	}
	const FAcousticCoreAPI& Api = FAcousticCoreLoader::Get().GetApi();
	if (Profile && !Api.set_advanced_physics)
	{
		OutError = TEXT("This acoustic core cannot load the requested sensor profile");
		return false;
	}
	const int Rc = Api.create_sensor(SceneHandle, &Cfg, &OutSensor);
	if (Rc != 0 || !OutSensor)
	{
		OutError = FString::Printf(TEXT("acoustic_create_sensor failed (%d): %s"),
			Rc, *FAcousticCoreLoader::Get().GetLastErrorString());
		OutSensor = nullptr;
		return false;
	}
	if (Profile && Api.set_advanced_physics(OutSensor, Profile) != 0)
	{
		OutError = TEXT("acoustic_set_advanced_physics rejected the sensor profile");
		Api.destroy_sensor(OutSensor);
		OutSensor = nullptr;
		return false;
	}
	return true;
}

bool UAcousticWorldSubsystem::UpdateSensorConfig(AcousticSensorHandle Sensor, const AcousticSonarConfig& Cfg)
{
	if (!Sensor || !FAcousticCoreLoader::Get().IsLoaded())
	{
		return false;
	}
	return FAcousticCoreLoader::Get().GetApi().update_sensor_config(Sensor, &Cfg) == 0;
}

bool UAcousticWorldSubsystem::RenderPing(
	AcousticSensorHandle Sensor,
	const FTransform& SensorWorldTransform,
	const FVector& WorldLinearVelCm,
	const FVector& WorldAngularVelRad,
	double TimestampSec,
	AcousticRenderOutputs& InOutBuffers,
	FString& OutError,
	const AcousticMediumSnapshot* Medium)
{
	if (!Sensor || !FAcousticCoreLoader::Get().IsLoaded())
	{
		OutError = TEXT("Sensor or AcousticCore is not loaded");
		return false;
	}

	AcousticPoseMotion Pose{};
	UEAcousticCoords::TransformToAcousticRowMajor4x4(SensorWorldTransform, Pose.transform_4x4);
	UEAcousticCoords::LinearVelCmToAcousticM(WorldLinearVelCm, Pose.linear_vel_mps);
	UEAcousticCoords::AngularVelWorldToSensorLocalAcoustic(SensorWorldTransform, WorldAngularVelRad, Pose.angular_vel_radps);
	Pose.timestamp_sec = TimestampSec;

	// Install after any heightfield/SSP update and before every ping.
	// Never cache the borrowed spectrum pointers. A null snapshot restores
	// the legacy environment for a sensor without a physical session.
	if (bHasCachedSsp)
	{
		AcousticSSPProfile Current = CachedSsp;
		Current.medium = Medium;
		if (FAcousticCoreLoader::Get().GetApi().set_environment(SceneHandle, &Current, nullptr) != 0)
		{
			OutError = FAcousticCoreLoader::Get().GetLastErrorString();
			return false;
		}
	}
	else if (Medium)
	{
		OutError = TEXT("No SSP for medium snapshot");
		return false;
	}
	const int Rc = FAcousticCoreLoader::Get().GetApi().render_ping(Sensor, &Pose, &InOutBuffers);
	if (Rc != 0)
	{
		OutError = FString::Printf(TEXT("acoustic_render_ping failed (%d): %s"),
			Rc, *FAcousticCoreLoader::Get().GetLastErrorString());
		return false;
	}
	return true;
}

void UAcousticWorldSubsystem::DestroySensor(AcousticSensorHandle Sensor)
{
	if (Sensor && FAcousticCoreLoader::Get().IsLoaded())
	{
		FAcousticCoreLoader::Get().GetApi().destroy_sensor(Sensor);
	}
}
