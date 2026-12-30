#include "MarisSimFrontendModule.h"

DEFINE_LOG_CATEGORY(LogMarisFrontend);

void FMarisSimFrontendModule::StartupModule()
{
	UE_LOG(LogMarisFrontend, Log, TEXT("MarisSimFrontend module started."));
}

void FMarisSimFrontendModule::ShutdownModule()
{
	UE_LOG(LogMarisFrontend, Log, TEXT("MarisSimFrontend module shut down."));
}

IMPLEMENT_MODULE(FMarisSimFrontendModule, MarisSimFrontend)
