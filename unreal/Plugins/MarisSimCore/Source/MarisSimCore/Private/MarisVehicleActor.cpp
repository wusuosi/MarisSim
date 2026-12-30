#include "MarisVehicleActor.h"
#include "Water/WaterRuntime.h"
#include "MarisRuntimeLoader.h"
#include "MarisSimCoreModule.h"
#include "MarisSensorComponent.h"
#include "MarisUnderwaterCamera.h"
#include "MarisOptiXFLSSonar.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonReader.h"
#include "UObject/ConstructorHelpers.h"

AMarisVehicleActor::AMarisVehicleActor()
{
	PrimaryActorTick.bCanEverTick = false;

	HullCollider = CreateDefaultSubobject<UBoxComponent>(TEXT("HullCollider"));
	HullCollider->SetBoxExtent(FVector(22.8f, 28.7f, 12.7f));
	HullCollider->SetCollisionProfileName(TEXT("BlockAllDynamic"));
	HullCollider->SetSimulatePhysics(true);
	HullCollider->SetEnableGravity(true);
	HullCollider->SetLinearDamping(0.0f);
	HullCollider->SetAngularDamping(0.0f);
	HullCollider->ComponentTags.Add(FName("AcousticIgnore"));
	SetRootComponent(HullCollider);

	HullMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("HullMesh"));
	HullMesh->SetupAttachment(HullCollider);
	HullMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	HullMesh->ComponentTags.Add(FName("AcousticIgnore"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeFinder.Succeeded())
	{
		HullMesh->SetStaticMesh(CubeFinder.Object);
		HullMesh->SetRelativeScale3D(FVector(0.456f, 0.574f, 0.254f));
	}

	LeftLedLight = CreateDefaultSubobject<USpotLightComponent>(TEXT("LeftLedLight"));
	LeftLedLight->SetupAttachment(HullCollider);
	LeftLedLight->SetRelativeLocation(FVector(24.0f, -12.0f, 4.0f));
	LeftLedLight->SetIntensityUnits(ELightUnits::Lumens);
	LeftLedLight->SetIntensity(0.0f);
	LeftLedLight->SetAttenuationRadius(1800.0f);
	LeftLedLight->SetOuterConeAngle(55.0f);
	LeftLedLight->SetInnerConeAngle(30.0f);
	LeftLedLight->SetLightColor(FLinearColor(0.82f, 0.96f, 1.0f));
	LeftLedLight->SetVisibility(false);
	LeftLedLight->SetVolumetricScatteringIntensity(60000.0f);
	LeftLedLight->SetCastVolumetricShadow(true);
	LeftLedLight->SetCastShadows(true);

	RightLedLight = CreateDefaultSubobject<USpotLightComponent>(TEXT("RightLedLight"));
	RightLedLight->SetupAttachment(HullCollider);
	RightLedLight->SetRelativeLocation(FVector(24.0f, 12.0f, 4.0f));
	RightLedLight->SetIntensityUnits(ELightUnits::Lumens);
	RightLedLight->SetIntensity(0.0f);
	RightLedLight->SetAttenuationRadius(1800.0f);
	RightLedLight->SetOuterConeAngle(55.0f);
	RightLedLight->SetInnerConeAngle(30.0f);
	RightLedLight->SetLightColor(FLinearColor(0.82f, 0.96f, 1.0f));
	RightLedLight->SetVisibility(false);
	RightLedLight->SetVolumetricScatteringIntensity(60000.0f);
	RightLedLight->SetCastVolumetricShadow(true);
	RightLedLight->SetCastShadows(true);

	Tags.Add(FName("AcousticIgnore"));
}

FVector AMarisVehicleActor::RhsMToUeCm(const FVector& RhsM)
{
	return FVector(RhsM.X * 100.0, -RhsM.Y * 100.0, RhsM.Z * 100.0);
}

