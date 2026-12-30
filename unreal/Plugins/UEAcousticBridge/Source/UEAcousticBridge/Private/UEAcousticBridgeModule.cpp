#include "UEAcousticBridgeModule.h"
#include "AcousticCoreLoader.h"

DEFINE_LOG_CATEGORY(LogUEAcousticBridge);

void FUEAcousticBridgeModule::StartupModule()
{
	UE_LOG(LogUEAcousticBridge, Log, TEXT("UEAcousticBridge module started."));
}

void FUEAcousticBridgeModule::ShutdownModule()
{
	FAcousticCoreLoader::Get().Unload();
	UE_LOG(LogUEAcousticBridge, Log, TEXT("UEAcousticBridge module shutdown."));
}

IMPLEMENT_MODULE(FUEAcousticBridgeModule, UEAcousticBridge)
