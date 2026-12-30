#pragma once

#include "CoreMinimal.h"
#include "AcousticWaterEnvironment.h"
#include "UObject/StrongObjectPtr.h"

class UTexture2D;
struct FSlateBrush;

struct MARISSIMFRONTEND_API FMarisLevelEntry
{
	FString LevelId;
	FString PluginName;
	int32 SortOrder = 100;
	FString DisplayName;
	FString Subtitle;
	FString Description;
	FString UeMapPath;
	FString ThumbnailAbsPath;
	FString BackdropAbsPath;
	TArray<FString> FeatureBadges;
	TArray<FString> SupportedVehicles;
	EAcousticWaterClarityPreset DefaultWaterClarity = EAcousticWaterClarityPreset::PoolClear;
	FVector DefaultSpawnLocationM = FVector(-4.2f, 0.0f, -2.5f);
	FRotator DefaultSpawnRotation = FRotator::ZeroRotator;
	bool bIsPlayable = false;

	TStrongObjectPtr<UTexture2D> ThumbnailTexture;
	TSharedPtr<FSlateBrush> ThumbnailBrush;
	TStrongObjectPtr<UTexture2D> BackdropTexture;
	TSharedPtr<FSlateBrush> BackdropBrush;
};

class MARISSIMFRONTEND_API FMarisLevelRegistry
{
public:
	static TArray<FMarisLevelEntry> DiscoverLevels();
	static EAcousticWaterClarityPreset ParseWaterClarity(const FString& Name);
	static FString WaterClarityToString(EAcousticWaterClarityPreset Preset);
	static bool LoadBrushFromImageFile(
		const FString& AbsPath,
		TStrongObjectPtr<UTexture2D>& OutTex,
		TSharedPtr<FSlateBrush>& OutBrush);

private:
	static bool ParseManifestFile(
		const FString& FilePath,
		const FString& BaseDir,
		FMarisLevelEntry& OutEntry);
	static bool ParseManifestObject(
		const TSharedPtr<class FJsonObject>& Obj,
		const FString& BaseDir,
		FMarisLevelEntry& OutEntry);
};
