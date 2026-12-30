#include "MarisRuntimeLoader.h"
#include "MarisSimCoreModule.h"
#include "HAL/PlatformMisc.h"
#include "Misc/Paths.h"

#if PLATFORM_LINUX
#include <dlfcn.h>
#endif

FMarisRuntimeLoader& FMarisRuntimeLoader::Get()
{
	static FMarisRuntimeLoader Instance;
	return Instance;
}

bool FMarisRuntimeLoader::EnsureLoaded(FString& OutError)
{
	if (bLoaded)
	{
		return true;
	}

#if PLATFORM_LINUX
	TArray<FString> Candidates;
	const FString EnvLib = FPlatformMisc::GetEnvironmentVariable(TEXT("MARIS_RUNTIME_LIB"));
	if (!EnvLib.IsEmpty())
	{
		Candidates.Add(EnvLib);
	}

	const FString ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	auto CollapseCopy = [](FString Path) -> FString
	{
		FPaths::CollapseRelativeDirectories(Path);
		return Path;
	};
	Candidates.Add(CollapseCopy(FPaths::Combine(ProjectDir, TEXT("../runtime/target/release/libmaris_runtime.so"))));
	Candidates.Add(CollapseCopy(FPaths::Combine(ProjectDir, TEXT("../runtime/target/debug/libmaris_runtime.so"))));

	FString FoundLib;
	for (const FString& Cand : Candidates)
	{
		if (FPaths::FileExists(Cand))
		{
			FoundLib = Cand;
			break;
		}
	}
	if (FoundLib.IsEmpty())
	{
		OutError = TEXT("Could not locate libmaris_runtime.so. Build MarisSim/runtime or set MARIS_RUNTIME_LIB.");
		UE_LOG(LogMarisSim, Error, TEXT("%s"), *OutError);
		return false;
	}

	LibHandle = dlopen(TCHAR_TO_UTF8(*FoundLib), RTLD_NOW | RTLD_LOCAL);
	if (!LibHandle)
	{
		OutError = FString::Printf(TEXT("dlopen(%s) failed: %s"), *FoundLib, UTF8_TO_TCHAR(dlerror()));
		UE_LOG(LogMarisSim, Error, TEXT("%s"), *OutError);
		return false;
	}

	auto Sym = [&](const char* Name, auto& Fn)
	{
		Fn = reinterpret_cast<std::remove_reference_t<decltype(Fn)>>(dlsym(LibHandle, Name));
	};

	Sym("maris_runtime_api_version", LoadedApi.runtime_api_version);
	Sym("maris_ipc_server_create", LoadedApi.ipc_server_create);
	Sym("maris_ipc_server_destroy", LoadedApi.ipc_server_destroy);
	Sym("maris_ipc_server_register_slot", LoadedApi.ipc_server_register_slot);
	Sym("maris_ipc_server_slot_ptr", LoadedApi.ipc_server_slot_ptr);
	Sym("maris_ipc_server_commit_slot", LoadedApi.ipc_server_commit_slot);
	Sym("maris_ipc_server_poll_command", LoadedApi.ipc_server_poll_command);
	Sym("maris_ipc_server_send_reply", LoadedApi.ipc_server_send_reply);
	Sym("maris_hydro_create_from_json", LoadedApi.hydro_create_from_json);
	Sym("maris_hydro_destroy", LoadedApi.hydro_destroy);
	Sym("maris_hydro_reset", LoadedApi.hydro_reset);
	Sym("maris_hydro_compute_wrench", LoadedApi.hydro_compute_wrench);
	Sym("maris_sensor_noise_create", LoadedApi.sensor_noise_create);
	Sym("maris_sensor_noise_destroy", LoadedApi.sensor_noise_destroy);
	Sym("maris_sensor_noise_imu", LoadedApi.sensor_noise_imu);
	Sym("maris_sensor_noise_dvl", LoadedApi.sensor_noise_dvl);
	Sym("maris_sensor_noise_depth", LoadedApi.sensor_noise_depth);
	Sym("maris_sensor_noise_usbl", LoadedApi.sensor_noise_usbl);

	if (!LoadedApi.IsComplete())
	{
		OutError = FString::Printf(TEXT("Incomplete symbols in %s"), *FoundLib);
		dlclose(LibHandle);
		LibHandle = nullptr;
		return false;
	}
	if (LoadedApi.runtime_api_version() != MARIS_RUNTIME_API_VERSION)
	{
		OutError = TEXT("maris_runtime ABI version mismatch.");
		dlclose(LibHandle);
		LibHandle = nullptr;
		return false;
	}

	bLoaded = true;
	UE_LOG(LogMarisSim, Log, TEXT("Loaded maris_runtime C ABI from %s"), *FoundLib);
	return true;
#else
	OutError = TEXT("Only Linux is currently supported for maris_runtime.");
	return false;
#endif
}
