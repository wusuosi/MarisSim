#pragma once

#include "CoreMinimal.h"
#include "AcousticWaterEnvironment.h"
#include "Widgets/SCompoundWidget.h"

class UMarisFrontendSubsystem;

class SMarisPauseMenuWidget : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SMarisPauseMenuWidget) {}
		SLATE_ARGUMENT(UMarisFrontendSubsystem*, Subsystem)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;

private:
	FReply OnResumeClicked();
	FReply OnCycleWaterClicked();
	FReply OnToggleLedClicked();
	FReply OnResetPoseClicked();
	FReply OnMainMenuClicked();
	FReply OnQuitClicked();

	TWeakObjectPtr<UMarisFrontendSubsystem> Subsystem;
};
