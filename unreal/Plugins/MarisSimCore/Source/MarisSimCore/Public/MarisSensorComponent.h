#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "maris_runtime_c_api.h"
#include "MarisSensorComponent.generated.h"

class FJsonObject;

UCLASS(Abstract, ClassGroup = (MarisSim), meta = (BlueprintSpawnableComponent))
class MARISSIMCORE_API UMarisSensorComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MarisSim|Sensor")
	FString AgentId = TEXT("rov0");

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MarisSim|Sensor")
	FString SensorId = TEXT("sensor");

	// Only emitted when the opt-in sensor actually produced water layers this step.
	TSharedPtr<FJsonObject> WaterLayout;
	uint64 WaterSequence = 0;
	int32 ShmSlotIdx = -1;
	void* ShmPtr = nullptr;
	uint64 ShmOffset = 0;
	uint64 ShmByteSize = 0;

	virtual void InitFromJson(
		const FString& InAgentId,
		const FString& InSensorId,
		const TSharedPtr<FJsonObject>& Config,
		MarisIpcServerHandle IpcServer);

	virtual void CaptureToShm(
		MarisIpcServerHandle IpcServer,
		uint64 SeqId,
		uint64 SimTimeNs) {}

	virtual bool ApplyRuntimeConfig(const TSharedPtr<FJsonObject>& Config) { return false; }
	virtual bool InjectFault(const TSharedPtr<FJsonObject>& FaultCfg) { return false; }
	virtual void ShutdownSensor() {}

protected:
	bool RegisterShmSlot(
		MarisIpcServerHandle IpcServer,
		uint32 DType,
		uint32 Ndim,
		const uint32 Shape4[4]);
};