FVector AMarisVehicleActor::UeCmToRhsM(const FVector& UeCm)
{
	return FVector(UeCm.X * 0.01, -UeCm.Y * 0.01, UeCm.Z * 0.01);
}

FQuat AMarisVehicleActor::RhsQuatToUeQuat(const FQuat& Q)
{
	return FQuat(-Q.X, Q.Y, -Q.Z, Q.W);
}

FQuat AMarisVehicleActor::UeQuatToRhsQuat(const FQuat& Q)
{
	return FQuat(-Q.X, Q.Y, -Q.Z, Q.W);
}

bool AMarisVehicleActor::InitVehicle(
	const FString& InAgentId,
	const FString& VehicleJsonStr,
	const TSharedPtr<FJsonObject>& SpawnCfg,
	MarisIpcServerHandle IpcServer,
	uint64 NoiseSeed)
{
	AgentId = InAgentId;
	const FMarisRuntimeApi& Api = FMarisRuntimeLoader::Get().Api();

	HydroHandle = Api.hydro_create_from_json(TCHAR_TO_UTF8(*VehicleJsonStr));
	if (!HydroHandle)
	{
		UE_LOG(LogMarisSim, Error, TEXT("Failed to create Fossen hydro handle for %s"), *AgentId);
		return false;
	}
	NoiseHandle = Api.sensor_noise_create(NoiseSeed);

	TSharedPtr<FJsonObject> VehObj;
	TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(VehicleJsonStr);
	if (FJsonSerializer::Deserialize(Reader, VehObj) && VehObj.IsValid())
	{
		VehObj->TryGetStringField(TEXT("name"), VehicleName);
		double MassKg = 11.5;
		if (VehObj->TryGetNumberField(TEXT("mass_kg"), MassKg))
		{
			HullCollider->SetMassOverrideInKg(NAME_None, static_cast<float>(MassKg), true);
		}
		const TArray<TSharedPtr<FJsonValue>>* ExtArr = nullptr;
		if (VehObj->TryGetArrayField(TEXT("box_half_extents_m"), ExtArr) && ExtArr->Num() >= 3)
		{
			const float Ex = static_cast<float>((*ExtArr)[0]->AsNumber() * 100.0);
			const float Ey = static_cast<float>((*ExtArr)[1]->AsNumber() * 100.0);
			const float Ez = static_cast<float>((*ExtArr)[2]->AsNumber() * 100.0);
			HullCollider->SetBoxExtent(FVector(Ex, Ey, Ez));
			HullMesh->SetRelativeScale3D(FVector(Ex / 50.0f, Ey / 50.0f, Ez / 50.0f));
		}
		const TArray<TSharedPtr<FJsonValue>>* ThrArr = nullptr;
		if (VehObj->TryGetArrayField(TEXT("thrusters"), ThrArr))
		{
			ThrusterCmds.SetNumZeroed(ThrArr->Num());
			for (const auto& Value : *ThrArr)
			{
				const auto& Thr = Value->AsObject();
				auto ReadVec = [&](const TCHAR* Key)
				{
					const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
					if (!Thr || !Thr->TryGetArrayField(Key, A) || A->Num()!=3) return FVector::ZeroVector;
					return FVector((*A)[0]->AsNumber(), -(*A)[1]->AsNumber(), (*A)[2]->AsNumber());
				};
				JetOffsetsCm.Add(ReadVec(TEXT("pos_m"))*100);
				JetAxes.Add(ReadVec(TEXT("dir")).GetSafeNormal());
				double Deadzone = 0;
				if (Thr) Thr->TryGetNumberField(TEXT("deadzone"), Deadzone);
				JetDeadzones.Add(Deadzone);
			}
		}
	}

	if (SpawnCfg.IsValid())
	{
		// Recorded sensor poses must not be displaced by contacts on a proxy hull.
		bool bKinematicReplay = false;
		if (SpawnCfg->TryGetBoolField(TEXT("kinematic_replay"), bKinematicReplay) && bKinematicReplay)
		{
			HullCollider->SetSimulatePhysics(false);
			HullCollider->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			HullMesh->SetVisibility(false);
		}
		const TArray<TSharedPtr<FJsonValue>>* PoseArr = nullptr;
		if (SpawnCfg->TryGetArrayField(TEXT("pose"), PoseArr) && PoseArr->Num() >= 6)
		{
			const FVector PosRhs((*PoseArr)[0]->AsNumber(), (*PoseArr)[1]->AsNumber(), (*PoseArr)[2]->AsNumber());
			SetPoseRhs(PosRhs, (*PoseArr)[3]->AsNumber(), (*PoseArr)[4]->AsNumber(), (*PoseArr)[5]->AsNumber());
		}

		const TArray<TSharedPtr<FJsonValue>>* SensorArr = nullptr;
		if (SpawnCfg->TryGetArrayField(TEXT("sensors"), SensorArr))
		{
			for (const TSharedPtr<FJsonValue>& Val : *SensorArr)
			{
				const TSharedPtr<FJsonObject>* SObj = nullptr;
				if (!Val->TryGetObject(SObj) || !SObj->IsValid()) continue;

				FString SType, SId;
				(*SObj)->TryGetStringField(TEXT("type"), SType);
				(*SObj)->TryGetStringField(TEXT("id"), SId);
				if (SId.IsEmpty()) SId = SType;

				UMarisSensorComponent* Comp = nullptr;
				if (SType.Equals(TEXT("UnderwaterCamera"), ESearchCase::IgnoreCase) || SType.Equals(TEXT("RGBCamera"), ESearchCase::IgnoreCase))
				{
					Comp = NewObject<UMarisUnderwaterCamera>(this, *FString::Printf(TEXT("Cam_%s"), *SId));
				}
				else if (SType.Equals(TEXT("OptiXFLSSonar"), ESearchCase::IgnoreCase) || SType.Equals(TEXT("OptiXImagingSonar"), ESearchCase::IgnoreCase))
				{
					Comp = NewObject<UMarisOptiXFLSSonar>(this, *FString::Printf(TEXT("Sonar_%s"), *SId));
				}
				if (!Comp) continue;

				Comp->AttachToComponent(HullCollider, FAttachmentTransformRules::KeepRelativeTransform);
				const TArray<TSharedPtr<FJsonValue>>* LocArr = nullptr;
				if ((*SObj)->TryGetArrayField(TEXT("offset_m"), LocArr) && LocArr->Num() >= 3)
				{
					const FVector OffRhs((*LocArr)[0]->AsNumber(), (*LocArr)[1]->AsNumber(), (*LocArr)[2]->AsNumber());
					Comp->SetRelativeLocation(RhsMToUeCm(OffRhs));
				}
				const TArray<TSharedPtr<FJsonValue>>* RotArr = nullptr;
				if ((*SObj)->TryGetArrayField(TEXT("rpy_deg"), RotArr) && RotArr->Num() >= 3)
				{
					const double RollR = FMath::DegreesToRadians((*RotArr)[0]->AsNumber());
					const double PitchR = FMath::DegreesToRadians((*RotArr)[1]->AsNumber());
					const double YawR = FMath::DegreesToRadians((*RotArr)[2]->AsNumber());
					const FQuat Qz(FVector::UnitZ(), YawR);
					const FQuat Qy(FVector::UnitY(), PitchR);
					const FQuat Qx(FVector::UnitX(), RollR);
					Comp->SetRelativeRotation(RhsQuatToUeQuat(Qz * Qy * Qx));
				}

				Comp->RegisterComponent();
				Comp->InitFromJson(AgentId, SId, *SObj, IpcServer);
				Sensors.Add(Comp);
			}
		}
	}
	return true;
}

