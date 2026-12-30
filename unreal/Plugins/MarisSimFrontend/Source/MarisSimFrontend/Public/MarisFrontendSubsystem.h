#pragma once

#include "CoreMinimal.h"
#include "AcousticWaterEnvironment.h"
#include "MarisLevelRegistry.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "MarisFrontendSubsystem.generated.h"

class AMarisInteractivePawn;
class SMarisLevelSelectWidget;
class SMarisMainMenuWidget;
class SMarisMissionHUDWidget;
class SMarisPauseMenuWidget;
class SWidget;

UENUM()
enum class EMarisFrontendScreen : uint8
{
	None,
	MainMenu,
	LevelSelect,
	InMission
};

UCLASS()
class MARISSIMFRONTEND_API UMarisFrontendSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	static bool IsHeadlessOrBypassed();

	void RefreshLevels();
	const TArray<FMarisLevelEntry>& GetLevels() const { return Levels; }

	void ShowMainMenu();
	void ShowLevelSelect();
	void StartQuickMission();
	void LaunchLevel(int32 LevelIndex, const FString& VehicleConfig, EAcousticWaterClarityPreset WaterPreset);
	void ReturnToMainMenu();
	void ReturnToLevelSelect();
	void RequestQuitGame();

	void TogglePauseMenu();
	void SetPauseMenuOpen(bool bOpen);
	bool IsPauseMenuOpen() const { return bPauseMenuOpen; }

	void ToggleEngineeringOverlay();
	bool IsEngineeringOverlayOpen() const { return bEngineeringOverlayOpen; }

	void SetRuntimeWaterClarity(EAcousticWaterClarityPreset Preset);
	EAcousticWaterClarityPreset GetRuntimeWaterClarity() const { return ActiveWaterPreset; }

	void TogglePawnLed();
	bool IsPawnLedEnabled() const;
	void ResetPawnPose();

	const FString& GetSelectedVehicle() const { return SelectedVehicle; }
	void SetSelectedVehicle(const FString& InVehicle) { SelectedVehicle = InVehicle; }

	AMarisInteractivePawn* GetInteractivePawn() const { return InteractivePawn.Get(); }
	const FString& GetActiveLevelTitle() const { return ActiveLevelTitle; }

private:
	void OnPostLoadMap(UWorld* LoadedWorld);
	void ClearAllViewportWidgets();
	void SetRootWidget(const TSharedPtr<SWidget>& Widget, int32 ZOrder);
	void ApplyInputModeForUI();
	void ApplyInputModeForMission();
	void ApplyWaterPresetToWorld(UWorld* World, EAcousticWaterClarityPreset Preset);
	void SetupMainMenuCamera(UWorld* World);
	void SetupMissionPawn(UWorld* World);

	TArray<FMarisLevelEntry> Levels;
	int32 SelectedLevelIndex = 0;
	FString SelectedVehicle = TEXT("BlueROV2 Heavy 8T");
	EAcousticWaterClarityPreset ActiveWaterPreset = EAcousticWaterClarityPreset::PoolClear;
	FString ActiveLevelTitle = TEXT("Calibration Pool");
	FVector PendingSpawnLocationM = FVector(-4.2f, 0.0f, -2.5f);
	FRotator PendingSpawnRotation = FRotator::ZeroRotator;
	bool bHasPendingMissionConfig = false;

	EMarisFrontendScreen CurrentScreen = EMarisFrontendScreen::None;
	bool bPauseMenuOpen = false;
	bool bEngineeringOverlayOpen = false;

	TSharedPtr<SWidget> ActiveRootWidget;
	TSharedPtr<SWidget> ActivePauseWidget;
	TSharedPtr<SMarisMainMenuWidget> MainMenuWidget;
	TSharedPtr<SMarisLevelSelectWidget> LevelSelectWidget;
	TSharedPtr<SMarisMissionHUDWidget> MissionHUDWidget;
	TSharedPtr<SMarisPauseMenuWidget> PauseMenuWidget;

	TWeakObjectPtr<AMarisInteractivePawn> InteractivePawn;
	FDelegateHandle PostLoadMapHandle;
};
