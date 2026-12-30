#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "MarisHudTypes.h"
#include "maris_runtime_c_api.h"
#include "MarisIpcGameInstanceSubsystem.generated.h"

UCLASS()
class MARISSIMCORE_API UMarisIpcGameInstanceSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Deinitialize() override;

	MarisIpcServerHandle GetOrCreateIpcServer(const FString& InSessionId, FString& OutError);
	MarisIpcServerHandle GetIpcServer() const { return IpcServer; }
	const FString& GetSessionId() const { return SessionId; }
	bool IsIpcActive() const { return IpcServer != nullptr; }

	void SetClientHandshaken(bool bHandshaken) { bClientHandshaken = bHandshaken; }
	bool IsClientHandshaken() const { return bClientHandshaken; }

	void BeginPendingLevelLoad(
		uint64 InReqId,
		const FString& InTargetMapPath,
		const FString& InWaterClarity,
		const FString& InSpawnJson);
	bool ConsumePendingLevelLoad(
		uint64& OutReqId,
		FString& OutTargetMapPath,
		FString& OutWaterClarity,
		FString& OutSpawnJson);
	bool HasPendingLevelLoad() const { return bHasPendingLoadLevel; }

	UFUNCTION(BlueprintCallable, Category = "MarisSim|Levels")
	void RegisterLevelMetadata(const FMarisLevelInfo& Info);

	UFUNCTION(BlueprintCallable, Category = "MarisSim|Levels")
	TArray<FMarisLevelInfo> DiscoverLevels() const;

private:
	MarisIpcServerHandle IpcServer = nullptr;
	FString SessionId;
	bool bClientHandshaken = false;

	bool bHasPendingLoadLevel = false;
	uint64 PendingLoadLevelReqId = 0;
	FString PendingTargetMapPath;
	FString PendingWaterClarity;
	FString PendingSpawnJson;

	UPROPERTY(Transient)
	TMap<FString, FMarisLevelInfo> RegisteredLevels;
};
