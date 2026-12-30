#pragma once

#include "CoreMinimal.h"
#include "AcousticWaterEnvironment.h"
#include "MarisHudTypes.generated.h"

USTRUCT(BlueprintType)
struct MARISSIMCORE_API FMarisHudTelemetry
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	FString AgentId = TEXT("rov0");

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	float DepthM = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	float AltitudeM = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	float HeadingDeg = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	float SpeedMps = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	bool bDvlLocked = false;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	EAcousticWaterClarityPreset WaterClarityPreset = EAcousticWaterClarityPreset::PoolClear;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	FString WaterClarityName = TEXT("PoolClear");

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	bool bLightsEnabled = false;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	FVector PositionRhsM = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	FString ActiveSonarMode = TEXT("LF");

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	float ActiveSonarRangeMaxM = 30.0f;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	int64 SimStepIndex = 0;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	double SimTimeSec = 0.0;
};

USTRUCT(BlueprintType)
struct MARISSIMCORE_API FMarisSonarFrameView
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	int32 RangeBins = 0;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	int32 AzimuthBins = 0;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	FString Mode = TEXT("LF");

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	float RangeMaxM = 30.0f;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	float FovHorizontalDeg = 130.0f;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	int64 SeqId = 0;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	bool bValid = false;

	// Row-major [RangeBins * AzimuthBins] normalized intensity [0..255].
	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|HUD")
	TArray<uint8> PolarIntensity;
};

USTRUCT(BlueprintType)
struct MARISSIMCORE_API FMarisLevelInfo
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|Levels")
	FString LevelId;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|Levels")
	FString DisplayName;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|Levels")
	FString UeMapPath;

	UPROPERTY(BlueprintReadOnly, Category = "MarisSim|Levels")
	FString DefaultWaterClarity = TEXT("PoolClear");
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnMarisHudTelemetryUpdated, const FMarisHudTelemetry&, Telemetry);
