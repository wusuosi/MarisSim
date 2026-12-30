#include "UI/SMarisLevelSelectWidget.h"
#include "UI/MarisStyleA.h"
#include "MarisFrontendSubsystem.h"
#include "MarisLevelRegistry.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

void SMarisLevelSelectWidget::Construct(const FArguments& InArgs)
{
	Subsystem = InArgs._Subsystem;

	static const FButtonStyle DeployBtnStyle = MarisStyleA::MakeGlassButtonStyle(true);
	static const FButtonStyle PillBtnStyle = MarisStyleA::MakeGlassButtonStyle(false);
	static const FButtonStyle CardBtnStyle = []()
	{
		FButtonStyle S;
		S.SetNormal(FSlateRoundedBoxBrush(FLinearColor(0.015f, 0.055f, 0.09f, 0.80f), 8.0f, MarisStyleA::SubtleBorder, 1.5f));
		S.SetHovered(FSlateRoundedBoxBrush(FLinearColor(0.02f, 0.095f, 0.14f, 0.90f), 8.0f, MarisStyleA::CyanGlow, 2.0f));
		S.SetPressed(FSlateRoundedBoxBrush(FLinearColor(0.02f, 0.12f, 0.17f, 0.95f), 8.0f, MarisStyleA::CyanGlow, 2.5f));
		S.SetNormalPadding(FMargin(0.0f));
		S.SetPressedPadding(FMargin(0.0f));
		return S;
	}();

	static const TArray<FMarisLevelEntry> EmptyLevels;
	const TArray<FMarisLevelEntry>& Levels = Subsystem.IsValid() ? Subsystem->GetLevels() : EmptyLevels;
	SelectedIndex = 0;
	for (int32 i = 0; i < Levels.Num(); ++i)
	{
		if (Levels[i].bIsPlayable)
		{
			SelectedIndex = i;
			WaterIdx = FMath::Max(0, WaterChoices.IndexOfByKey(Levels[i].DefaultWaterClarity));
			break;
		}
	}

	TSharedRef<SHorizontalBox> CardsRow = SNew(SHorizontalBox);
	for (int32 i = 0; i < Levels.Num(); ++i)
	{
		const FMarisLevelEntry& Entry = Levels[i];

		TSharedRef<SHorizontalBox> BadgesBox = SNew(SHorizontalBox);
		for (const FString& Badge : Entry.FeatureBadges)
		{
			BadgesBox->AddSlot()
			.AutoWidth()
			.Padding(FMargin(0.0f, 0.0f, 6.0f, 0.0f))
			[
				SNew(SBorder)
				.BorderImage(MarisStyleA::WhiteBrush())
				.BorderBackgroundColor(Entry.bIsPlayable
					? FLinearColor(0.0f, 0.42f, 0.54f, 0.55f)
					: FLinearColor(0.25f, 0.18f, 0.05f, 0.65f))
				.Padding(FMargin(8.0f, 3.0f))
				[
					SNew(STextBlock)
					.Text(FText::FromString(Badge))
					.Font(MarisStyleA::FontBold(10))
					.ColorAndOpacity(Entry.bIsPlayable ? MarisStyleA::CyanGlow : MarisStyleA::AmberWarn)
				]
			];
		}
		if (!Entry.bIsPlayable)
		{
			BadgesBox->AddSlot()
			.AutoWidth()
			[
				SNew(SBorder)
				.BorderImage(MarisStyleA::WhiteBrush())
				.BorderBackgroundColor(FLinearColor(0.32f, 0.20f, 0.04f, 0.78f))
				.Padding(FMargin(8.0f, 3.0f))
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("IN DEVELOPMENT")))
					.Font(MarisStyleA::FontBold(10))
					.ColorAndOpacity(MarisStyleA::AmberWarn)
				]
			];
		}

		TSharedRef<SWidget> CardThumb = Entry.ThumbnailBrush.IsValid()
			? StaticCastSharedRef<SWidget>(
				SNew(SImage)
				.Image(Entry.ThumbnailBrush.Get()))
			: StaticCastSharedRef<SWidget>(
				SNew(SBorder)
				.BorderImage(MarisStyleA::WhiteBrush())
				.BorderBackgroundColor(FLinearColor(0.02f, 0.10f, 0.16f, 1.0f))
				[
					SNew(SBox)
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.Text(FText::FromString(Entry.DisplayName))
						.Font(MarisStyleA::FontBold(20))
						.ColorAndOpacity(MarisStyleA::TextSecondary)
					]
				]);

		CardsRow->AddSlot()
		.AutoWidth()
		.Padding(FMargin(0.0f, 0.0f, 22.0f, 0.0f))
		[
			SNew(SBox)
			.WidthOverride(420.0f)
			.HeightOverride(350.0f)
			[
				SNew(SBorder)
				.BorderImage(MarisStyleA::WhiteBrush())
				.BorderBackgroundColor_Lambda([this, i]()
				{
					return (SelectedIndex == i) ? MarisStyleA::CyanGlow : FLinearColor(0.0f, 0.0f, 0.0f, 0.0f);
				})
				.Padding_Lambda([this, i]()
				{
					return (SelectedIndex == i) ? FMargin(2.5f) : FMargin(0.0f);
				})
				[
					SNew(SButton)
					.ButtonStyle(&CardBtnStyle)
					.OnClicked(FOnClicked::CreateSP(this, &SMarisLevelSelectWidget::OnSelectCard, i))
					[
						SNew(SOverlay)

						+ SOverlay::Slot()
						.HAlign(HAlign_Fill)
						.VAlign(VAlign_Fill)
						[
							CardThumb
						]

						// Bottom dark gradient overlay for card title & description
						+ SOverlay::Slot()
						.HAlign(HAlign_Fill)
						.VAlign(VAlign_Bottom)
						[
							SNew(SBorder)
							.BorderImage(MarisStyleA::WhiteBrush())
							.BorderBackgroundColor(FLinearColor(0.008f, 0.028f, 0.048f, 0.84f))
							.Padding(FMargin(18.0f, 14.0f))
							[
								SNew(SVerticalBox)

								+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 6.0f))
								[
									BadgesBox
								]

								+ SVerticalBox::Slot().AutoHeight()
								[
									SNew(STextBlock)
									.Text(FText::FromString(Entry.DisplayName))
									.Font(MarisStyleA::FontBold(24))
									.ColorAndOpacity(MarisStyleA::TextPrimary)
								]

								+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 2.0f, 0.0f, 0.0f))
								[
									SNew(STextBlock)
									.Text(FText::FromString(Entry.Subtitle))
									.Font(MarisStyleA::FontRegular(12))
									.ColorAndOpacity(MarisStyleA::TextSecondary)
									.AutoWrapText(true)
								]
							]
						]
					]
				]
			]
		];
	}

	ChildSlot
	[
		SNew(SOverlay)

		// Dynamic backdrop image or deep-sea tint
		+ SOverlay::Slot()
		[
			SNew(SBorder)
			.BorderImage(MarisStyleA::WhiteBrush())
			.BorderBackgroundColor(FLinearColor(0.01f, 0.04f, 0.07f, 0.78f))
		]

		+ SOverlay::Slot()
		.Padding(FMargin(56.0f, 38.0f))
		[
			SNew(SVerticalBox)

			// Top bar
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FMargin(0.0f, 0.0f, 0.0f, 26.0f))
			[
				SNew(SHorizontalBox)

				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("LEVEL SELECT")))
					.Font(MarisStyleA::FontBold(26))
					.ColorAndOpacity(MarisStyleA::TextPrimary)
				]

				+ SHorizontalBox::Slot().FillWidth(1.0f)
				[
					SNew(SSpacer)
				]

				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SButton)
					.ButtonStyle(&PillBtnStyle)
					.OnClicked(this, &SMarisLevelSelectWidget::OnBackClicked)
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("<  Back to Menu")))
						.Font(MarisStyleA::FontRegular(13))
						.ColorAndOpacity(MarisStyleA::TextPrimary)
					]
				]
			]

			// Cards scroll area
			+ SVerticalBox::Slot()
			.FillHeight(1.0f)
			.VAlign(VAlign_Center)
			[
				SNew(SScrollBox)
				.Orientation(Orient_Horizontal)
				+ SScrollBox::Slot()
				[
					CardsRow
				]
			]

			// Selected level description
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FMargin(4.0f, 10.0f, 0.0f, 18.0f))
			[
				SNew(STextBlock)
				.AutoWrapText(true)
				.Font(MarisStyleA::FontRegular(13))
				.ColorAndOpacity(MarisStyleA::TextSecondary)
				.Text_Lambda([this]()
				{
					if (Subsystem.IsValid() && Subsystem->GetLevels().IsValidIndex(SelectedIndex))
					{
						return FText::FromString(Subsystem->GetLevels()[SelectedIndex].Description);
					}
					return FText::GetEmpty();
				})
			]

			// Bottom deployment footer (Style A: Vehicle Pill + Water Pill + Glowing DEPLOY)
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(SHorizontalBox)

				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.0f, 0.0f, 12.0f, 0.0f))
				[
					SNew(SButton)
					.ButtonStyle(&PillBtnStyle)
					.OnClicked(this, &SMarisLevelSelectWidget::OnCycleVehicleClicked)
					[
						SNew(STextBlock)
						.Font(MarisStyleA::FontRegular(13))
						.ColorAndOpacity(MarisStyleA::TextPrimary)
						.Text_Lambda([this]()
						{
							return FText::FromString(FString::Printf(TEXT("Vehicle: %s"), *VehicleChoices[VehicleIdx]));
						})
					]
				]

				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SButton)
					.ButtonStyle(&PillBtnStyle)
					.OnClicked(this, &SMarisLevelSelectWidget::OnCycleWaterClicked)
					[
						SNew(STextBlock)
						.Font(MarisStyleA::FontRegular(13))
						.ColorAndOpacity(MarisStyleA::TextPrimary)
						.Text_Lambda([this]()
						{
							return FText::FromString(FString::Printf(TEXT("Water: %s"),
								*FMarisLevelRegistry::WaterClarityToString(WaterChoices[WaterIdx])));
						})
					]
				]

				+ SHorizontalBox::Slot().FillWidth(1.0f)
				[
					SNew(SSpacer)
				]

				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBox)
					.MinDesiredWidth(180.0f)
					[
						SNew(SButton)
						.ButtonStyle(&DeployBtnStyle)
						.IsEnabled_Lambda([this]()
						{
							return Subsystem.IsValid()
								&& Subsystem->GetLevels().IsValidIndex(SelectedIndex)
								&& Subsystem->GetLevels()[SelectedIndex].bIsPlayable;
						})
						.OnClicked(this, &SMarisLevelSelectWidget::OnDeployClicked)
						[
							SNew(SBox)
							.HAlign(HAlign_Center)
							[
								SNew(STextBlock)
								.Text_Lambda([this]()
								{
									const bool bCanPlay = Subsystem.IsValid()
										&& Subsystem->GetLevels().IsValidIndex(SelectedIndex)
										&& Subsystem->GetLevels()[SelectedIndex].bIsPlayable;
									return FText::FromString(bCanPlay ? TEXT("DEPLOY") : TEXT("COMING SOON"));
								})
								.Font(MarisStyleA::FontBold(16))
								.ColorAndOpacity(FLinearColor(0.01f, 0.04f, 0.06f, 1.0f))
							]
						]
					]
				]
			]
		]
	];
}

