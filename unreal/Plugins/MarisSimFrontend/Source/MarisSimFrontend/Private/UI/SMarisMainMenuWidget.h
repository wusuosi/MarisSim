#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"

class UMarisFrontendSubsystem;

class SMarisMainMenuWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SMarisMainMenuWidget) {}
		SLATE_ARGUMENT(UMarisFrontendSubsystem*, Subsystem)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	FReply OnStartMissionClicked();
	FReply OnLevelSelectClicked();
	FReply OnSettingsClicked();
	FReply OnQuitClicked();
	FReply OnCloseSettingsClicked();

	TWeakObjectPtr<UMarisFrontendSubsystem> Subsystem;
	bool bShowSettingsPanel = false;
};
