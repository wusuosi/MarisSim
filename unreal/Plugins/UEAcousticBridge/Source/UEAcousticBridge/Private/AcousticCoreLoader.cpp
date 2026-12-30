#include "AcousticCoreLoader.h"
#include "UEAcousticBridgeModule.h"
#include "Misc/Paths.h"
#include "HAL/PlatformMisc.h"

#if PLATFORM_LINUX
#include <dlfcn.h>
#endif

FAcousticCoreLoader& FAcousticCoreLoader::Get()
{
	static FAcousticCoreLoader Instance;
	return Instance;
}

bool FAcousticCoreLoader::EnsureLoaded(FString& OutError)
{
	if (IsLoaded())
	{
		return true;
	}

#if PLATFORM_LINUX
	// Resolve library candidates
	TArray<FString> Candidates;
	FString EnvLib = FPlatformMisc::GetEnvironmentVariable(TEXT("ACOUSTIC_CORE_LIB"));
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
	Candidates.Add(CollapseCopy(FPaths::Combine(ProjectDir, TEXT("../acoustic_core/build/libacoustic_core.so"))));
	Candidates.Add(CollapseCopy(FPaths::Combine(ProjectDir, TEXT("../third_party/ocean-acoustic-fls/build/libacoustic_core.so"))));
	Candidates.Add(CollapseCopy(FPaths::Combine(ProjectDir, TEXT("../../ocean-acoustic-fls/build/libacoustic_core.so"))));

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
		OutError = TEXT("Could not locate libacoustic_core.so. Build third_party/ocean-acoustic-fls/core or set ACOUSTIC_CORE_LIB.");
		UE_LOG(LogUEAcousticBridge, Error, TEXT("%s"), *OutError);
		return false;
	}

	const FString BuildDir = FPaths::GetPath(FoundLib);
	const FString EngineRoot = CollapseCopy(FPaths::Combine(BuildDir, TEXT("..")));

	// ABI v2 loads the sibling PTX. Never inherit a stale profile's launch layout.
	if (!FPaths::FileExists(FPaths::Combine(BuildDir, TEXT("optix_acoustic_trace.ptx"))))
	{
		OutError = TEXT("Missing acoustic ABI v2 PTX beside the shared library");
		return false;
	}

	// Preload libcudart.so.12 from self-contained toolchain if available
	const FString CudartPath = FPaths::Combine(EngineRoot, TEXT(".toolchain/cuda/lib64/libcudart.so.12"));
	if (FPaths::FileExists(CudartPath) && !CudartHandle)
	{
		CudartHandle = dlopen(TCHAR_TO_UTF8(*CudartPath), RTLD_NOW | RTLD_GLOBAL);
		if (!CudartHandle)
		{
			const char* RawErr = dlerror();
			const FString ErrStr = RawErr ? UTF8_TO_TCHAR(RawErr) : TEXT("unknown");
			UE_LOG(LogUEAcousticBridge, Warning, TEXT("Optional preload of %s returned: %s"),
				*CudartPath, *ErrStr);
		}
	}

	// Load with RTLD_LOCAL to keep libstdc++ isolated from UE's libc++
	CoreHandle = dlopen(TCHAR_TO_UTF8(*FoundLib), RTLD_NOW | RTLD_LOCAL);
	if (!CoreHandle)
	{
		const char* DlErr = dlerror();
		OutError = FString::Printf(TEXT("dlopen(%s) failed: %s"), *FoundLib, DlErr ? UTF8_TO_TCHAR(DlErr) : TEXT("unknown"));
		UE_LOG(LogUEAcousticBridge, Error, TEXT("%s"), *OutError);
		return false;
	}

	auto BindSym = [&](const char* Name, auto& FnPtr) -> bool
	{
		void* Sym = dlsym(CoreHandle, Name);
		if (!Sym)
		{
			OutError = FString::Printf(TEXT("Missing symbol %s in %s"), UTF8_TO_TCHAR(Name), *FoundLib);
			return false;
		}
		FnPtr = reinterpret_cast<std::remove_reference_t<decltype(FnPtr)>>(Sym);
		return true;
	};

	bool bOk = true;
	bOk &= BindSym("acoustic_create_scene_v2", Api.create_scene);
	bOk &= BindSym("acoustic_destroy_scene", Api.destroy_scene);
	bOk &= BindSym("acoustic_register_materials", Api.register_materials);
	bOk &= BindSym("acoustic_upsert_texture", Api.upsert_texture);
	bOk &= BindSym("acoustic_upsert_mesh", Api.upsert_mesh);
	bOk &= BindSym("acoustic_upsert_instance", Api.upsert_instance);
	bOk &= BindSym("acoustic_update_instance_transforms", Api.update_instance_transforms);
	bOk &= BindSym("acoustic_update_deformable_vertices", Api.update_deformable_vertices);
	bOk &= BindSym("acoustic_update_volume_clouds", Api.update_volume_clouds);
	bOk &= BindSym("acoustic_set_environment", Api.set_environment);
	bOk &= BindSym("acoustic_create_sensor", Api.create_sensor);
	bOk &= BindSym("acoustic_set_advanced_physics", Api.set_advanced_physics);
	bOk &= BindSym("acoustic_update_sensor_config", Api.update_sensor_config);
	bOk &= BindSym("acoustic_render_ping", Api.render_ping);
	bOk &= BindSym("acoustic_destroy_sensor", Api.destroy_sensor);
	bOk &= BindSym("acoustic_get_last_error", Api.get_last_error);

	if (!bOk || !Api.IsValid())
	{
		Unload();
		UE_LOG(LogUEAcousticBridge, Error, TEXT("%s"), *OutError);
		return false;
	}

	bLoaded = true;
	UE_LOG(LogUEAcousticBridge, Log, TEXT("Loaded libacoustic_core.so from %s"), *FoundLib);
	return true;
#else
	OutError = TEXT("UEAcousticBridge currently supports Linux only.");
	return false;
#endif
}

void FAcousticCoreLoader::Unload()
{
#if PLATFORM_LINUX
	if (CoreHandle)
	{
		dlclose(CoreHandle);
		CoreHandle = nullptr;
	}
	if (CudartHandle)
	{
		dlclose(CudartHandle);
		CudartHandle = nullptr;
	}
#endif
	Api = FAcousticCoreAPI{};
	bLoaded = false;
}

FString FAcousticCoreLoader::GetLastErrorString() const
{
	if (Api.get_last_error)
	{
		const char* Msg = Api.get_last_error();
		if (Msg)
		{
			return UTF8_TO_TCHAR(Msg);
		}
	}
	return TEXT("");
}
