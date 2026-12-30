#include "UI/SMarisMainMenuWidget.h"
#include "UI/MarisStyleA.h"
#include "MarisFrontendSubsystem.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

void SMarisMainMenuWidget::Construct(const FArguments& InArgs)
{
	Subsystem = InArgs._Subsystem;

	static const FButtonStyle PrimaryMenuStyle = MarisStyleA::MakeMenuItemStyle(true);
	static const FButtonStyle NormalMenuStyle = MarisStyleA::MakeMenuItemStyle(false);
	static const FButtonStyle CloseBtnStyle = MarisStyleA::MakeGlassButtonStyle(false);
	static const FSlateRoundedBoxBrush SettingsCardBrush(
		FLinearColor(0.015f, 0.055f, 0.09f, 0.90f),
		8.0f,
		MarisStyleA::CyanGlow,
		1.5f);

	auto MakeMenuButton = [&](const FString& Label, const FButtonStyle& BtnStyle, FOnClicked Handler) -> TSharedRef<SWidget>
	{
		return SNew(SBox)
			.WidthOverride(360.0f)
			[
				SNew(SButton)
				.ButtonStyle(&BtnStyle)
				.OnClicked(Handler)
				[
					SNew(STextBlock)
					.Text(FText::FromString(Label))
					.Font(MarisStyleA::FontRegular(20))
					.ColorAndOpacity(MarisStyleA::TextPrimary)
					.ShadowOffset(FVector2D(1.0f, 1.0f))
					.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.7f))
				]
			];
	};

	ChildSlot
	[
		SNew(SOverlay)

		// Subtle left-side dark gradient scrim for crisp AAA readability over live 3D scene
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Fill)
		[
			SNew(SBox)
			.WidthOverride(640.0f)
			[
				SNew(SBorder)
				.BorderImage(MarisStyleA::WhiteBrush())
				.BorderBackgroundColor(FLinearColor(0.008f, 0.025f, 0.045f, 0.56f))
			]
		]

		// Left-aligned Style A Title + Menu Stack
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Center)
		.Padding(FMargin(84.0f, 0.0f, 0.0f, 20.0f))
		[
			SNew(SVerticalBox)

			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("MARISSIM")))
				.Font(MarisStyleA::FontBold(64))
				.ColorAndOpacity(MarisStyleA::TextPrimary)
				.ShadowOffset(FVector2D(2.0f, 2.0f))
				.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.8f))
			]

			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FMargin(4.0f, 4.0f, 0.0f, 44.0f))
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("OPTO-ACOUSTIC UNDERWATER SIMULATOR")))
				.Font(MarisStyleA::FontRegular(14))
				.ColorAndOpacity(MarisStyleA::TextSecondary)
			]

			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 12.0f))
			[
				MakeMenuButton(TEXT("Start Mission"), PrimaryMenuStyle,
					FOnClicked::CreateSP(this, &SMarisMainMenuWidget::OnStartMissionClicked))
			]

			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 12.0f))
			[
				MakeMenuButton(TEXT("Level Select"), NormalMenuStyle,
					FOnClicked::CreateSP(this, &SMarisMainMenuWidget::OnLevelSelectClicked))
			]

			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 12.0f))
			[
				MakeMenuButton(TEXT("Settings & Controls"), NormalMenuStyle,
					FOnClicked::CreateSP(this, &SMarisMainMenuWidget::OnSettingsClicked))
			]

			+ SVerticalBox::Slot().AutoHeight()
			[
				MakeMenuButton(TEXT("Quit Game"), NormalMenuStyle,
					FOnClicked::CreateSP(this, &SMarisMainMenuWidget::OnQuitClicked))
			]
		]

		// Bottom-right subtle version & backend badge
		+ SOverlay::Slot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Bottom)
		.Padding(FMargin(0.0f, 0.0f, 42.0f, 28.0f))
		[
			SNew(STextBlock)
			.Text(FText::FromString(TEXT("UE 5.9  |  OPTIX M1200D FLS  |  FOSSEN 6-DOF")))
			.Font(MarisStyleA::FontRegular(11))
			.ColorAndOpacity(MarisStyleA::TextMuted)
		]

		// Optional Settings / Controls Popover
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SNew(SBox)
			.WidthOverride(560.0f)
			.Visibility_Lambda([this]() { return bShowSettingsPanel ? EVisibility::Visible : EVisibility::Collapsed; })
			[
				SNew(SBorder)
				.BorderImage(&SettingsCardBrush)
				.Padding(FMargin(28.0f))
				[
					SNew(SVerticalBox)

					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 14.0f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("CONTROLS & SYSTEM OVERVIEW")))
						.Font(MarisStyleA::FontBold(18))
						.ColorAndOpacity(MarisStyleA::CyanGlow)
					]

					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 18.0f))
					[
						SNew(STextBlock)
						.AutoWrapText(true)
						.Font(MarisStyleA::FontRegular(13))
						.ColorAndOpacity(MarisStyleA::TextSecondary)
						.Text(FText::FromString(TEXT(
							"W / S / A / D : Surge & Sway\n"
							"E / Q (or Space / C) : Heave Up / Down\n"
							"Right Mouse Drag (or Arrow Keys) : Look Yaw / Pitch\n"
							"Left Shift : Thruster Boost\n"
							"L : Toggle Dual LED Spotlights\n"
							"F2 : Toggle Engineering Sonar & Water Clarity Overlay\n"
							"R : Reset Rover to Spawn Pose\n"
							"ESC : Pause Menu\n\n"
							"Note: Headless Python / ROS 2 / Gymnasium runs (-MarisSession=...) automatically bypass this menu with zero overhead."
						)))
					]

					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
					[
						SNew(SButton)
						.ButtonStyle(&CloseBtnStyle)
						.OnClicked(this, &SMarisMainMenuWidget::OnCloseSettingsClicked)
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Close")))
							.Font(MarisStyleA::FontBold(13))
							.ColorAndOpacity(MarisStyleA::TextPrimary)
						]
					]
				]
			]
		]
	];
}

FReply SMarisMainMenuWidget::OnStartMissionClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->StartQuickMission();
	}
	return FReply::Handled();
}

FReply SMarisMainMenuWidget::OnLevelSelectClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->ShowLevelSelect();
	}
	return FReply::Handled();
}

FReply SMarisMainMenuWidget::OnSettingsClicked()
{
	bShowSettingsPanel = !bShowSettingsPanel;
	return FReply::Handled();
}

FReply SMarisMainMenuWidget::OnCloseSettingsClicked()
{
	bShowSettingsPanel = false;
	return FReply::Handled();
}

FReply SMarisMainMenuWidget::OnQuitClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->RequestQuitGame();
	}
	return FReply::Handled();
}
