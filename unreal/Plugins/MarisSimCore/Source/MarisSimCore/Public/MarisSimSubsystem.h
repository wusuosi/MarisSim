#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MarisHudTypes.h"
#include "maris_runtime_c_api.h"
#include "MarisSimSubsystem.generated.h"

namespace MarisWater { struct Field; }
class AMarisVehicleActor;
class FJsonObject;
class UMarisIpcGameInstanceSubsystem;
class UTexture2D;

UCLASS()
class MARISSIMCORE_API UMarisSimSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool IsTickableInEditor() const override { return false; }

	UPROPERTY(BlueprintAssignable, Category = "MarisSim|HUD")
	FOnMarisHudTelemetryUpdated OnHudTelemetryUpdated;

	UFUNCTION(BlueprintCallable, Category = "MarisSim|HUD")
	void SetAutonomousMode(bool bEnabled);

	UFUNCTION(BlueprintPure, Category = "MarisSim|HUD")
	bool IsAutonomousMode() const { return bAutonomousMode; }

	UFUNCTION(BlueprintCallable, Category = "MarisSim|HUD")
	bool EnsureAutonomousVehicle(
		const FString& AgentId = TEXT("rov0"),
		FVector SpawnPosRhsM = FVector(-4.2, 0.0, -2.5),
		float SpawnYawDeg = 0.0f);

	UFUNCTION(BlueprintCallable, Category = "MarisSim|HUD")
	bool SetLocalThrusters(const TArray<double>& Cmds, const FString& AgentId = TEXT("rov0"));

	UFUNCTION(BlueprintCallable, Category = "MarisSim|HUD")
	bool SetLocalLights(
		bool bEnabled,
		float IntensityLux = 12000.0f,
		float OuterConeDeg = 42.0f,
		const FString& AgentId = TEXT("rov0"));

	UFUNCTION(BlueprintCallable, Category = "MarisSim|HUD")
	float SetLocalWaterClarity(const FString& ClarityName);

	UFUNCTION(BlueprintCallable, Category = "MarisSim|HUD")
	float SetLocalWaterClarityPreset(EAcousticWaterClarityPreset Preset);

	UFUNCTION(BlueprintCallable, Category = "MarisSim|HUD")
	bool SwitchLocalSonarMode(
		const FString& ModeStr,
		float RangeMaxM = -1.0f,
		const FString& AgentId = TEXT("rov0"));

	UFUNCTION(BlueprintPure, Category = "MarisSim|HUD")
	bool GetHudTelemetry(FMarisHudTelemetry& OutTelemetry, const FString& AgentId = TEXT("rov0")) const;

	UFUNCTION(BlueprintPure, Category = "MarisSim|HUD")
	bool GetLatestSonarFrame(FMarisSonarFrameView& OutFrame, const FString& AgentId = TEXT("rov0")) const;

	UFUNCTION(BlueprintCallable, Category = "MarisSim|HUD")
	UTexture2D* GetSonarPreviewTexture(
		int32 FanWidth = 384,
		int32 FanHeight = 224,
		const FString& AgentId = TEXT("rov0")) const;

	UFUNCTION(BlueprintPure, Category = "MarisSim|HUD")
	AMarisVehicleActor* GetVehicleActor(const FString& AgentId = TEXT("rov0")) const;

	const MarisWater::Field* GetWaterField() const;

private:
	TSharedPtr<MarisWater::Field> Water;
	void AdvanceWater(float Dt);
	bool HandleCommand(uint16 MsgType, uint64 ReqId, const FString& JsonPayload);
	void SendOkReply(uint64 ReqId, const TSharedPtr<FJsonObject>& Data);
	void SendErrorReply(uint64 ReqId, const FString& Message);

	bool SpawnVehicleInternal(
		const TSharedPtr<FJsonObject>& SpawnJson,
		MarisIpcServerHandle ActiveIpcServer,
		FString& OutAgentId,
		FString& OutVehicleName,
		FString& OutError);

	void CompletePendingLevelLoadIfAny();
	float ApplyWaterClarityInternal(EAcousticWaterClarityPreset Preset, const FString& ClarityName);
	FMarisHudTelemetry StampWaterInfo(FMarisHudTelemetry Tel) const;
	void BroadcastPrimaryTelemetry();
	UMarisIpcGameInstanceSubsystem* GetIpcGameInstanceSubsystem() const;

	MarisIpcServerHandle IpcServer = nullptr;
	FString SessionId;
	bool bSessionActive = false;
	bool bShutdownRequested = false;
	bool bAutonomousMode = false;

	UPROPERTY(Transient)
	TMap<FString, TObjectPtr<AMarisVehicleActor>> Vehicles;

	uint64 StepSeq = 0;
	double SimTimeSec = 0.0;
	double CurrentTurbidityBackscatter = 0.0005;
	EAcousticWaterClarityPreset CurrentWaterPreset = EAcousticWaterClarityPreset::PoolClear;
	FString CurrentWaterClarityName = TEXT("PoolClear");

	bool bPendingStepAck = false;
	uint64 PendingStepReqId = 0;
	double PendingStepDt = 0.02;
	TArray<char> CmdJsonScratch;
};
