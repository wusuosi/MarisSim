#pragma once

#include "CoreMinimal.h"
#include "AcousticWaterEnvironment.h"
#include "Widgets/SCompoundWidget.h"

class UMarisFrontendSubsystem;

class SMarisLevelSelectWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SMarisLevelSelectWidget) {}
		SLATE_ARGUMENT(UMarisFrontendSubsystem*, Subsystem)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	FReply OnSelectCard(int32 Index);
	FReply OnDeployClicked();
	FReply OnBackClicked();
	FReply OnCycleVehicleClicked();
	FReply OnCycleWaterClicked();

	TWeakObjectPtr<UMarisFrontendSubsystem> Subsystem;
	int32 SelectedIndex = 0;
	int32 VehicleIdx = 0;
	int32 WaterIdx = 0;

	TArray<FString> VehicleChoices = {
		TEXT("BlueROV2 Heavy 8T"),
		TEXT("BlueROV2 Standard 6T")
	};
	TArray<EAcousticWaterClarityPreset> WaterChoices = {
		EAcousticWaterClarityPreset::PoolClear,
		EAcousticWaterClarityPreset::OpenOcean,
		EAcousticWaterClarityPreset::CoastalHarbor,
		EAcousticWaterClarityPreset::TurbidEstuary,
		EAcousticWaterClarityPreset::SiltStorm
	};
};
