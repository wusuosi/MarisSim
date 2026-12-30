#include "MarisIpcGameInstanceSubsystem.h"
#include "MarisRuntimeLoader.h"
#include "MarisSimCoreModule.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"

void UMarisIpcGameInstanceSubsystem::Deinitialize()
{
	if (IpcServer && FMarisRuntimeLoader::Get().IsLoaded())
	{
		FMarisRuntimeLoader::Get().Api().ipc_server_destroy(IpcServer);
		IpcServer = nullptr;
	}
	bClientHandshaken = false;
	bHasPendingLoadLevel = false;
	SessionId.Empty();
	Super::Deinitialize();
}

MarisIpcServerHandle UMarisIpcGameInstanceSubsystem::GetOrCreateIpcServer(const FString& InSessionId, FString& OutError)
{
	if (IpcServer)
	{
		return IpcServer;
	}
	if (InSessionId.IsEmpty())
	{
		OutError = TEXT("Empty SessionId");
		return nullptr;
	}
	if (!FMarisRuntimeLoader::Get().EnsureLoaded(OutError))
	{
		return nullptr;
	}

	constexpr uint64 ShmBytes = 64ull * 1024ull * 1024ull;
	IpcServer = FMarisRuntimeLoader::Get().Api().ipc_server_create(TCHAR_TO_UTF8(*InSessionId), ShmBytes, 64);
	if (!IpcServer)
	{
		OutError = FString::Printf(TEXT("ipc_server_create(%s) failed"), *InSessionId);
		return nullptr;
	}
	SessionId = InSessionId;
	UE_LOG(LogMarisSim, Log, TEXT("UMarisIpcGameInstanceSubsystem: created persistent IPC server (session=%s)."), *SessionId);
	return IpcServer;
}

void UMarisIpcGameInstanceSubsystem::BeginPendingLevelLoad(
	uint64 InReqId,
	const FString& InTargetMapPath,
	const FString& InWaterClarity,
	const FString& InSpawnJson)
{
	bHasPendingLoadLevel = true;
	PendingLoadLevelReqId = InReqId;
	PendingTargetMapPath = InTargetMapPath;
	PendingWaterClarity = InWaterClarity;
	PendingSpawnJson = InSpawnJson;
}

bool UMarisIpcGameInstanceSubsystem::ConsumePendingLevelLoad(
	uint64& OutReqId,
	FString& OutTargetMapPath,
	FString& OutWaterClarity,
	FString& OutSpawnJson)
{
	if (!bHasPendingLoadLevel)
	{
		return false;
	}
	bHasPendingLoadLevel = false;
	OutReqId = PendingLoadLevelReqId;
	OutTargetMapPath = PendingTargetMapPath;
	OutWaterClarity = PendingWaterClarity;
	OutSpawnJson = PendingSpawnJson;
	PendingLoadLevelReqId = 0;
	PendingTargetMapPath.Empty();
	PendingWaterClarity.Empty();
	PendingSpawnJson.Empty();
	return true;
}

void UMarisIpcGameInstanceSubsystem::RegisterLevelMetadata(const FMarisLevelInfo& Info)
{
	if (!Info.UeMapPath.IsEmpty())
	{
		RegisteredLevels.Add(Info.UeMapPath, Info);
	}
}

TArray<FMarisLevelInfo> UMarisIpcGameInstanceSubsystem::DiscoverLevels() const
{
	TMap<FString, FMarisLevelInfo> ByMapPath;

	auto AddDiscoveredMap = [&ByMapPath, this](const FString& MapLongPath, const FString& FallbackId)
	{
		if (MapLongPath.IsEmpty())
		{
			return;
		}
		if (const FMarisLevelInfo* Override = RegisteredLevels.Find(MapLongPath))
		{
			ByMapPath.Add(MapLongPath, *Override);
			return;
		}
		FMarisLevelInfo Info;
		Info.UeMapPath = MapLongPath;
		Info.LevelId = FallbackId;
		Info.DisplayName = FallbackId;
		if (MapLongPath.Contains(TEXT("CalibrationPool"), ESearchCase::IgnoreCase))
		{
			Info.LevelId = TEXT("calibration_pool");
			Info.DisplayName = TEXT("Calibration Pool");
			Info.DefaultWaterClarity = TEXT("PoolClear");
		}
		else if (MapLongPath.Contains(TEXT("IndustrialTestPool"), ESearchCase::IgnoreCase))
		{
			Info.DefaultWaterClarity = TEXT("PoolClear");
		}
		else if (MapLongPath.Contains(TEXT("Estuary"), ESearchCase::IgnoreCase) || MapLongPath.Contains(TEXT("Harbor"), ESearchCase::IgnoreCase))
		{
			Info.DefaultWaterClarity = TEXT("CoastalHarbor");
		}
		else
		{
			Info.DefaultWaterClarity = TEXT("PoolClear");
		}
		ByMapPath.Add(MapLongPath, Info);
	};

	auto ScanDirectory = [&AddDiscoveredMap](const FString& ContentDir, const FString& MountPrefix)
	{
		if (!IFileManager::Get().DirectoryExists(*ContentDir))
		{
			return;
		}
		TArray<FString> MapFiles;
		IFileManager::Get().FindFilesRecursive(MapFiles, *ContentDir, TEXT("*.umap"), true, false);
		FString NormContent = ContentDir;
		FPaths::NormalizeDirectoryName(NormContent);
		for (const FString& FilePath : MapFiles)
		{
			FString Rel = FilePath;
			FPaths::NormalizeFilename(Rel);
			if (!FPaths::MakePathRelativeTo(Rel, *(NormContent / TEXT(""))))
			{
				continue;
			}
			const FString RelNoExt = FPaths::ChangeExtension(Rel, TEXT(""));
			FString Prefix = MountPrefix;
			if (!Prefix.EndsWith(TEXT("/")))
			{
				Prefix += TEXT("/");
			}
			const FString MapLongPath = Prefix + RelNoExt;
			const FString BaseName = FPaths::GetBaseFilename(RelNoExt);
			AddDiscoveredMap(MapLongPath, BaseName);
		}
	};

	// Scan project /Game/ content
	ScanDirectory(FPaths::ProjectContentDir(), TEXT("/Game/"));

	// Scan all enabled plugins that can contain content (including UEAcousticBridge & MarisEnvironments)
	for (const TSharedRef<IPlugin>& Plugin : IPluginManager::Get().GetEnabledPlugins())
	{
		if (Plugin->CanContainContent())
		{
			ScanDirectory(Plugin->GetContentDir(), Plugin->GetMountedAssetPath());
		}
	}

	// Include any explicit overrides that may not exist as loose files (e.g. cooked/custom)
	for (const auto& Pair : RegisteredLevels)
	{
		ByMapPath.FindOrAdd(Pair.Key) = Pair.Value;
	}

	TArray<FMarisLevelInfo> Out;
	ByMapPath.GenerateValueArray(Out);
	Out.Sort([](const FMarisLevelInfo& A, const FMarisLevelInfo& B)
	{
		return A.UeMapPath < B.UeMapPath;
	});
	return Out;
}
