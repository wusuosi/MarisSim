#if WITH_EDITOR && WITH_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "AcousticWaterEnvironment.h"
#include "MarisMainMenuSceneActor.h"
#include "MarisSimFrontendModule.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/World.h"
#include "Factories/WorldFactory.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace
{
	UPackage* PrepareCleanMapPkg(const FString& LongPackageName)
	{
		if (UPackage* Existing = FindPackage(nullptr, *LongPackageName))
		{
			ResetLoaders(Existing);
		}
		const FString Filename = FPackageName::LongPackageNameToFilename(LongPackageName, FPackageName::GetMapPackageExtension());
		if (IFileManager::Get().FileExists(*Filename))
		{
			IFileManager::Get().Delete(*Filename, false, true);
		}
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(Filename), true);
		return CreatePackage(*LongPackageName);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FMarisBuildMainMenuLevelTest,
	"MarisSimFrontend.BuildMainMenuLevel",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMarisBuildMainMenuLevelTest::RunTest(const FString& Parameters)
{
	const FString MapPkgName = TEXT("/MarisSimFrontend/Maps/L_MainMenu");
	UPackage* MapPkg = PrepareCleanMapPkg(MapPkgName);

	UWorldFactory* WorldFactory = NewObject<UWorldFactory>();
	WorldFactory->bInformEngineOfWorld = false;
	WorldFactory->bCreateWorldPartition = false;
	WorldFactory->WorldType = EWorldType::Inactive;

	UWorld* MenuWorld = Cast<UWorld>(WorldFactory->FactoryCreateNew(
		UWorld::StaticClass(), MapPkg, TEXT("L_MainMenu"), RF_Public | RF_Standalone, nullptr, GWarn));
	TestNotNull(TEXT("L_MainMenu UWorld created"), MenuWorld);
	if (!MenuWorld)
	{
		return false;
	}

	// 1. Cinematic Camera looking towards seabed pipeline & hovering BlueROV2
	ACameraActor* Cam = MenuWorld->SpawnActor<ACameraActor>(
		FVector(0.0, -40.0, -300.0), FRotator(-9.0f, 16.0f, 0.0f));
	TestNotNull(TEXT("MainMenu Camera spawned"), Cam);
	if (Cam && Cam->GetCameraComponent())
	{
		Cam->GetCameraComponent()->FieldOfView = 72.0f;
	}

	// 2. Deep-sea volumetric directional light
	ADirectionalLight* Sun = MenuWorld->SpawnActor<ADirectionalLight>(
		FVector(0.0, 0.0, 500.0), FRotator(-72.0f, 25.0f, 0.0f));
	if (Sun && Sun->GetLightComponent())
	{
		Sun->GetLightComponent()->SetIntensity(3.5f);
		Sun->GetLightComponent()->SetLightColor(FLinearColor(0.22f, 0.78f, 0.92f));
	}

	// 3. ExponentialHeightFog with volumetric scattering for underwater god rays
	AExponentialHeightFog* Fog = MenuWorld->SpawnActor<AExponentialHeightFog>(
		FVector::ZeroVector, FRotator::ZeroRotator);
	if (Fog && Fog->GetComponent())
	{
		Fog->GetComponent()->SetFogDensity(0.028f);
		Fog->GetComponent()->SetFogInscatteringColor(FLinearColor(0.015f, 0.11f, 0.16f));
		Fog->GetComponent()->SetVolumetricFog(true);
		Fog->GetComponent()->SetVolumetricFogScatteringDistribution(0.65f);
		Fog->GetComponent()->SetVolumetricFogExtinctionScale(1.4f);
	}

	// 4. Unified opto-acoustic water medium (OpenOcean preset)
	AAcousticWaterEnvironment* WaterEnv = MenuWorld->SpawnActor<AAcousticWaterEnvironment>(
		FVector::ZeroVector, FRotator::ZeroRotator);
	if (WaterEnv)
	{
		WaterEnv->ClarityPreset = EAcousticWaterClarityPreset::OpenOcean;
		WaterEnv->WaterSurfaceZCm = 200.0f;
		WaterEnv->MarineSnowDensity = 0.55f;
	}

	// 5. Procedural BlueROV2 & seabed pipeline diorama actor
	AMarisMainMenuSceneActor* Diorama = MenuWorld->SpawnActor<AMarisMainMenuSceneActor>(
		FVector::ZeroVector, FRotator::ZeroRotator);
	TestNotNull(TEXT("MainMenu Diorama spawned"), Diorama);

	FAssetRegistryModule::AssetCreated(MenuWorld);
	MapPkg->MarkPackageDirty();

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	const FString Filename = FPackageName::LongPackageNameToFilename(MapPkgName, FPackageName::GetMapPackageExtension());
	const bool bSaved = UPackage::SavePackage(MapPkg, MenuWorld, *Filename, SaveArgs);
	TestTrue(TEXT("Saved L_MainMenu.umap"), bSaved);

	UE_LOG(LogMarisFrontend, Log, TEXT("Saved L_MainMenu.umap to %s"), *Filename);
	return bSaved;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