void AMarisVehicleActor::SetPoseRhs(const FVector& PosRhsM, double RollDeg, double PitchDeg, double YawDeg)
{
	const double RollR = FMath::DegreesToRadians(RollDeg);
	const double PitchR = FMath::DegreesToRadians(PitchDeg);
	const double YawR = FMath::DegreesToRadians(YawDeg);
	const FQuat Qz(FVector::UnitZ(), YawR);
	const FQuat Qy(FVector::UnitY(), PitchR);
	const FQuat Qx(FVector::UnitX(), RollR);
	const FQuat UeQ = RhsQuatToUeQuat(Qz * Qy * Qx);

	if (HullCollider->IsSimulatingPhysics())
	{
		HullCollider->SetPhysicsLinearVelocity(FVector::ZeroVector);
		HullCollider->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
	}
	SetActorLocationAndRotation(RhsMToUeCm(PosRhsM), UeQ, false, nullptr, ETeleportType::TeleportPhysics);
	PrevVelRhsMps = FVector::ZeroVector;
	if (HydroHandle && FMarisRuntimeLoader::Get().IsLoaded())
	{
		FMarisRuntimeLoader::Get().Api().hydro_reset(HydroHandle);
	}
}

void AMarisVehicleActor::SetThrusters(const TArray<double>& Cmds)
{
	if (ThrusterCmds.Num() == 0)
	{
		ThrusterCmds = Cmds;
		return;
	}
	for (int32 i = 0; i < ThrusterCmds.Num(); ++i)
	{
		ThrusterCmds[i] = (i < Cmds.Num()) ? Cmds[i] : 0.0;
	}
}