FReply SMarisLevelSelectWidget::OnSelectCard(int32 Index)
{
	SelectedIndex = Index;
	if (Subsystem.IsValid() && Subsystem->GetLevels().IsValidIndex(Index))
	{
		const EAcousticWaterClarityPreset DefPreset = Subsystem->GetLevels()[Index].DefaultWaterClarity;
		const int32 Found = WaterChoices.IndexOfByKey(DefPreset);
		if (Found != INDEX_NONE)
		{
			WaterIdx = Found;
		}
	}
	return FReply::Handled();
}

FReply SMarisLevelSelectWidget::OnCycleVehicleClicked()
{
	VehicleIdx = (VehicleIdx + 1) % VehicleChoices.Num();
	return FReply::Handled();
}

FReply SMarisLevelSelectWidget::OnCycleWaterClicked()
{
	WaterIdx = (WaterIdx + 1) % WaterChoices.Num();
	return FReply::Handled();
}

FReply SMarisLevelSelectWidget::OnDeployClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->LaunchLevel(SelectedIndex, VehicleChoices[VehicleIdx], WaterChoices[WaterIdx]);
	}
	return FReply::Handled();
}

FReply SMarisLevelSelectWidget::OnBackClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->ShowMainMenu();
	}
	return FReply::Handled();
}
