#include "MarisSimSubsystem.h"
#include "Water/WaterRuntime.h"
#include "MarisWaterSubsystem.h"
#include "Engine/GameViewportClient.h"
#include "AcousticWaterEnvironment.h"
#include "AcousticWorldSubsystem.h"
#include "MarisIpcGameInstanceSubsystem.h"
#include "MarisOptiXFLSSonar.h"
#include "MarisRuntimeLoader.h"
#include "MarisSensorComponent.h"
#include "MarisUnderwaterCamera.h"
#include "MarisSimCoreModule.h"
#include "MarisVehicleActor.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Interfaces/IPluginManager.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
EAcousticWaterClarityPreset ParseClarityPreset(const FString& Name)
{
	if (Name.Equals(TEXT("PoolClear"), ESearchCase::IgnoreCase)) return EAcousticWaterClarityPreset::PoolClear;
	if (Name.Equals(TEXT("OpenOcean"), ESearchCase::IgnoreCase)) return EAcousticWaterClarityPreset::OpenOcean;
	if (Name.Equals(TEXT("CoastalHarbor"), ESearchCase::IgnoreCase)) return EAcousticWaterClarityPreset::CoastalHarbor;
	if (Name.Equals(TEXT("TurbidEstuary"), ESearchCase::IgnoreCase)) return EAcousticWaterClarityPreset::TurbidEstuary;
	if (Name.Equals(TEXT("SiltStorm"), ESearchCase::IgnoreCase)) return EAcousticWaterClarityPreset::SiltStorm;
	return EAcousticWaterClarityPreset::Custom;
}

FString ClarityPresetToString(EAcousticWaterClarityPreset Preset)
{
	switch (Preset)
	{
	case EAcousticWaterClarityPreset::PoolClear: return TEXT("PoolClear");
	case EAcousticWaterClarityPreset::OpenOcean: return TEXT("OpenOcean");
	case EAcousticWaterClarityPreset::CoastalHarbor: return TEXT("CoastalHarbor");
	case EAcousticWaterClarityPreset::TurbidEstuary: return TEXT("TurbidEstuary");
	case EAcousticWaterClarityPreset::SiltStorm: return TEXT("SiltStorm");
	default: return TEXT("Custom");
	}
}

FString FallbackBlueRov2Json()
{
	return TEXT(
		"{"
		"\"name\":\"BlueROV2_Heavy_8T\","
		"\"mass_kg\":11.5,"
		"\"buoyancy_n\":114.8,"
		"\"inertia_diag_kgm2\":[0.16,0.16,0.16],"
		"\"added_mass_diag\":[5.5,12.7,14.57,0.12,0.12,0.12],"
		"\"linear_damping_diag\":[4.03,6.22,5.18,0.07,0.07,0.07],"
		"\"quadratic_damping_diag\":[18.18,21.66,36.99,1.55,1.55,1.55],"
		"\"cg_body_m\":[0.0,0.0,0.0],"
		"\"cb_body_m\":[0.0,0.0,0.02],"
		"\"half_height_m\":0.127,"
		"\"water_surface_z_m\":0.0,"
		"\"box_half_extents_m\":[0.228,0.287,0.127],"
		"\"thrusters\":["
		"{\"pos_m\":[0.14,0.10,0.0],\"dir\":[0.707107,-0.707107,0.0],\"max_thrust_pos_n\":40.0,\"max_thrust_neg_n\":31.0,\"time_constant_s\":0.04,\"deadzone\":0.02},"
		"{\"pos_m\":[0.14,-0.10,0.0],\"dir\":[0.707107,0.707107,0.0],\"max_thrust_pos_n\":40.0,\"max_thrust_neg_n\":31.0,\"time_constant_s\":0.04,\"deadzone\":0.02},"
		"{\"pos_m\":[-0.14,0.10,0.0],\"dir\":[0.707107,0.707107,0.0],\"max_thrust_pos_n\":40.0,\"max_thrust_neg_n\":31.0,\"time_constant_s\":0.04,\"deadzone\":0.02},"
		"{\"pos_m\":[-0.14,-0.10,0.0],\"dir\":[0.707107,-0.707107,0.0],\"max_thrust_pos_n\":40.0,\"max_thrust_neg_n\":31.0,\"time_constant_s\":0.04,\"deadzone\":0.02},"
		"{\"pos_m\":[0.12,0.22,0.0],\"dir\":[0.0,0.0,1.0],\"max_thrust_pos_n\":40.0,\"max_thrust_neg_n\":31.0,\"time_constant_s\":0.04,\"deadzone\":0.02},"
		"{\"pos_m\":[0.12,-0.22,0.0],\"dir\":[0.0,0.0,1.0],\"max_thrust_pos_n\":40.0,\"max_thrust_neg_n\":31.0,\"time_constant_s\":0.04,\"deadzone\":0.02},"
		"{\"pos_m\":[-0.12,0.22,0.0],\"dir\":[0.0,0.0,1.0],\"max_thrust_pos_n\":40.0,\"max_thrust_neg_n\":31.0,\"time_constant_s\":0.04,\"deadzone\":0.02},"
		"{\"pos_m\":[-0.12,-0.22,0.0],\"dir\":[0.0,0.0,1.0],\"max_thrust_pos_n\":40.0,\"max_thrust_neg_n\":31.0,\"time_constant_s\":0.04,\"deadzone\":0.02}"
		"]"
		"}");
}
} // namespace

bool UMarisSimSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	if (!World || !World->IsGameWorld())
	{
		return false;
	}
	const FString PkgName = World->GetOutermost() ? World->GetOutermost()->GetName() : FString();
	return !PkgName.StartsWith(TEXT("/Temp/Untitled"));
}

void UMarisSimSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Collection.InitializeDependency<UMarisWaterSubsystem>();
	if (auto* Medium = GetWorld()->GetSubsystem<UMarisWaterSubsystem>()) Water = Medium->GetField();
}

UMarisIpcGameInstanceSubsystem* UMarisSimSubsystem::GetIpcGameInstanceSubsystem() const
{
	UWorld* World = GetWorld();
	UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
	return GI ? GI->GetSubsystem<UMarisIpcGameInstanceSubsystem>() : nullptr;
}

void UMarisSimSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	// Sync clarity state from the loaded world's water environment if present
	if (TActorIterator<AAcousticWaterEnvironment> It(&InWorld); It)
	{
		CurrentWaterPreset = It->ClarityPreset;
		CurrentWaterClarityName = ClarityPresetToString(CurrentWaterPreset);
		CurrentTurbidityBackscatter = It->ComputeAcousticTurbidity();
	}

	FString Sid;
	if (!FParse::Value(FCommandLine::Get(), TEXT("MarisSession="), Sid) || Sid.IsEmpty())
	{
		UE_LOG(LogMarisSim, Log, TEXT("UMarisSimSubsystem: no -MarisSession provided; standalone/autonomous ready in %s."), *InWorld.GetMapName());
		return;
	}
	SessionId = Sid;
	if (FParse::Param(FCommandLine::Get(), TEXT("MarisSensorsOnly")))
	{
		if (UGameViewportClient* Viewport = InWorld.GetGameViewport())
		{
			Viewport->bDisableWorldRendering = true;
		}
	}

	UMarisIpcGameInstanceSubsystem* GI = GetIpcGameInstanceSubsystem();
	if (!GI)
	{
		UE_LOG(LogMarisSim, Error, TEXT("UMarisSimSubsystem: UMarisIpcGameInstanceSubsystem missing."));
		return;
	}

	FString Err;
	IpcServer = GI->GetOrCreateIpcServer(SessionId, Err);
	if (!IpcServer)
	{
		UE_LOG(LogMarisSim, Error, TEXT("UMarisSimSubsystem: failed acquiring IPC server (%s): %s"), *SessionId, *Err);
		return;
	}

	CmdJsonScratch.SetNumZeroed(256 * 1024);
	bSessionActive = true;
	UE_LOG(LogMarisSim, Log, TEXT("MarisSim IPC server ready in %s (session=%s)."), *InWorld.GetMapName(), *SessionId);
}

void UMarisSimSubsystem::Deinitialize()
{
	for (auto& Pair : Vehicles)
	{
		if (Pair.Value)
		{
			Pair.Value->ShutdownVehicle();
		}
	}
	Vehicles.Empty();

	// Persistent IPC server lives on UMarisIpcGameInstanceSubsystem so OpenLevel keeps the UDS socket alive.
	IpcServer = nullptr;
	bSessionActive = false;
	bPendingStepAck = false;
	Water.Reset();
	Super::Deinitialize();
}

TStatId UMarisSimSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMarisSimSubsystem, STATGROUP_Tickables);
}

void UMarisSimSubsystem::SetAutonomousMode(bool bEnabled)
{
	bAutonomousMode = bEnabled;
	if (bAutonomousMode)
	{
		FString Err;
		FMarisRuntimeLoader::Get().EnsureLoaded(Err);
	}
}

AMarisVehicleActor* UMarisSimSubsystem::GetVehicleActor(const FString& AgentId) const
{
	if (const TObjectPtr<AMarisVehicleActor>* Found = Vehicles.Find(AgentId))
	{
		return Found->Get();
	}
	for (const auto& Pair : Vehicles)
	{
		if (Pair.Value)
		{
			return Pair.Value.Get();
		}
	}
	return nullptr;
}