void AMarisVehicleActor::SetLights(bool bEnabled, float IntensityLux, float OuterConeDeg)
{
	bLightsEnabled = bEnabled;
	CachedHudTelemetry.bLightsEnabled = bEnabled;
	const float Cone = FMath::Clamp(OuterConeDeg, 10.0f, 80.0f);
	const float EffIntensity = bEnabled ? FMath::Max(0.0f, IntensityLux) : 0.0f;
	for (USpotLightComponent* Light : { LeftLedLight.Get(), RightLedLight.Get() })
	{
		if (Light)
		{
			Light->SetOuterConeAngle(Cone);
			Light->SetInnerConeAngle(Cone * 0.55f);
			Light->SetIntensity(EffIntensity);
			Light->SetVisibility(bEnabled && EffIntensity > 0.0f);
			// Twin separated volumetric cones in turbid water; stronger beam feel when murky
			// Perceptual volumetric scale: a 1500 lm LED is physically negligible against the
			// pool light rig, so the fog-scattering multiplier is exaggerated to keep the beam
			// cone and lit marine snow readable (documented artistic scale, not physical lm).
			const float VolIntensity = FMath::Clamp(4000.0f * EffIntensity / 100.0f, 4000.0f, 400000.0f);
			Light->SetVolumetricScatteringIntensity(bEnabled ? VolIntensity : 0.0f);
		}
	}
}

void AMarisVehicleActor::SetOceanCurrentRhs(const FVector& CurrentRhsMps)
{
	OceanCurrentRhsMps = CurrentRhsMps;
}

