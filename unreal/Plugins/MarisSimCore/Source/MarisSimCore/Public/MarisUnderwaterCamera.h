#pragma once

#include "CoreMinimal.h"
#include "MarisSensorComponent.h"
#include "MarisUnderwaterCamera.generated.h"

namespace MarisWater { struct Optics; struct LabCamera; }
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;

UCLASS(ClassGroup = (MarisSim), meta = (BlueprintSpawnableComponent))
class MARISSIMCORE_API UMarisUnderwaterCamera : public UMarisSensorComponent
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MarisSim|Camera")
	int32 Width = 512;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MarisSim|Camera")
	int32 Height = 512;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "MarisSim|Camera")
	float FovDeg = 90.0f;

	static bool ValidateWaterView(UWorld* World, const FJsonObject& Config);
	bool RequiresWaterView() const { return bMarisWaterView; }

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

private:
	UPROPERTY(Transient)
	TObjectPtr<USceneCaptureComponent2D> SceneCapture = nullptr;

	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> RenderTarget = nullptr;

	TArray<FColor> ScratchPixels;
	TArray<FFloat16Color> WaterPixels;
	TSharedPtr<MarisWater::Optics> Optics;
	TSharedPtr<MarisWater::LabCamera> LabCamera;
	FVector4f Calibration = FVector4f(0,0,0,0);
	float Exposure = 1;
	bool bMarisWaterView = false;
};