bool UMarisSimSubsystem::EnsureAutonomousVehicle(
	const FString& AgentId,
	FVector SpawnPosRhsM,
	float SpawnYawDeg)
{
	const FString EffectiveId = AgentId.IsEmpty() ? TEXT("rov0") : AgentId;
	if (Vehicles.FindRef(EffectiveId))
	{
		return true;
	}

	FString Err;
	if (!FMarisRuntimeLoader::Get().EnsureLoaded(Err))
	{
		UE_LOG(LogMarisSim, Error, TEXT("EnsureAutonomousVehicle runtime load failed: %s"), *Err);
		return false;
	}

	FString VehicleJson;
	if (const TSharedPtr<IPlugin> CorePlugin = IPluginManager::Get().FindPlugin(TEXT("MarisSimCore")))
	{
		const FString ConfigPath = FPaths::ConvertRelativePathToFull(
			FPaths::Combine(CorePlugin->GetBaseDir(), TEXT(".."), TEXT(".."), TEXT(".."), TEXT("configs"), TEXT("vehicles"), TEXT("bluerov2_heavy_8t.json")));
		FFileHelper::LoadFileToString(VehicleJson, *ConfigPath);
	}
	if (VehicleJson.IsEmpty())
	{
		VehicleJson = FallbackBlueRov2Json();
	}

	TSharedPtr<FJsonObject> SpawnObj = MakeShared<FJsonObject>();
	SpawnObj->SetStringField(TEXT("agent_id"), EffectiveId);
	SpawnObj->SetStringField(TEXT("vehicle_json"), VehicleJson);

	TArray<TSharedPtr<FJsonValue>> PoseArr;
	PoseArr.Add(MakeShared<FJsonValueNumber>(SpawnPosRhsM.X));
	PoseArr.Add(MakeShared<FJsonValueNumber>(SpawnPosRhsM.Y));
	PoseArr.Add(MakeShared<FJsonValueNumber>(SpawnPosRhsM.Z));
	PoseArr.Add(MakeShared<FJsonValueNumber>(0.0));
	PoseArr.Add(MakeShared<FJsonValueNumber>(0.0));
	PoseArr.Add(MakeShared<FJsonValueNumber>(static_cast<double>(SpawnYawDeg)));
	SpawnObj->SetArrayField(TEXT("pose"), PoseArr);

	TSharedPtr<FJsonObject> SonarCfg = MakeShared<FJsonObject>();
	SonarCfg->SetStringField(TEXT("type"), TEXT("OptiXFLSSonar"));
	SonarCfg->SetStringField(TEXT("id"), TEXT("fls"));
	SonarCfg->SetStringField(TEXT("mode"), TEXT("LF"));
	TArray<TSharedPtr<FJsonValue>> OffArr = {
		MakeShared<FJsonValueNumber>(0.24),
		MakeShared<FJsonValueNumber>(0.0),
		MakeShared<FJsonValueNumber>(0.08)
	};
	SonarCfg->SetArrayField(TEXT("offset_m"), OffArr);

	TArray<TSharedPtr<FJsonValue>> SensorArr;
	SensorArr.Add(MakeShared<FJsonValueObject>(SonarCfg));
	SpawnObj->SetArrayField(TEXT("sensors"), SensorArr);

	FString OutId, OutName;
	if (!SpawnVehicleInternal(SpawnObj, nullptr, OutId, OutName, Err))
	{
		UE_LOG(LogMarisSim, Error, TEXT("EnsureAutonomousVehicle failed: %s"), *Err);
		return false;
	}
	return true;
}

bool UMarisSimSubsystem::SetLocalThrusters(const TArray<double>& Cmds, const FString& AgentId)
{
	AMarisVehicleActor* Vehicle = GetVehicleActor(AgentId);
	if (!Vehicle)
	{
		return false;
	}
	Vehicle->SetThrusters(Cmds);
	return true;
}

bool UMarisSimSubsystem::SetLocalLights(bool bEnabled, float IntensityLux, float OuterConeDeg, const FString& AgentId)
{
	AMarisVehicleActor* Vehicle = GetVehicleActor(AgentId);
	if (!Vehicle)
	{
		return false;
	}
	Vehicle->SetLights(bEnabled, IntensityLux, OuterConeDeg);
	return true;
}

float UMarisSimSubsystem::ApplyWaterClarityInternal(EAcousticWaterClarityPreset Preset, const FString& ClarityName)
{
	UWorld* World = GetWorld();
	CurrentWaterPreset = Preset;
	CurrentWaterClarityName = ClarityName.IsEmpty() ? ClarityPresetToString(Preset) : ClarityName;
	if (World)
	{
		for (TActorIterator<AAcousticWaterEnvironment> It(World); It; ++It)
		{
			It->ApplyClarityPreset(Preset);
			CurrentTurbidityBackscatter = It->ComputeAcousticTurbidity();
		}
		if (UAcousticWorldSubsystem* AcSub = World->GetSubsystem<UAcousticWorldSubsystem>())
		{
			AcSub->ApplyWorldWaterEnvironmentIfPresent();
		}
	}
	return static_cast<float>(CurrentTurbidityBackscatter);
}

float UMarisSimSubsystem::SetLocalWaterClarity(const FString& ClarityName)
{
	const EAcousticWaterClarityPreset Preset = ParseClarityPreset(ClarityName);
	return ApplyWaterClarityInternal(Preset, ClarityName);
}

float UMarisSimSubsystem::SetLocalWaterClarityPreset(EAcousticWaterClarityPreset Preset)
{
	return ApplyWaterClarityInternal(Preset, ClarityPresetToString(Preset));
}

bool UMarisSimSubsystem::SwitchLocalSonarMode(const FString& ModeStr, float RangeMaxM, const FString& AgentId)
{
	AMarisVehicleActor* Vehicle = GetVehicleActor(AgentId);
	UMarisOptiXFLSSonar* Sonar = Vehicle ? Vehicle->GetPrimarySonar() : nullptr;
	if (!Sonar)
	{
		return false;
	}
	return Sonar->ApplyModeAndRange(ModeStr, RangeMaxM);
}

FMarisHudTelemetry UMarisSimSubsystem::StampWaterInfo(FMarisHudTelemetry Tel) const
{
	Tel.WaterClarityPreset = CurrentWaterPreset;
	Tel.WaterClarityName = CurrentWaterClarityName;
	return Tel;
}

bool UMarisSimSubsystem::GetHudTelemetry(FMarisHudTelemetry& OutTelemetry, const FString& AgentId) const
{
	const AMarisVehicleActor* Vehicle = GetVehicleActor(AgentId);
	if (!Vehicle)
	{
		return false;
	}
	OutTelemetry = StampWaterInfo(Vehicle->GetHudTelemetry());
	return true;
}

bool UMarisSimSubsystem::GetLatestSonarFrame(FMarisSonarFrameView& OutFrame, const FString& AgentId) const
{
	const AMarisVehicleActor* Vehicle = GetVehicleActor(AgentId);
	UMarisOptiXFLSSonar* Sonar = Vehicle ? Vehicle->GetPrimarySonar() : nullptr;
	if (!Sonar)
	{
		return false;
	}
	return Sonar->GetLatestSonarFrame(OutFrame);
}