void AMarisVehicleActor::GatherWaterInputs(MarisWater::Field& Field) const
{
	const FTransform WorldPose = GetActorTransform();
	float Power = 0;
	for (int32 I=0; I<JetAxes.Num() && I<ThrusterCmds.Num(); ++I)
	{
		const float Cmd = float(FMath::Clamp(ThrusterCmds[I], -1., 1.));
		if (FMath::Abs(Cmd)<=JetDeadzones[I] || JetAxes[I].IsNearlyZero()) continue;
		const FVector P = WorldPose.TransformPosition(JetOffsetsCm[I])*.01;
		const FVector V = WorldPose.TransformVectorNoScale(JetAxes[I])*(-Cmd*1.65);
		Field.jets.push_back({MarisWater::vec(P), MarisWater::vec(V), FMath::Abs(Cmd)});
		Power = FMath::Max(Power,FMath::Abs(Cmd));
	}
	for (const USpotLightComponent* L : {LeftLedLight.Get(), RightLedLight.Get()})
	{
		if (L && L->IsVisible() && L->Intensity>0)
			Field.lamps.push_back({MarisWater::vec(L->GetComponentLocation()*.01),
				MarisWater::vec(L->GetForwardVector()), FMath::Cos(FMath::DegreesToRadians(L->OuterConeAngle)),
				L->Intensity/12000.f});
	}
	if (Field.cfg.bed<=0) return;
	const FVector Start = GetActorLocation();
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(MarisWaterBed), false, this);
	if (GetWorld()->LineTraceSingleByChannel(Hit, Start, Start-FVector(0,0,160), ECC_Visibility, Params)
		&& Hit.ImpactNormal.Z>.5 && Hit.GetActor() && !Hit.GetActor()->IsA<AMarisVehicleActor>())
	{
		float Strength = FMath::Max(Power, FMath::Min(1.f,float(GetVelocity().Size()*.006)));
		float BedFactor = 0; // Untagged props and pool tiles do not emit mud.
		for (const FName Tag : {FName(TEXT("WaterTile")), FName(TEXT("WaterConcrete")), FName(TEXT("WaterSand")), FName(TEXT("WaterMud"))})
		{
			if (Hit.GetActor()->ActorHasTag(Tag) || (Hit.GetComponent() && Hit.GetComponent()->ComponentHasTag(Tag)))
			{
				BedFactor = Tag==TEXT("WaterTile") ? 0.f : Tag==TEXT("WaterConcrete") ? .12f : Tag==TEXT("WaterSand") ? .6f : 1.f;
				break;
			}
		}
		Field.beds.push_back({MarisWater::vec(Hit.ImpactPoint*.01), Strength*BedFactor*(1-float(Hit.Distance)/160)});
	}
}

void AMarisVehicleActor::StepPhysicsSubstep(double Dt)
{
	if (!HydroHandle || !HullCollider || !HullCollider->IsSimulatingPhysics() || !FMarisRuntimeLoader::Get().IsLoaded())
	{
		return;
	}
	const FVector PosRhs = UeCmToRhsM(GetActorLocation());
	const FQuat QuatRhs = UeQuatToRhsQuat(GetActorQuat());
	const FVector VelRhs = UeCmToRhsM(HullCollider->GetPhysicsLinearVelocity());
	const FVector AngUe = HullCollider->GetPhysicsAngularVelocityInRadians();
	const FVector AngRhs(-AngUe.X, AngUe.Y, -AngUe.Z);

	double State16[16] = {
		PosRhs.X, PosRhs.Y, PosRhs.Z,
		QuatRhs.X, QuatRhs.Y, QuatRhs.Z, QuatRhs.W,
		VelRhs.X, VelRhs.Y, VelRhs.Z,
		AngRhs.X, AngRhs.Y, AngRhs.Z,
		OceanCurrentRhsMps.X, OceanCurrentRhsMps.Y, OceanCurrentRhsMps.Z
	};
	double Wrench6[6] = {0};
	if (FMarisRuntimeLoader::Get().Api().hydro_compute_wrench(
		HydroHandle,
		State16,
		ThrusterCmds.GetData(),
		static_cast<uint32>(ThrusterCmds.Num()),
		Dt,
		Wrench6) == 0)
	{
		// Convert RHS force (N) -> UE force (kg*cm/s^2) and RHS torque (N*m) -> UE torque (kg*cm^2/s^2)
		const FVector ForceUe(Wrench6[0] * 100.0, -Wrench6[1] * 100.0, Wrench6[2] * 100.0);
		const FVector TorqueUe(-Wrench6[3] * 10000.0, Wrench6[4] * 10000.0, -Wrench6[5] * 10000.0);
		HullCollider->AddForce(ForceUe, NAME_None, false);
		HullCollider->AddTorqueInRadians(TorqueUe, NAME_None, false);
	}
}

