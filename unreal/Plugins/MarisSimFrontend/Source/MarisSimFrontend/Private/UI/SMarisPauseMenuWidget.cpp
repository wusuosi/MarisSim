#include "UI/SMarisPauseMenuWidget.h"
#include "UI/MarisStyleA.h"
#include "MarisFrontendSubsystem.h"
#include "MarisLevelRegistry.h"
#include "InputCoreTypes.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

void SMarisPauseMenuWidget::Construct(const FArguments& InArgs)
{
	Subsystem = InArgs._Subsystem;

	static const FButtonStyle PrimaryBtn = MarisStyleA::MakeMenuItemStyle(true);
	static const FButtonStyle NormalBtn = MarisStyleA::MakeMenuItemStyle(false);
	static const FSlateRoundedBoxBrush PanelBrush(
		FLinearColor(0.015f, 0.05f, 0.085f, 0.88f),
		10.0f,
		MarisStyleA::CyanGlow,
		1.5f);

	auto MakeBtn = [&](const TAttribute<FText>& LabelAttr, const FButtonStyle& Style, FOnClicked Handler) -> TSharedRef<SWidget>
	{
		return SNew(SBox)
			.WidthOverride(320.0f)
			[
				SNew(SButton)
				.ButtonStyle(&Style)
				.OnClicked(Handler)
				[
					SNew(SBox)
					.HAlign(HAlign_Center)
					[
						SNew(STextBlock)
						.Text(LabelAttr)
						.Font(MarisStyleA::FontRegular(16))
						.ColorAndOpacity(MarisStyleA::TextPrimary)
					]
				]
			];
	};

	ChildSlot
	[
		SNew(SOverlay)

		+ SOverlay::Slot()
		[
			SNew(SBorder)
			.BorderImage(MarisStyleA::WhiteBrush())
			.BorderBackgroundColor(FLinearColor(0.0f, 0.015f, 0.03f, 0.65f))
		]

		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SNew(SBorder)
			.BorderImage(&PanelBrush)
			.Padding(FMargin(36.0f, 30.0f))
			[
				SNew(SVerticalBox)

				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(FMargin(0.0f, 0.0f, 0.0f, 6.0f))
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("MISSION PAUSED")))
					.Font(MarisStyleA::FontBold(24))
					.ColorAndOpacity(MarisStyleA::TextPrimary)
				]

				+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(FMargin(0.0f, 0.0f, 0.0f, 22.0f))
				[
					SNew(STextBlock)
					.Font(MarisStyleA::FontRegular(12))
					.ColorAndOpacity(MarisStyleA::TextSecondary)
					.Text_Lambda([this]()
					{
						return Subsystem.IsValid()
							? FText::FromString(Subsystem->GetActiveLevelTitle())
							: FText::GetEmpty();
					})
				]

				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 10.0f))
				[
					MakeBtn(TAttribute<FText>::CreateLambda([]() { return FText::FromString(TEXT("Resume Mission")); }),
						PrimaryBtn, FOnClicked::CreateSP(this, &SMarisPauseMenuWidget::OnResumeClicked))
				]

				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 10.0f))
				[
					MakeBtn(TAttribute<FText>::CreateLambda([this]()
					{
						const FString W = Subsystem.IsValid()
							? FMarisLevelRegistry::WaterClarityToString(Subsystem->GetRuntimeWaterClarity())
							: TEXT("PoolClear");
						return FText::FromString(FString::Printf(TEXT("Water Clarity: %s"), *W));
					}), NormalBtn, FOnClicked::CreateSP(this, &SMarisPauseMenuWidget::OnCycleWaterClicked))
				]

				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 10.0f))
				[
					MakeBtn(TAttribute<FText>::CreateLambda([this]()
					{
						const bool bLed = Subsystem.IsValid() && Subsystem->IsPawnLedEnabled();
						return FText::FromString(bLed ? TEXT("LED Lights: ON") : TEXT("LED Lights: OFF"));
					}), NormalBtn, FOnClicked::CreateSP(this, &SMarisPauseMenuWidget::OnToggleLedClicked))
				]

				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 10.0f))
				[
					MakeBtn(TAttribute<FText>::CreateLambda([]() { return FText::FromString(TEXT("Reset Rover Pose")); }),
						NormalBtn, FOnClicked::CreateSP(this, &SMarisPauseMenuWidget::OnResetPoseClicked))
				]

				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 10.0f))
				[
					MakeBtn(TAttribute<FText>::CreateLambda([]() { return FText::FromString(TEXT("Return to Main Menu")); }),
						NormalBtn, FOnClicked::CreateSP(this, &SMarisPauseMenuWidget::OnMainMenuClicked))
				]

				+ SVerticalBox::Slot().AutoHeight()
				[
					MakeBtn(TAttribute<FText>::CreateLambda([]() { return FText::FromString(TEXT("Quit Game")); }),
						NormalBtn, FOnClicked::CreateSP(this, &SMarisPauseMenuWidget::OnQuitClicked))
				]
			]
		]
	];
}

FReply SMarisPauseMenuWidget::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	if (InKeyEvent.GetKey() == EKeys::Escape)
	{
		return OnResumeClicked();
	}
	return SCompoundWidget::OnKeyDown(MyGeometry, InKeyEvent);
}

FReply SMarisPauseMenuWidget::OnResumeClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->SetPauseMenuOpen(false);
	}
	return FReply::Handled();
}

FReply SMarisPauseMenuWidget::OnCycleWaterClicked()
{
	if (Subsystem.IsValid())
	{
		static const EAcousticWaterClarityPreset Order[] = {
			EAcousticWaterClarityPreset::PoolClear,
			EAcousticWaterClarityPreset::OpenOcean,
			EAcousticWaterClarityPreset::CoastalHarbor,
			EAcousticWaterClarityPreset::TurbidEstuary,
			EAcousticWaterClarityPreset::SiltStorm
		};
		const EAcousticWaterClarityPreset Cur = Subsystem->GetRuntimeWaterClarity();
		int32 NextIdx = 0;
		for (int32 i = 0; i < UE_ARRAY_COUNT(Order); ++i)
		{
			if (Order[i] == Cur)
			{
				NextIdx = (i + 1) % UE_ARRAY_COUNT(Order);
				break;
			}
		}
		Subsystem->SetRuntimeWaterClarity(Order[NextIdx]);
	}
	return FReply::Handled();
}

FReply SMarisPauseMenuWidget::OnToggleLedClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->TogglePawnLed();
	}
	return FReply::Handled();
}

FReply SMarisPauseMenuWidget::OnResetPoseClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->ResetPawnPose();
		Subsystem->SetPauseMenuOpen(false);
	}
	return FReply::Handled();
}

FReply SMarisPauseMenuWidget::OnMainMenuClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->ReturnToMainMenu();
	}
	return FReply::Handled();
}

FReply SMarisPauseMenuWidget::OnQuitClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->RequestQuitGame();
	}
	return FReply::Handled();
}