UTexture2D* UMarisSimSubsystem::GetSonarPreviewTexture(int32 FanWidth, int32 FanHeight, const FString& AgentId) const
{
	const AMarisVehicleActor* Vehicle = GetVehicleActor(AgentId);
	UMarisOptiXFLSSonar* Sonar = Vehicle ? Vehicle->GetPrimarySonar() : nullptr;
	return Sonar ? Sonar->GetOrUpdatePreviewTexture(FanWidth, FanHeight) : nullptr;
}

void UMarisSimSubsystem::BroadcastPrimaryTelemetry()
{
	if (!OnHudTelemetryUpdated.IsBound())
	{
		return;
	}
	if (const AMarisVehicleActor* Vehicle = GetVehicleActor(TEXT("rov0")))
	{
		OnHudTelemetryUpdated.Broadcast(StampWaterInfo(Vehicle->GetHudTelemetry()));
	}
}

void UMarisSimSubsystem::SendOkReply(uint64 ReqId, const TSharedPtr<FJsonObject>& Data)
{
	FString OutJson = TEXT("{}");
	if (Data.IsValid())
	{
		TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&OutJson);
		FJsonSerializer::Serialize(Data.ToSharedRef(), Writer);
	}
	FMarisRuntimeLoader::Get().Api().ipc_server_send_reply(
		IpcServer, MARIS_MSG_ACK_OK, ReqId, TCHAR_TO_UTF8(*OutJson));
}

void UMarisSimSubsystem::SendErrorReply(uint64 ReqId, const FString& Message)
{
	TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetStringField(TEXT("error"), Message);
	FString OutJson;
	TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&OutJson);
	FJsonSerializer::Serialize(Obj.ToSharedRef(), Writer);
	FMarisRuntimeLoader::Get().Api().ipc_server_send_reply(
		IpcServer, MARIS_MSG_ACK_ERROR, ReqId, TCHAR_TO_UTF8(*OutJson));
}