void AMarisVehicleActor::CaptureSensorsAndSampleTelemetry(
	MarisIpcServerHandle IpcServer,
	uint64 SeqId,
	uint64 SimTimeNs,
	double Dt,
	double TurbidityBackscatter,
	TSharedPtr<FJsonObject>& OutTelemetryJson)
{
	for (UMarisSensorComponent* S : Sensors)
	{
		if (S)
		{
			S->CaptureToShm(IpcServer, SeqId, SimTimeNs);
		}
	}

	OutTelemetryJson = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> WaterSensors;
	for (UMarisSensorComponent* S : Sensors)
	{
		if (auto* Camera = Cast<UMarisUnderwaterCamera>(S);
			Camera && Camera->RequiresWaterView() && Camera->WaterSequence != SeqId)
		{
			OutTelemetryJson->SetStringField(TEXT("water_view_error"), Camera->SensorId);
		}
		if (S && S->WaterLayout && S->WaterSequence == SeqId)
		{
			if (!WaterSensors) WaterSensors = MakeShared<FJsonObject>();
			WaterSensors->SetObjectField(S->SensorId, S->WaterLayout);
		}
	}
	if (WaterSensors)
	{
		OutTelemetryJson->SetObjectField(TEXT("water_sensors"), WaterSensors);
		OutTelemetryJson->SetBoolField(TEXT("led_on"), bLightsEnabled);
		OutTelemetryJson->SetNumberField(TEXT("led_lumens_each"), LeftLedLight->Intensity);
		OutTelemetryJson->SetNumberField(TEXT("led_outer_cone_deg"), LeftLedLight->OuterConeAngle);
	}
	const FVector PosRhs = UeCmToRhsM(GetActorLocation());
	const FQuat QuatRhs = UeQuatToRhsQuat(GetActorQuat());
	const FVector VelWorldRhs = UeCmToRhsM(HullCollider->GetPhysicsLinearVelocity());
	const FVector AngUe = HullCollider->GetPhysicsAngularVelocityInRadians();
	const FVector AngWorldRhs(-AngUe.X, AngUe.Y, -AngUe.Z);

	const FVector AccelWorldRhs = (Dt > 1e-5) ? (VelWorldRhs - PrevVelRhsMps) / Dt : FVector::ZeroVector;
	PrevVelRhsMps = VelWorldRhs;

	const FVector SpecificForceWorld = AccelWorldRhs + FVector(0.0, 0.0, 9.80665);
	const FVector TrueAccelBody = QuatRhs.UnrotateVector(SpecificForceWorld);
	const FVector TrueGyroBody = QuatRhs.UnrotateVector(AngWorldRhs);
	const FVector TrueVelBody = QuatRhs.UnrotateVector(VelWorldRhs);

	auto MakeVec3Arr = [](const double V[3])
	{
		TArray<TSharedPtr<FJsonValue>> Arr;
		Arr.Add(MakeShared<FJsonValueNumber>(V[0]));
		Arr.Add(MakeShared<FJsonValueNumber>(V[1]));
		Arr.Add(MakeShared<FJsonValueNumber>(V[2]));
		return Arr;
	};

	// Ground truth pose
	TArray<TSharedPtr<FJsonValue>> PosArr = {
		MakeShared<FJsonValueNumber>(PosRhs.X),
		MakeShared<FJsonValueNumber>(PosRhs.Y),
		MakeShared<FJsonValueNumber>(PosRhs.Z)
	};
	TArray<TSharedPtr<FJsonValue>> QuatArr = {
		MakeShared<FJsonValueNumber>(QuatRhs.X),
		MakeShared<FJsonValueNumber>(QuatRhs.Y),
		MakeShared<FJsonValueNumber>(QuatRhs.Z),
		MakeShared<FJsonValueNumber>(QuatRhs.W)
	};
	TArray<TSharedPtr<FJsonValue>> VelArr = {
		MakeShared<FJsonValueNumber>(VelWorldRhs.X),
		MakeShared<FJsonValueNumber>(VelWorldRhs.Y),
		MakeShared<FJsonValueNumber>(VelWorldRhs.Z)
	};
	OutTelemetryJson->SetArrayField(TEXT("gt_pos_m"), PosArr);
	OutTelemetryJson->SetArrayField(TEXT("gt_quat_xyzw"), QuatArr);
	OutTelemetryJson->SetArrayField(TEXT("gt_vel_mps"), VelArr);

	const FRotator EulerGt = QuatRhs.Rotator();
	double HdgDeg = FMath::Fmod(-static_cast<double>(EulerGt.Yaw), 360.0);
	if (HdgDeg < 0.0) HdgDeg += 360.0;

	CachedHudTelemetry.AgentId = AgentId;
	CachedHudTelemetry.PositionRhsM = PosRhs;
	CachedHudTelemetry.DepthM = static_cast<float>(FMath::Max(0.0, -PosRhs.Z));
	CachedHudTelemetry.HeadingDeg = static_cast<float>(HdgDeg);
	CachedHudTelemetry.SpeedMps = static_cast<float>(VelWorldRhs.Size());
	CachedHudTelemetry.bLightsEnabled = bLightsEnabled;
	CachedHudTelemetry.SimStepIndex = static_cast<int64>(SeqId);
	CachedHudTelemetry.SimTimeSec = static_cast<double>(SimTimeNs) * 1e-9;
	if (UMarisOptiXFLSSonar* PrimarySonar = GetPrimarySonar())
	{
		CachedHudTelemetry.ActiveSonarMode = PrimarySonar->GetActiveModeString();
		CachedHudTelemetry.ActiveSonarRangeMaxM = PrimarySonar->GetRangeMaxM();
	}

	if (NoiseHandle && FMarisRuntimeLoader::Get().IsLoaded())
	{
		const FMarisRuntimeApi& Api = FMarisRuntimeLoader::Get().Api();

		// IMU
		double InA[3] = {TrueAccelBody.X, TrueAccelBody.Y, TrueAccelBody.Z};
		double InG[3] = {TrueGyroBody.X, TrueGyroBody.Y, TrueGyroBody.Z};
		double OutA[3] = {0}, OutG[3] = {0};
		Api.sensor_noise_imu(NoiseHandle, InA, InG, Dt, 0.015, 0.003, 0.0002, 0.00005, OutA, OutG);
		TSharedPtr<FJsonObject> ImuObj = MakeShared<FJsonObject>();
		ImuObj->SetArrayField(TEXT("accel_mps2"), MakeVec3Arr(OutA));
		ImuObj->SetArrayField(TEXT("gyro_rps"), MakeVec3Arr(OutG));
		OutTelemetryJson->SetObjectField(TEXT("imu"), ImuObj);

		// DVL (raycast downward altitude)
		double AltM = 3.0;
		if (UWorld* World = GetWorld())
		{
			FHitResult Hit;
			FCollisionQueryParams Params;
			Params.AddIgnoredActor(this);
			const FVector Start = GetActorLocation();
			const FVector End = Start - FVector(0.0, 0.0, 6000.0);
			if (World->LineTraceSingleByChannel(Hit, Start, End, ECC_Visibility, Params))
			{
				AltM = static_cast<double>(Hit.Distance) * 0.01;
			}
			else
			{
				AltM = 60.0;
			}
		}
		const FRotator Euler = QuatRhs.Rotator();
		double InV[3] = {TrueVelBody.X, TrueVelBody.Y, TrueVelBody.Z};
		double OutV[3] = {0}, OutAlt = -1.0;
		int32 DvlValid = 0;
		Api.sensor_noise_dvl(
			NoiseHandle, InV, AltM,
			FMath::DegreesToRadians(Euler.Roll), FMath::DegreesToRadians(Euler.Pitch),
			TurbidityBackscatter, 45.0, 0.008, OutV, &OutAlt, &DvlValid);
		TSharedPtr<FJsonObject> DvlObj = MakeShared<FJsonObject>();
		DvlObj->SetArrayField(TEXT("vel_body_mps"), MakeVec3Arr(OutV));
		DvlObj->SetNumberField(TEXT("altitude_m"), OutAlt);
		DvlObj->SetBoolField(TEXT("valid"), DvlValid != 0);
		OutTelemetryJson->SetObjectField(TEXT("dvl"), DvlObj);

		// Depth (Bar30)
		double OutDepth = 0.0;
		Api.sensor_noise_depth(NoiseHandle, FMath::Max(0.0, -PosRhs.Z), 0.012, &OutDepth);
		TSharedPtr<FJsonObject> DepthObj = MakeShared<FJsonObject>();
		DepthObj->SetNumberField(TEXT("depth_m"), OutDepth);
		OutTelemetryJson->SetObjectField(TEXT("depth"), DepthObj);

		CachedHudTelemetry.DepthM = static_cast<float>(OutDepth);
		CachedHudTelemetry.AltitudeM = static_cast<float>((DvlValid != 0 && OutAlt >= 0.0) ? OutAlt : AltM);
		CachedHudTelemetry.bDvlLocked = (DvlValid != 0);

		// USBL (~every 10 ticks when Dt~0.02s => ~5Hz or configurable)
		++UsblTickCounter;
		if ((UsblTickCounter % 5u) == 1u)
		{
			double InP[3] = {PosRhs.X, PosRhs.Y, PosRhs.Z};
			double OutP[3] = {0};
			int32 UsblValid = 0;
			Api.sensor_noise_usbl(NoiseHandle, InP, 0.25, 0.02, 0.01, 1.5, OutP, &UsblValid);
			TSharedPtr<FJsonObject> UsblObj = MakeShared<FJsonObject>();
			UsblObj->SetArrayField(TEXT("pos_m"), MakeVec3Arr(OutP));
			UsblObj->SetBoolField(TEXT("valid"), UsblValid != 0);
			OutTelemetryJson->SetObjectField(TEXT("usbl"), UsblObj);
		}
	}
}

