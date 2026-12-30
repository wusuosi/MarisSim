#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MarisHudTypes.h"
#include "maris_runtime_c_api.h"
#include "MarisVehicleActor.generated.h"

namespace MarisWater { struct Field; }
class UBoxComponent;
class UStaticMeshComponent;
class USpotLightComponent;
class UMarisSensorComponent;
class UMarisOptiXFLSSonar;
class FJsonObject;

UCLASS()
class MARISSIMCORE_API AMarisVehicleActor : public AActor
{
	GENERATED_BODY()

public:
	AMarisVehicleActor();

	bool InitVehicle(
		const FString& InAgentId,
		const FString& VehicleJsonStr,
		const TSharedPtr<FJsonObject>& SpawnCfg,
		MarisIpcServerHandle IpcServer,
		uint64 NoiseSeed);

	void ShutdownVehicle();
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	void SetPoseRhs(const FVector& PosRhsM, double RollDeg, double PitchDeg, double YawDeg);
	void SetThrusters(const TArray<double>& Cmds);
	UFUNCTION(BlueprintCallable, Category = "MarisSim|Vehicle")
	void SetLights(bool bEnabled, float IntensityLux = 12000.0f, float OuterConeDeg = 42.0f);
	void SetOceanCurrentRhs(const FVector& CurrentRhsMps);

	void GatherWaterInputs(MarisWater::Field& Field) const;
	void StepPhysicsSubstep(double Dt);
	void CaptureSensorsAndSampleTelemetry(
		MarisIpcServerHandle IpcServer,
		uint64 SeqId,
		uint64 SimTimeNs,
		double Dt,
		double TurbidityBackscatter,
		TSharedPtr<FJsonObject>& OutTelemetryJson);

	UMarisSensorComponent* FindSensor(const FString& SensorId) const;

	UFUNCTION(BlueprintPure, Category = "MarisSim|HUD")
	FMarisHudTelemetry GetHudTelemetry() const { return CachedHudTelemetry; }

	UFUNCTION(BlueprintPure, Category = "MarisSim|HUD")
	UMarisOptiXFLSSonar* GetPrimarySonar() const;

	FString AgentId = TEXT("rov0");
	FString VehicleName = TEXT("BlueROV2_Heavy_8T");

private:
	static FVector RhsMToUeCm(const FVector& RhsM);
	static FVector UeCmToRhsM(const FVector& UeCm);
	static FQuat RhsQuatToUeQuat(const FQuat& Q);
	static FQuat UeQuatToRhsQuat(const FQuat& Q);

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UBoxComponent> HullCollider = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> HullMesh = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USpotLightComponent> LeftLedLight = nullptr;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<USpotLightComponent> RightLedLight = nullptr;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMarisSensorComponent>> Sensors;

	MarisHydroHandle HydroHandle = nullptr;
	MarisNoiseHandle NoiseHandle = nullptr;
	TArray<double> ThrusterCmds;
	TArray<FVector> JetOffsetsCm, JetAxes;
	TArray<double> JetDeadzones;
	FVector OceanCurrentRhsMps = FVector::ZeroVector;
	FVector PrevVelRhsMps = FVector::ZeroVector;
	uint64 UsblTickCounter = 0;
	bool bLightsEnabled = false;
	FMarisHudTelemetry CachedHudTelemetry;
};