bool UMarisSimSubsystem::SpawnVehicleInternal(
	const TSharedPtr<FJsonObject>& SpawnJson,
	MarisIpcServerHandle ActiveIpcServer,
	FString& OutAgentId,
	FString& OutVehicleName,
	FString& OutError)
{
	UWorld* World = GetWorld();
	if (!World || !SpawnJson.IsValid())
	{
		OutError = TEXT("No UWorld or invalid spawn payload");
		return false;
	}

	// Reject incompatible camera requests before replacing an existing vehicle.
	const TArray<TSharedPtr<FJsonValue>>* Sensors = nullptr;
	if (SpawnJson->TryGetArrayField(TEXT("sensors"), Sensors))
	{
		for (const auto& Value : *Sensors)
		{
			const TSharedPtr<FJsonObject>* Sensor = nullptr;
			if (Value->TryGetObject(Sensor) && !UMarisUnderwaterCamera::ValidateWaterView(World, **Sensor))
			{
				OutError = TEXT("maris_water_view requires a Tu160Sim2Real lab with water postprocess on, water_layers and lab_camera off");
				return false;
			}
		}
	}

	OutAgentId = TEXT("rov0");
	SpawnJson->TryGetStringField(TEXT("agent_id"), OutAgentId);

	FString VehicleJson;
	if (!SpawnJson->TryGetStringField(TEXT("vehicle_json"), VehicleJson) || VehicleJson.IsEmpty())
	{
		FString ConfigPath;
		SpawnJson->TryGetStringField(TEXT("vehicle_config_path"), ConfigPath);
		if (!ConfigPath.IsEmpty())
		{
			FFileHelper::LoadFileToString(VehicleJson, *ConfigPath);
		}
	}
	if (VehicleJson.IsEmpty())
	{
		VehicleJson = FallbackBlueRov2Json();
	}

	if (TObjectPtr<AMarisVehicleActor>* Existing = Vehicles.Find(OutAgentId))
	{
		if (*Existing)
		{
			(*Existing)->ShutdownVehicle();
			(*Existing)->Destroy();
		}
		Vehicles.Remove(OutAgentId);
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AMarisVehicleActor* Vehicle = World->SpawnActor<AMarisVehicleActor>(AMarisVehicleActor::StaticClass(), FTransform::Identity, Params);
	if (!Vehicle || !Vehicle->InitVehicle(OutAgentId, VehicleJson, SpawnJson, ActiveIpcServer, 4242u + Vehicles.Num()))
	{
		OutError = TEXT("InitVehicle failed");
		return false;
	}
	Vehicles.Add(OutAgentId, Vehicle);
	OutVehicleName = Vehicle->VehicleName;
	return true;
}

void UMarisSimSubsystem::CompletePendingLevelLoadIfAny()
{
	UMarisIpcGameInstanceSubsystem* GI = GetIpcGameInstanceSubsystem();
	if (!GI || !GI->HasPendingLevelLoad() || !IpcServer)
	{
		return;
	}

	uint64 LoadReqId = 0;
	FString TargetMapPath;
	FString WaterClarity;
	FString SpawnJsonStr;
	if (!GI->ConsumePendingLevelLoad(LoadReqId, TargetMapPath, WaterClarity, SpawnJsonStr))
	{
		return;
	}

	UWorld* World = GetWorld();
	FString Err;
	if (World)
	{
		if (UAcousticWorldSubsystem* AcSub = World->GetSubsystem<UAcousticWorldSubsystem>())
		{
			AcSub->EnsureSceneInitialized(0, Err);
			AcSub->SyncWorldGeometryIfNeeded(nullptr, true);
			AcSub->ApplyWorldWaterEnvironmentIfPresent();
		}
	}

	if (!WaterClarity.IsEmpty())
	{
		SetLocalWaterClarity(WaterClarity);
	}

	TSharedPtr<FJsonObject> Reply = MakeShared<FJsonObject>();
	Reply->SetStringField(TEXT("ue_map_path"), TargetMapPath);
	Reply->SetStringField(TEXT("loaded_map"), World ? World->GetMapName() : FString());
	Reply->SetStringField(TEXT("water_clarity"), CurrentWaterClarityName);
	Reply->SetNumberField(TEXT("turbidity_backscatter"), CurrentTurbidityBackscatter);

	if (!SpawnJsonStr.IsEmpty())
	{
		TSharedPtr<FJsonObject> SpawnObj;
		TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(SpawnJsonStr);
		if (FJsonSerializer::Deserialize(Reader, SpawnObj) && SpawnObj.IsValid())
		{
			FString AgentId, VehicleName;
			if (!SpawnVehicleInternal(SpawnObj, IpcServer, AgentId, VehicleName, Err))
			{
				SendErrorReply(LoadReqId, FString::Printf(TEXT("Post-load spawn failed: %s"), *Err));
				return;
			}
			Reply->SetStringField(TEXT("spawned_agent_id"), AgentId);
			Reply->SetStringField(TEXT("vehicle_name"), VehicleName);
		}
	}

	SendOkReply(LoadReqId, Reply);
}

bool UMarisSimSubsystem::HandleCommand(uint16 MsgType, uint64 ReqId, const FString& JsonPayload)
{
	if (UMarisIpcGameInstanceSubsystem* GI = GetIpcGameInstanceSubsystem())
	{
		GI->SetClientHandshaken(true);
	}

	TSharedPtr<FJsonObject> Json;
	TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(JsonPayload);
	if (!FJsonSerializer::Deserialize(Reader, Json) || !Json.IsValid())
	{
		Json = MakeShared<FJsonObject>();
	}

	UWorld* World = GetWorld();

	switch (MsgType)
	{
	case MARIS_MSG_HELLO:
	{
		TSharedPtr<FJsonObject> Reply = MakeShared<FJsonObject>();
		Reply->SetStringField(TEXT("engine"), TEXT("MarisSim UE5.9"));
		Reply->SetNumberField(TEXT("api_version"), MARIS_RUNTIME_API_VERSION);
		Reply->SetStringField(TEXT("session"), SessionId);
		Reply->SetStringField(TEXT("current_map"), World ? World->GetMapName() : FString());
		SendOkReply(ReqId, Reply);
		return false;
	}
	case MARIS_MSG_SPAWN_VEHICLE:
	{
		FString AgentId, VehicleName, Err;
		if (!SpawnVehicleInternal(Json, IpcServer, AgentId, VehicleName, Err))
		{
			SendErrorReply(ReqId, Err);
			return false;
		}
		TSharedPtr<FJsonObject> Reply = MakeShared<FJsonObject>();
		Reply->SetStringField(TEXT("agent_id"), AgentId);
		Reply->SetStringField(TEXT("vehicle_name"), VehicleName);
		SendOkReply(ReqId, Reply);
		return false;
	}
	case MARIS_MSG_SET_WATER_CLARITY:
	{
		FString PresetStr = TEXT("PoolClear");
		Json->TryGetStringField(TEXT("clarity"), PresetStr);
		const float Turb = SetLocalWaterClarity(PresetStr);
		TSharedPtr<FJsonObject> Reply = MakeShared<FJsonObject>();
		Reply->SetStringField(TEXT("clarity"), PresetStr);
		Reply->SetNumberField(TEXT("turbidity_backscatter"), Turb);
		SendOkReply(ReqId, Reply);
		return false;
	}
	case MARIS_MSG_SET_POSE:
	{
		FString AgentId = TEXT("rov0");
		Json->TryGetStringField(TEXT("agent_id"), AgentId);
		AMarisVehicleActor* Vehicle = Vehicles.FindRef(AgentId);
		const TArray<TSharedPtr<FJsonValue>>* PoseArr = nullptr;
		if (!Vehicle || !Json->TryGetArrayField(TEXT("pose"), PoseArr) || PoseArr->Num() < 6)
		{
			SendErrorReply(ReqId, TEXT("Invalid agent or pose"));
			return false;
		}
		const FVector PosRhs((*PoseArr)[0]->AsNumber(), (*PoseArr)[1]->AsNumber(), (*PoseArr)[2]->AsNumber());
		Vehicle->SetPoseRhs(PosRhs, (*PoseArr)[3]->AsNumber(), (*PoseArr)[4]->AsNumber(), (*PoseArr)[5]->AsNumber());
		SendOkReply(ReqId, nullptr);
		return false;
	}
	case MARIS_MSG_SET_THRUSTERS:
	{
		FString AgentId = TEXT("rov0");
		Json->TryGetStringField(TEXT("agent_id"), AgentId);
		AMarisVehicleActor* Vehicle = Vehicles.FindRef(AgentId);
		const TArray<TSharedPtr<FJsonValue>>* ThrArr = nullptr;
		if (!Vehicle || !Json->TryGetArrayField(TEXT("thrusters"), ThrArr))
		{
			SendErrorReply(ReqId, TEXT("Invalid agent or thrusters"));
			return false;
		}
		TArray<double> Cmds;
		Cmds.Reserve(ThrArr->Num());
		for (const TSharedPtr<FJsonValue>& V : *ThrArr) Cmds.Add(V->AsNumber());
		Vehicle->SetThrusters(Cmds);
		SendOkReply(ReqId, nullptr);
		return false;
	}
	case MARIS_MSG_SET_LIGHTS:
	{
		FString AgentId = TEXT("rov0");
		Json->TryGetStringField(TEXT("agent_id"), AgentId);
		AMarisVehicleActor* Vehicle = Vehicles.FindRef(AgentId);
		if (!Vehicle)
		{
			SendErrorReply(ReqId, TEXT("Invalid agent"));
			return false;
		}
		bool bEnabled = true;
		double Intensity = 8000.0;
		double Cone = 42.0;
		Json->TryGetBoolField(TEXT("enabled"), bEnabled);
		if (!Json->TryGetNumberField(TEXT("intensity"), Intensity))
		{
			Json->TryGetNumberField(TEXT("intensity_lux"), Intensity);
		}
		Json->TryGetNumberField(TEXT("cone_deg"), Cone);
		Vehicle->SetLights(bEnabled, static_cast<float>(Intensity), static_cast<float>(Cone));
		SendOkReply(ReqId, nullptr);
		return false;
	}
	case MARIS_MSG_CONFIGURE_SENSOR:
	{
		if (Json->HasField(TEXT("water_field")))
		{
			const TSharedPtr<FJsonObject>* Config = nullptr;
			auto* Medium = GetWorld()->GetSubsystem<UMarisWaterSubsystem>();
			if (!Json->TryGetObjectField(TEXT("water_field"), Config) || !Medium || !Medium->Configure(**Config))
			{
				SendErrorReply(ReqId, TEXT("Invalid water_field configuration"));
				return false;
			}
			auto Ack = MakeShared<FJsonObject>();
			Ack->SetBoolField(TEXT("water_enabled"), Water->cfg.enabled);
			SendOkReply(ReqId, Ack);
			return false;
		}
		FString AgentId = TEXT("rov0");
		FString SensorId = TEXT("fls");
		Json->TryGetStringField(TEXT("agent_id"), AgentId);
		Json->TryGetStringField(TEXT("sensor_id"), SensorId);
		AMarisVehicleActor* Vehicle = Vehicles.FindRef(AgentId);
		UMarisSensorComponent* Sensor = Vehicle ? Vehicle->FindSensor(SensorId) : nullptr;
		if (!Sensor)
		{
			SendErrorReply(ReqId, TEXT("Sensor not found"));
			return false;
		}
		if (Json->HasField(TEXT("maris_water_view")))
		{
			SendErrorReply(ReqId, TEXT("maris_water_view is fixed at camera creation"));
			return false;
		}
		if (!Sensor->ApplyRuntimeConfig(Json) && (Sensor->WaterLayout || Sensor->IsA<UMarisOptiXFLSSonar>()))
		{
			SendErrorReply(ReqId, Sensor->WaterLayout ? TEXT("Water sensor rejected configuration")
				: TEXT("Sonar rejected configuration"));
			return false;
		}
		SendOkReply(ReqId, nullptr);
		return false;
	}
	case MARIS_MSG_INJECT_FAULT:
	{
		FString AgentId = TEXT("rov0");
		FString SensorId = TEXT("fls");
		Json->TryGetStringField(TEXT("agent_id"), AgentId);
		Json->TryGetStringField(TEXT("sensor_id"), SensorId);
		AMarisVehicleActor* Vehicle = Vehicles.FindRef(AgentId);
		UMarisSensorComponent* Sensor = Vehicle ? Vehicle->FindSensor(SensorId) : nullptr;
		if (!Sensor)
		{
			SendErrorReply(ReqId, TEXT("Sensor not found"));
			return false;
		}
		Sensor->InjectFault(Json);
		SendOkReply(ReqId, nullptr);
		return false;
	}
	case MARIS_MSG_STEP:
	{
		double Dt = 0.02;
		Json->TryGetNumberField(TEXT("dt"), Dt);
		Dt = FMath::Clamp(Dt, 0.001, 0.25);

		const TSharedPtr<FJsonObject>* ActionsObj = nullptr;
		if (Json->TryGetObjectField(TEXT("thrusters"), ActionsObj) && ActionsObj->IsValid())
		{
			for (auto& Pair : Vehicles)
			{
				const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
				if (Pair.Value && (*ActionsObj)->TryGetArrayField(Pair.Key, Arr) && Arr)
				{
					TArray<double> Cmds;
					Cmds.Reserve(Arr->Num());
					for (const auto& E : *Arr)
					{
						Cmds.Add(E->AsNumber());
					}
					Pair.Value->SetThrusters(Cmds);
				}
			}
		}

		++StepSeq;
		SimTimeSec += Dt;
		for (auto& Pair : Vehicles)
		{
			if (Pair.Value)
			{
				Pair.Value->StepPhysicsSubstep(Dt);
			}
		}
		bPendingStepAck = true;
		PendingStepReqId = ReqId;
		PendingStepDt = Dt;
		return true;
	}
	case MARIS_MSG_RESET:
	{
		FString AgentId = TEXT("*");
		Json->TryGetStringField(TEXT("agent_id"), AgentId);

		if (GetWaterField() && AgentId == TEXT("*")) Water->reset();
		FString ClarityStr;
		if (Json->TryGetStringField(TEXT("clarity"), ClarityStr) && !ClarityStr.IsEmpty())
		{
			SetLocalWaterClarity(ClarityStr);
		}

		FVector CurrentVec = FVector::ZeroVector;
		const TArray<TSharedPtr<FJsonValue>>* CurArr = nullptr;
		if (Json->TryGetArrayField(TEXT("current_mps"), CurArr) && CurArr->Num() >= 3)
		{
			CurrentVec = FVector((*CurArr)[0]->AsNumber(), (*CurArr)[1]->AsNumber(), (*CurArr)[2]->AsNumber());
		}

		const TArray<TSharedPtr<FJsonValue>>* PoseArr = nullptr;
		const bool bHasPose = Json->TryGetArrayField(TEXT("pose"), PoseArr) && PoseArr->Num() >= 6;
		const FVector ResetPos = bHasPose
			? FVector((*PoseArr)[0]->AsNumber(), (*PoseArr)[1]->AsNumber(), (*PoseArr)[2]->AsNumber())
			: FVector(-4.2, 0.0, -2.5);
		const double ResetR = bHasPose ? (*PoseArr)[3]->AsNumber() : 0.0;
		const double ResetP = bHasPose ? (*PoseArr)[4]->AsNumber() : 0.0;
		const double ResetY = bHasPose ? (*PoseArr)[5]->AsNumber() : 0.0;

		bool bLights = false;
		Json->TryGetBoolField(TEXT("lights_enabled"), bLights);

		for (auto& Pair : Vehicles)
		{
			if (!Pair.Value) continue;
			if (!AgentId.Equals(TEXT("*")) && !Pair.Key.Equals(AgentId, ESearchCase::IgnoreCase)) continue;
			Pair.Value->SetThrusters({});
			Pair.Value->SetOceanCurrentRhs(CurrentVec);
			Pair.Value->SetLights(bLights, 12000.0f, 42.0f);
			Pair.Value->SetPoseRhs(ResetPos, ResetR, ResetP, ResetY);
		}
		SendOkReply(ReqId, nullptr);
		return false;
	}
	case MARIS_MSG_SET_OCEAN_CURRENT:
	{
		FString AgentId = TEXT("*");
		Json->TryGetStringField(TEXT("agent_id"), AgentId);
		const TArray<TSharedPtr<FJsonValue>>* CurArr = nullptr;
		if (!Json->TryGetArrayField(TEXT("current_mps"), CurArr) || CurArr->Num() < 3)
		{
			SendErrorReply(ReqId, TEXT("Missing current_mps[3]"));
			return false;
		}
		const FVector CurrentVec((*CurArr)[0]->AsNumber(), (*CurArr)[1]->AsNumber(), (*CurArr)[2]->AsNumber());
		for (auto& Pair : Vehicles)
		{
			if (!Pair.Value) continue;
			if (AgentId.Equals(TEXT("*")) || Pair.Key.Equals(AgentId, ESearchCase::IgnoreCase))
			{
				Pair.Value->SetOceanCurrentRhs(CurrentVec);
			}
		}
		SendOkReply(ReqId, nullptr);
		return false;
	}
	case MARIS_MSG_LIST_LEVELS:
	{
		UMarisIpcGameInstanceSubsystem* GI = GetIpcGameInstanceSubsystem();
		const TArray<FMarisLevelInfo> Levels = GI ? GI->DiscoverLevels() : TArray<FMarisLevelInfo>();
		TArray<TSharedPtr<FJsonValue>> LevelArr;
		LevelArr.Reserve(Levels.Num());
		for (const FMarisLevelInfo& Info : Levels)
		{
			TSharedPtr<FJsonObject> Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("level_id"), Info.LevelId);
			Item->SetStringField(TEXT("display_name"), Info.DisplayName);
			Item->SetStringField(TEXT("ue_map_path"), Info.UeMapPath);
			Item->SetStringField(TEXT("default_water_clarity"), Info.DefaultWaterClarity);
			LevelArr.Add(MakeShared<FJsonValueObject>(Item));
		}
		TSharedPtr<FJsonObject> Reply = MakeShared<FJsonObject>();
		Reply->SetArrayField(TEXT("levels"), LevelArr);
		SendOkReply(ReqId, Reply);
		return false;
	}
	case MARIS_MSG_LOAD_LEVEL:
	{
		if (!World)
		{
			SendErrorReply(ReqId, TEXT("No UWorld"));
			return false;
		}
		FString TargetMap;
		if (!Json->TryGetStringField(TEXT("ue_map_path"), TargetMap) || TargetMap.IsEmpty())
		{
			SendErrorReply(ReqId, TEXT("Missing ue_map_path"));
			return false;
		}
		UMarisIpcGameInstanceSubsystem* GI = GetIpcGameInstanceSubsystem();
		if (!GI)
		{
			SendErrorReply(ReqId, TEXT("Missing UMarisIpcGameInstanceSubsystem"));
			return false;
		}

		FString WaterClarity;
		Json->TryGetStringField(TEXT("water_clarity"), WaterClarity);

		FString SpawnJsonStr;
		const TSharedPtr<FJsonObject>* SpawnObjPtr = nullptr;
		if (Json->TryGetObjectField(TEXT("spawn"), SpawnObjPtr) && SpawnObjPtr->IsValid())
		{
			TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
				TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&SpawnJsonStr);
			FJsonSerializer::Serialize((*SpawnObjPtr).ToSharedRef(), Writer);
		}

		GI->BeginPendingLevelLoad(ReqId, TargetMap, WaterClarity, SpawnJsonStr);
		bPendingStepAck = false;
		UGameplayStatics::OpenLevel(World, FName(*TargetMap), true);
		return true;
	}
	case MARIS_MSG_SHUTDOWN:
	{
		SendOkReply(ReqId, nullptr);
		bShutdownRequested = true;
		if (World)
		{
			UKismetSystemLibrary::QuitGame(World, nullptr, EQuitPreference::Quit, false);
		}
		return true;
	}
	default:
		SendErrorReply(ReqId, FString::Printf(TEXT("Unknown MsgType %u"), MsgType));
		return false;
	}
}