UMarisSensorComponent* AMarisVehicleActor::FindSensor(const FString& SensorId) const
{
	for (UMarisSensorComponent* S : Sensors)
	{
		if (S && S->SensorId.Equals(SensorId, ESearchCase::IgnoreCase))
		{
			return S;
		}
	}
	return nullptr;
}

UMarisOptiXFLSSonar* AMarisVehicleActor::GetPrimarySonar() const
{
	for (UMarisSensorComponent* S : Sensors)
	{
		if (UMarisOptiXFLSSonar* Sonar = Cast<UMarisOptiXFLSSonar>(S))
		{
			return Sonar;
		}
	}
	return nullptr;
}

void AMarisVehicleActor::ShutdownVehicle()
{
	for (UMarisSensorComponent* S : Sensors)
	{
		if (S)
		{
			S->ShutdownSensor();
		}
	}
	Sensors.Empty();
	if (FMarisRuntimeLoader::Get().IsLoaded())
	{
		const FMarisRuntimeApi& Api = FMarisRuntimeLoader::Get().Api();
		if (HydroHandle)
		{
			Api.hydro_destroy(HydroHandle);
			HydroHandle = nullptr;
		}
		if (NoiseHandle)
		{
			Api.sensor_noise_destroy(NoiseHandle);
			NoiseHandle = nullptr;
		}
	}
}

void AMarisVehicleActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ShutdownVehicle();
	Super::EndPlay(EndPlayReason);
}
