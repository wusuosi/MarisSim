#include "MarisSimCoreModule.h"

DEFINE_LOG_CATEGORY(LogMarisSim);

void FMarisSimCoreModule::StartupModule()
{
	UE_LOG(LogMarisSim, Log, TEXT("MarisSimCore module started."));
}

void FMarisSimCoreModule::ShutdownModule()
{
	UE_LOG(LogMarisSim, Log, TEXT("MarisSimCore module shutdown."));
}

IMPLEMENT_MODULE(FMarisSimCoreModule, MarisSimCore)
