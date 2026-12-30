#include "MarisSensorComponent.h"
#include "MarisRuntimeLoader.h"
#include "MarisSimCoreModule.h"

void UMarisSensorComponent::InitFromJson(
	const FString& InAgentId,
	const FString& InSensorId,
	const TSharedPtr<FJsonObject>& Config,
	MarisIpcServerHandle IpcServer)
{
	AgentId = InAgentId;
	SensorId = InSensorId;
}

bool UMarisSensorComponent::RegisterShmSlot(
	MarisIpcServerHandle IpcServer,
	uint32 DType,
	uint32 Ndim,
	const uint32 Shape4[4])
{
	if (!IpcServer || !FMarisRuntimeLoader::Get().IsLoaded())
	{
		return false;
	}
	const FMarisRuntimeApi& Api = FMarisRuntimeLoader::Get().Api();
	uint64_t Offset = 0;
	uint64_t ByteSize = 0;
	const int32 Idx = Api.ipc_server_register_slot(
		IpcServer,
		TCHAR_TO_UTF8(*AgentId),
		TCHAR_TO_UTF8(*SensorId),
		DType,
		Ndim,
		Shape4,
		&Offset,
		&ByteSize);
	if (Idx < 0)
	{
		UE_LOG(LogMarisSim, Error, TEXT("Failed to register SHM slot %s/%s"), *AgentId, *SensorId);
		return false;
	}
	ShmSlotIdx = Idx;
	ShmOffset = Offset;
	ShmByteSize = ByteSize;
	ShmPtr = Api.ipc_server_slot_ptr(IpcServer, Idx);
	return ShmPtr != nullptr;
}