const MarisWater::Field* UMarisSimSubsystem::GetWaterField() const
{
	const auto* Medium = GetWorld()->GetSubsystem<UMarisWaterSubsystem>();
	return Medium && Medium->IsControlledBySession() ? Water.Get() : nullptr;
}

void UMarisSimSubsystem::AdvanceWater(float Dt)
{
	if (!Water || !GetWaterField()) return;
	// Use precisely the timestamp that CaptureToShm receives.
	const double Stamp = static_cast<double>(static_cast<uint64>(SimTimeSec * 1e9)) * 1e-9;
	if (!Water->cfg.enabled)
	{
		Water->publish(Stamp);
		return;
	}
	Water->beginInputs();
	for (auto& Pair : Vehicles)
	{
		if (Pair.Value) Pair.Value->GatherWaterInputs(*Water);
	}
	Water->advance(Dt);
	if (TActorIterator<AAcousticWaterEnvironment> It(GetWorld()); It)
		Water->publish(Stamp, It->TemperatureC, It->SalinityPsu);
	else
		Water->publish(Stamp);
}

void UMarisSimSubsystem::Tick(float DeltaTime)
{
	if (bShutdownRequested)
	{
		return;
	}

	UMarisIpcGameInstanceSubsystem* GI = GetIpcGameInstanceSubsystem();
	const bool bHasClientHandshake = (GI && GI->IsClientHandshaken());

	// Autonomous game-mode tick (no external Python client driving STEP)
	if (bAutonomousMode && !(bSessionActive && bHasClientHandshake))
	{
		const double Dt = FMath::Clamp(static_cast<double>(DeltaTime), 0.005, 0.05);
		++StepSeq;
		SimTimeSec += Dt;
		AdvanceWater(Dt);
		const uint64 SimTimeNs = static_cast<uint64>(SimTimeSec * 1e9);

		for (auto& Pair : Vehicles)
		{
			if (Pair.Value)
			{
				Pair.Value->StepPhysicsSubstep(Dt);
				TSharedPtr<FJsonObject> UnusedTel;
				Pair.Value->CaptureSensorsAndSampleTelemetry(
					nullptr, StepSeq, SimTimeNs, Dt, CurrentTurbidityBackscatter, UnusedTel);
			}
		}
		BroadcastPrimaryTelemetry();
	}

	if (!bSessionActive || !IpcServer)
	{
		return;
	}

	// If OpenLevel just finished switching into this new UWorld, sync scene & send ACK_OK now.
	CompletePendingLevelLoadIfAny();

	const FMarisRuntimeApi& Api = FMarisRuntimeLoader::Get().Api();

	// Finish capture & reply from the previous STEP after Chaos physics integration
	if (bPendingStepAck)
	{
		bPendingStepAck = false;
		const uint64 SimTimeNs = static_cast<uint64>(SimTimeSec * 1e9);
		TSharedPtr<FJsonObject> Reply = MakeShared<FJsonObject>();
		Reply->SetNumberField(TEXT("seq_id"), static_cast<double>(StepSeq));
		Reply->SetNumberField(TEXT("sim_time_s"), SimTimeSec);

		AdvanceWater(PendingStepDt);
		if (GetWaterField() && Water->cfg.enabled)
		{
			Reply->SetNumberField(TEXT("water_tick"), Water->tick);
			Reply->SetNumberField(TEXT("water_dropped"), Water->dropped);
			Reply->SetNumberField(TEXT("water_clouds"), Water->clouds.size());
		}
		TSharedPtr<FJsonObject> AgentsTel = MakeShared<FJsonObject>();
		FString CaptureError;
		for (auto& Pair : Vehicles)
		{
			if (Pair.Value)
			{
				TSharedPtr<FJsonObject> TelObj;
				Pair.Value->CaptureSensorsAndSampleTelemetry(
					IpcServer, StepSeq, SimTimeNs, PendingStepDt, CurrentTurbidityBackscatter, TelObj);
				FString FailedCamera;
				if (TelObj->TryGetStringField(TEXT("water_view_error"), FailedCamera))
					CaptureError = FString::Printf(TEXT("MarisWater capture unavailable for %s/%s. Check water enable, camera position, postprocessing and sensor layout. Use a new sensor ID if changing layout."), *Pair.Key, *FailedCamera);
				AgentsTel->SetObjectField(Pair.Key, TelObj);
			}
		}
		Reply->SetObjectField(TEXT("agents"), AgentsTel);
		BroadcastPrimaryTelemetry();
		if (CaptureError.IsEmpty()) SendOkReply(PendingStepReqId, Reply);
		else SendErrorReply(PendingStepReqId, CaptureError);
	}

	// Pump IPC commands on this tick until STEP/OpenLevel ends tick cleanly
	for (int32 Iter = 0; Iter < 64; ++Iter)
	{
		uint16_t MsgType = 0;
		uint64_t ReqId = 0;
		const int32 TimeoutMs = (Iter == 0) ? 10 : 1;
		const int32 Rc = Api.ipc_server_poll_command(
			IpcServer, TimeoutMs, &MsgType, &ReqId, CmdJsonScratch.GetData(), static_cast<uint32>(CmdJsonScratch.Num()));
		if (Rc == 1)
		{
			const FString Payload = UTF8_TO_TCHAR(CmdJsonScratch.GetData());
			const bool bEndTick = HandleCommand(MsgType, static_cast<uint64>(ReqId), Payload);
			if (bEndTick)
			{
				break;
			}
		}
		else
		{
			break;
		}
	}
}
