#pragma once

#include "CoreMinimal.h"
#include "AcousticWaterEnvironment.h"
#include "Widgets/SCompoundWidget.h"

class UMarisFrontendSubsystem;
class UTexture2D;

class SMarisMissionHUDWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SMarisMissionHUDWidget) {}
		SLATE_ARGUMENT(UMarisFrontendSubsystem*, Subsystem)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void SetSonarTexture(UTexture2D* InSonarTex);

private:
	FReply OnSelectWaterClarity(EAcousticWaterClarityPreset Preset);
	FReply OnToggleLedClicked();
	FReply OnResetPoseClicked();
	FReply OnToggleEngineeringClicked();

	TWeakObjectPtr<UMarisFrontendSubsystem> Subsystem;
	TSharedPtr<struct FSlateBrush> SonarBrush;
};
