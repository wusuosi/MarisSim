#pragma once

#include "CoreMinimal.h"
#include "MarisSensorComponent.h"
#include "MarisHudTypes.h"
#include "acoustic_c_api.h"
#include "AcousticReceiverHistory.h"
#include "AcousticNativeFixture.h"
#include "MarisOptiXFLSSonar.generated.h"

class UAcousticWorldSubsystem;
class UTexture2D;

UCLASS(ClassGroup = (MarisSim), meta = (BlueprintSpawnableComponent))
class MARISSIMCORE_API UMarisOptiXFLSSonar : public UMarisSensorComponent
{
	GENERATED_BODY()

public:
	UMarisOptiXFLSSonar();

	virtual void InitFromJson(
		const FString& InAgentId,
		const FString& InSensorId,
		const TSharedPtr<FJsonObject>& Config,
		MarisIpcServerHandle IpcServer) override;

	virtual void CaptureToShm(
		MarisIpcServerHandle IpcServer,
		uint64 SeqId,
		uint64 SimTimeNs) override;

	virtual bool ApplyRuntimeConfig(const TSharedPtr<FJsonObject>& Config) override;
	virtual bool InjectFault(const TSharedPtr<FJsonObject>& FaultCfg) override;
	virtual void ShutdownSensor() override;
	virtual void BeginDestroy() override;

	UFUNCTION(BlueprintCallable, Category = "MarisSim|Sonar")
	bool ApplyModeAndRange(const FString& ModeStr, float RangeMaxM = -1.0f);

	UFUNCTION(BlueprintPure, Category = "MarisSim|Sonar")
	bool GetLatestSonarFrame(FMarisSonarFrameView& OutView) const;

	UFUNCTION(BlueprintCallable, Category = "MarisSim|Sonar")
	UTexture2D* GetOrUpdatePreviewTexture(int32 FanWidth = 384, int32 FanHeight = 224);

	UFUNCTION(BlueprintPure, Category = "MarisSim|Sonar")
	FString GetActiveModeString() const;

	UFUNCTION(BlueprintPure, Category = "MarisSim|Sonar")
	float GetRangeMaxM() const { return SonarCfg.range_max_m; }

private:
	bool ValidWaterGrid(const AcousticSonarConfig& Config) const;
	void ApplyFaultsToPolar(float* OutPolar);
	void SyncWaterZoneIfPresent(double TimeSec);

	TSharedPtr<FAcousticNativeFixture> NativeFixture;
	bool bNativeFixtureRequested = false;
	AcousticSonarConfig SonarCfg{};
	FAcousticReceiverHistory ReceiverHistory;
	AcousticSSPProfile SspCfg{};
	AcousticSensorHandle SensorHandle = nullptr;
	TWeakObjectPtr<UAcousticWorldSubsystem> AcousticSubsystem;

	int32 RangeBins = 512;
	int32 AzimuthBins = 512;
	int32 CudaDeviceId = 0;
	bool bWaterLayers = false;
	bool bOutputGroundTruth = false;
	bool bOutputDecomp = false;
	bool bOutputRangeNormal = false;
	bool bEnableThrusterSelfNoise = true;
	bool bReceiverV15 = true;
	float BaseSelfNoiseLevel = 0.35f;

	float DropFrameProb = 0.0f;
	int32 DeadBeamStart = 0;
	int32 DeadBeamCount = 0;
	float InterferenceAmp = 0.0f;
	float ExtraNoiseScale = 0.0f;
	uint32 FaultPingCounter = 0;
	uint32 WaterSyncCounter = 0;

	TArray<uint32> ScratchSemanticIds;
	TArray<float> ScratchRangeNormal;
	TArray<float> ScratchWaterHeights;
	TArray<float> LocalBuffer;
	TArray<uint8> LatestPolarU8;
	int64 LatestSeqId = 0;
	int64 RenderedPreviewSeqId = -1;
	bool bPreviewDirty = true;

	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> PreviewTexture = nullptr;

	int32 PreviewTexWidth = 0;
	int32 PreviewTexHeight = 0;
};
