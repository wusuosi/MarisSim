#pragma once

#include "CoreMinimal.h"
#include "maris_runtime_c_api.h"

struct MARISSIMCORE_API FMarisRuntimeApi
{
	uint32_t (*runtime_api_version)() = nullptr;
	MarisIpcServerHandle (*ipc_server_create)(const char*, uint64_t, uint32_t) = nullptr;
	void (*ipc_server_destroy)(MarisIpcServerHandle) = nullptr;
	int32_t (*ipc_server_register_slot)(MarisIpcServerHandle, const char*, const char*, uint32_t, uint32_t, const uint32_t*, uint64_t*, uint64_t*) = nullptr;
	void* (*ipc_server_slot_ptr)(MarisIpcServerHandle, int32_t) = nullptr;
	int32_t (*ipc_server_commit_slot)(MarisIpcServerHandle, int32_t, uint64_t, uint64_t) = nullptr;
	int32_t (*ipc_server_poll_command)(MarisIpcServerHandle, int32_t, uint16_t*, uint64_t*, char*, uint32_t) = nullptr;
	int32_t (*ipc_server_send_reply)(MarisIpcServerHandle, uint16_t, uint64_t, const char*) = nullptr;

	MarisHydroHandle (*hydro_create_from_json)(const char*) = nullptr;
	void (*hydro_destroy)(MarisHydroHandle) = nullptr;
	void (*hydro_reset)(MarisHydroHandle) = nullptr;
	int32_t (*hydro_compute_wrench)(MarisHydroHandle, const double*, const double*, uint32_t, double, double*) = nullptr;

	MarisNoiseHandle (*sensor_noise_create)(uint64_t) = nullptr;
	void (*sensor_noise_destroy)(MarisNoiseHandle) = nullptr;
	int32_t (*sensor_noise_imu)(MarisNoiseHandle, const double*, const double*, double, double, double, double, double, double*, double*) = nullptr;
	int32_t (*sensor_noise_dvl)(MarisNoiseHandle, const double*, double, double, double, double, double, double, double*, double*, int32_t*) = nullptr;
	int32_t (*sensor_noise_depth)(MarisNoiseHandle, double, double, double*) = nullptr;
	int32_t (*sensor_noise_usbl)(MarisNoiseHandle, const double*, double, double, double, double, double*, int32_t*) = nullptr;

	bool IsComplete() const
	{
		return runtime_api_version && ipc_server_create && ipc_server_destroy &&
			ipc_server_register_slot && ipc_server_slot_ptr && ipc_server_commit_slot &&
			ipc_server_poll_command && ipc_server_send_reply &&
			hydro_create_from_json && hydro_destroy && hydro_reset && hydro_compute_wrench &&
			sensor_noise_create && sensor_noise_destroy &&
			sensor_noise_imu && sensor_noise_dvl && sensor_noise_depth && sensor_noise_usbl;
	}
};

class MARISSIMCORE_API FMarisRuntimeLoader
{
public:
	static FMarisRuntimeLoader& Get();
	bool EnsureLoaded(FString& OutError);
	bool IsLoaded() const { return bLoaded; }
	const FMarisRuntimeApi& Api() const { return LoadedApi; }

private:
	FMarisRuntimeLoader() = default;
	bool bLoaded = false;
	void* LibHandle = nullptr;
	FMarisRuntimeApi LoadedApi;
};
