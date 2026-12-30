#pragma once

#include "CoreMinimal.h"
#include "acoustic_c_api.h"

static_assert(ACOUSTIC_API_VERSION == 2, "UEAcousticBridge requires acoustic ABI v2");

struct FAcousticCoreAPI
{
	decltype(&acoustic_create_scene_v2) create_scene = nullptr;
	decltype(&acoustic_destroy_scene) destroy_scene = nullptr;
	decltype(&acoustic_register_materials) register_materials = nullptr;
	decltype(&acoustic_upsert_texture) upsert_texture = nullptr;
	decltype(&acoustic_upsert_mesh) upsert_mesh = nullptr;
	decltype(&acoustic_upsert_instance) upsert_instance = nullptr;
	decltype(&acoustic_update_instance_transforms) update_instance_transforms = nullptr;
	decltype(&acoustic_update_deformable_vertices) update_deformable_vertices = nullptr;
	decltype(&acoustic_update_volume_clouds) update_volume_clouds = nullptr;
	decltype(&acoustic_set_environment) set_environment = nullptr;

	decltype(&acoustic_create_sensor) create_sensor = nullptr;
	decltype(&acoustic_set_advanced_physics) set_advanced_physics = nullptr;
	decltype(&acoustic_update_sensor_config) update_sensor_config = nullptr;
	decltype(&acoustic_render_ping) render_ping = nullptr;
	decltype(&acoustic_destroy_sensor) destroy_sensor = nullptr;
	decltype(&acoustic_get_last_error) get_last_error = nullptr;

	bool IsValid() const
	{
		return create_scene && destroy_scene && register_materials && upsert_texture && upsert_mesh && upsert_instance &&
			   update_instance_transforms && update_deformable_vertices &&
			   update_volume_clouds && set_environment &&
			   create_sensor && set_advanced_physics && update_sensor_config && render_ping &&
			   destroy_sensor && get_last_error;
	}
};

/**
 * @brief Dynamically loads libacoustic_core.so at runtime via RTLD_LOCAL to prevent
 * libstdc++ / libc++ symbol collisions inside Unreal Engine 5.x processes.
 */
class UEACOUSTICBRIDGE_API FAcousticCoreLoader
{
public:
	static FAcousticCoreLoader& Get();

	bool EnsureLoaded(FString& OutError);
	void Unload();

	bool IsLoaded() const { return bLoaded && Api.IsValid(); }
	const FAcousticCoreAPI& GetApi() const { return Api; }
	FString GetLastErrorString() const;

private:
	FAcousticCoreLoader() = default;
	~FAcousticCoreLoader() { Unload(); }

	void* CoreHandle = nullptr;
	void* CudartHandle = nullptr;
	bool bLoaded = false;
	FAcousticCoreAPI Api;
};
