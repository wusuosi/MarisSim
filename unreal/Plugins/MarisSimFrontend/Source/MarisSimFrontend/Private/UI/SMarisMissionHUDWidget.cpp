#include "UI/SMarisMissionHUDWidget.h"
#include "UI/MarisStyleA.h"
#include "MarisFrontendSubsystem.h"
#include "MarisInteractivePawn.h"
#include "MarisLevelRegistry.h"
#include "Engine/Texture2D.h"
#include "Rendering/DrawElements.h"
#include "Styling/SlateBrush.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	class SMarisCompassArcWidget : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SMarisCompassArcWidget) {}
			SLATE_ATTRIBUTE(float, HeadingDeg)
		SLATE_END_ARGS()

		void Construct(const FArguments& InArgs)
		{
			HeadingAttr = InArgs._HeadingDeg;
		}

		virtual FVector2D ComputeDesiredSize(float) const override
		{
			return FVector2D(420.0f, 54.0f);
		}

		virtual int32 OnPaint(
			const FPaintArgs& Args,
			const FGeometry& AllottedGeometry,
			const FSlateRect& MyCullingRect,
			FSlateWindowElementList& OutDrawElements,
			int32 LayerId,
			const FWidgetStyle& InWidgetStyle,
			bool bParentEnabled) const override
		{
			const FVector2f Size = AllottedGeometry.GetLocalSize();
			const float Cx = Size.X * 0.5f;
			const float Radius = 520.0f;
			const float CenterY = 18.0f + Radius;
			const float HalfSpanRad = FMath::DegreesToRadians(20.0f);

			TArray<FVector2f> ArcPts;
			ArcPts.Reserve(33);
			for (int32 i = 0; i <= 32; ++i)
			{
				const float Alpha = -HalfSpanRad + (2.0f * HalfSpanRad) * (static_cast<float>(i) / 32.0f);
				ArcPts.Add(FVector2f(Cx + Radius * FMath::Sin(Alpha), CenterY - Radius * FMath::Cos(Alpha)));
			}
			FSlateDrawElement::MakeLines(
				OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(),
				MoveTemp(ArcPts), ESlateDrawEffect::None,
				FLinearColor(0.65f, 0.90f, 1.0f, 0.45f), true, 1.4f);

			const float Heading = HeadingAttr.Get(0.0f);
			const float BaseTick = FMath::FloorToFloat(Heading / 5.0f) * 5.0f;
			for (int32 OffsetDeg = -35; OffsetDeg <= 35; OffsetDeg += 5)
			{
				const float TickDeg = BaseTick + static_cast<float>(OffsetDeg);
				const float Delta = TickDeg - Heading;
				if (FMath::Abs(Delta) > 32.0f)
				{
					continue;
				}
				const float Rad = (Delta / 32.0f) * HalfSpanRad;
				const float SinA = FMath::Sin(Rad);
				const float CosA = FMath::Cos(Rad);
				const bool bMajor = FMath::IsNearlyZero(FMath::Fmod(TickDeg, 15.0f), 0.1f);
				const float TickLen = bMajor ? 8.0f : 4.0f;

				TArray<FVector2f> TickPts = {
					FVector2f(Cx + Radius * SinA, CenterY - Radius * CosA),
					FVector2f(Cx + (Radius + TickLen) * SinA, CenterY - (Radius + TickLen) * CosA)
				};
				FSlateDrawElement::MakeLines(
					OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(),
					MoveTemp(TickPts), ESlateDrawEffect::None,
					bMajor ? MarisStyleA::CyanGlow : FLinearColor(0.7f, 0.9f, 1.0f, 0.45f),
					true, bMajor ? 1.5f : 1.0f);
			}

			// Center triangle marker
			TArray<FVector2f> PtrPts = {
				FVector2f(Cx - 5.0f, 10.0f),
				FVector2f(Cx + 5.0f, 10.0f),
				FVector2f(Cx, 17.0f),
				FVector2f(Cx - 5.0f, 10.0f)
			};
			FSlateDrawElement::MakeLines(
				OutDrawElements, LayerId + 2, AllottedGeometry.ToPaintGeometry(),
				MoveTemp(PtrPts), ESlateDrawEffect::None,
				MarisStyleA::CyanGlow, true, 1.8f);

			return LayerId + 3;
		}

	private:
		TAttribute<float> HeadingAttr;
	};

	class SMarisMiniSonarWidget : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SMarisMiniSonarWidget) {}
		SLATE_END_ARGS()

		void Construct(const FArguments&) {}

		virtual FVector2D ComputeDesiredSize(float) const override
		{
			return FVector2D(168.0f, 168.0f);
		}

		virtual int32 OnPaint(
			const FPaintArgs& Args,
			const FGeometry& AllottedGeometry,
			const FSlateRect& MyCullingRect,
			FSlateWindowElementList& OutDrawElements,
			int32 LayerId,
			const FWidgetStyle& InWidgetStyle,
			bool bParentEnabled) const override
		{
			const FVector2f Size = AllottedGeometry.GetLocalSize();
			const FVector2f Center(Size.X * 0.5f, Size.Y * 0.5f);
			const float MaxR = FMath::Min(Size.X, Size.Y) * 0.46f;

			// Concentric range rings
			for (int32 Ring = 1; Ring <= 3; ++Ring)
			{
				const float R = MaxR * (static_cast<float>(Ring) / 3.0f);
				TArray<FVector2f> CirclePts;
				CirclePts.Reserve(49);
				for (int32 s = 0; s <= 48; ++s)
				{
					const float Ang = (static_cast<float>(s) / 48.0f) * UE_TWO_PI;
					CirclePts.Add(Center + FVector2f(FMath::Cos(Ang) * R, FMath::Sin(Ang) * R));
				}
				FSlateDrawElement::MakeLines(
					OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(),
					MoveTemp(CirclePts), ESlateDrawEffect::None,
					FLinearColor(0.20f, 0.85f, 0.95f, Ring == 3 ? 0.50f : 0.25f),
					true, Ring == 3 ? 1.4f : 1.0f);
			}

			// M1200d 130-deg forward sector wedge lines
			const float HalfFov = FMath::DegreesToRadians(65.0f);
			for (float Sign : { -1.0f, 1.0f })
			{
				const float Ang = -UE_HALF_PI + Sign * HalfFov;
				TArray<FVector2f> RayPts = {
					Center,
					Center + FVector2f(FMath::Cos(Ang) * MaxR, FMath::Sin(Ang) * MaxR)
				};
				FSlateDrawElement::MakeLines(
					OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(),
					MoveTemp(RayPts), ESlateDrawEffect::None,
					FLinearColor(0.0f, 0.90f, 1.0f, 0.72f), true, 1.4f);
			}

			// Animated sonar sweep needle inside sector
			const double TimeSec = FPlatformTime::Seconds();
			const float SweepNorm = FMath::Sin(static_cast<float>(TimeSec * 2.2));
			const float SweepAng = -UE_HALF_PI + SweepNorm * HalfFov;
			TArray<FVector2f> SweepPts = {
				Center,
				Center + FVector2f(FMath::Cos(SweepAng) * MaxR, FMath::Sin(SweepAng) * MaxR)
			};
			FSlateDrawElement::MakeLines(
				OutDrawElements, LayerId + 2, AllottedGeometry.ToPaintGeometry(),
				MoveTemp(SweepPts), ESlateDrawEffect::None,
				MarisStyleA::CyanGlow, true, 2.0f);

			return LayerId + 3;
		}
	};
}

void SMarisMissionHUDWidget::Construct(const FArguments& InArgs)
{
	Subsystem = InArgs._Subsystem;

	static const FButtonStyle PillStyle = MarisStyleA::MakeGlassButtonStyle(false);
	static const FButtonStyle AccentStyle = MarisStyleA::MakeGlassButtonStyle(true);
	static const FSlateRoundedBoxBrush DebugPanelBrush(
		FLinearColor(0.012f, 0.045f, 0.075f, 0.84f),
		8.0f,
		MarisStyleA::CyanGlow,
		1.2f);

	auto MakeWaterBtn = [&](const FString& Label, EAcousticWaterClarityPreset Preset) -> TSharedRef<SWidget>
	{
		return SNew(SButton)
			.ButtonStyle(&PillStyle)
			.OnClicked(FOnClicked::CreateSP(this, &SMarisMissionHUDWidget::OnSelectWaterClarity, Preset))
			[
				SNew(STextBlock)
				.Text(FText::FromString(Label))
				.Font(MarisStyleA::FontRegular(11))
				.ColorAndOpacity_Lambda([this, Preset]()
				{
					const bool bActive = Subsystem.IsValid() && Subsystem->GetRuntimeWaterClarity() == Preset;
					return bActive ? MarisStyleA::CyanGlow : MarisStyleA::TextPrimary;
				})
			];
	};

	ChildSlot
	[
		SNew(SOverlay)

		// Top center: Minimalist Style A curved compass + heading readout
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Top)
		.Padding(FMargin(0.0f, 16.0f, 0.0f, 0.0f))
		[
			SNew(SVerticalBox)

			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
			[
				SNew(SMarisCompassArcWidget)
				.HeadingDeg_Lambda([this]()
				{
					if (Subsystem.IsValid() && Subsystem->GetInteractivePawn())
					{
						return Subsystem->GetInteractivePawn()->GetHeadingDegrees();
					}
					return 0.0f;
				})
			]

			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
			[
				SNew(STextBlock)
				.Font(MarisStyleA::FontBold(16))
				.ColorAndOpacity(MarisStyleA::TextPrimary)
				.ShadowOffset(FVector2D(1.0f, 1.0f))
				.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.8f))
				.Text_Lambda([this]()
				{
					const float Hdg = (Subsystem.IsValid() && Subsystem->GetInteractivePawn())
						? Subsystem->GetInteractivePawn()->GetHeadingDegrees()
						: 0.0f;
					return FText::FromString(FString::Printf(TEXT("%03d"), FMath::RoundToInt(Hdg) % 360));
				})
			]
		]

		// Top-left subtle level title & F2 hint
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Top)
		.Padding(FMargin(28.0f, 22.0f, 0.0f, 0.0f))
		[
			SNew(SVerticalBox)

			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock)
				.Font(MarisStyleA::FontBold(14))
				.ColorAndOpacity(MarisStyleA::TextSecondary)
				.Text_Lambda([this]()
				{
					return Subsystem.IsValid()
						? FText::FromString(Subsystem->GetActiveLevelTitle().ToUpper())
						: FText::GetEmpty();
				})
			]

			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 2.0f, 0.0f, 0.0f))
			[
				SNew(STextBlock)
				.Font(MarisStyleA::FontRegular(10))
				.ColorAndOpacity(MarisStyleA::TextMuted)
				.Text(FText::FromString(TEXT("F2: Engineering Overlay  |  L: LEDs  |  ESC: Pause")))
			]
		]

		// Bottom-left Style A minimalist DEPTH / HDG readout
		+ SOverlay::Slot()
		.HAlign(HAlign_Left)
		.VAlign(VAlign_Bottom)
		.Padding(FMargin(32.0f, 0.0f, 0.0f, 28.0f))
		[
			SNew(SVerticalBox)

			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)

				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.0f, 0.0f, 14.0f, 0.0f))
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("DEPTH")))
					.Font(MarisStyleA::FontRegular(14))
					.ColorAndOpacity(MarisStyleA::TextSecondary)
				]

				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Font(MarisStyleA::FontBold(22))
					.ColorAndOpacity(MarisStyleA::TextPrimary)
					.ShadowOffset(FVector2D(1.0f, 1.0f))
					.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.8f))
					.Text_Lambda([this]()
					{
						const float Depth = (Subsystem.IsValid() && Subsystem->GetInteractivePawn())
							? Subsystem->GetInteractivePawn()->GetDepthMeters()
							: 0.0f;
						return FText::FromString(FString::Printf(TEXT("%.1f m"), Depth));
					})
				]
			]

			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 4.0f, 0.0f, 0.0f))
			[
				SNew(SHorizontalBox)

				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.0f, 0.0f, 24.0f, 0.0f))
				[
					SNew(STextBlock)
					.Text(FText::FromString(TEXT("HDG")))
					.Font(MarisStyleA::FontRegular(14))
					.ColorAndOpacity(MarisStyleA::TextSecondary)
				]

				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Font(MarisStyleA::FontBold(22))
					.ColorAndOpacity(MarisStyleA::TextPrimary)
					.ShadowOffset(FVector2D(1.0f, 1.0f))
					.ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.8f))
					.Text_Lambda([this]()
					{
						const float Hdg = (Subsystem.IsValid() && Subsystem->GetInteractivePawn())
							? Subsystem->GetInteractivePawn()->GetHeadingDegrees()
							: 0.0f;
						return FText::FromString(FString::Printf(TEXT("%03d°"), FMath::RoundToInt(Hdg) % 360));
					})
				]
			]
		]

		// Bottom-right Style A minimalist circular sonar widget
		+ SOverlay::Slot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Bottom)
		.Padding(FMargin(0.0f, 0.0f, 30.0f, 26.0f))
		[
			SNew(SOverlay)

			+ SOverlay::Slot()
			[
				SNew(SBorder)
				.BorderImage(MarisStyleA::WhiteBrush())
				.BorderBackgroundColor(FLinearColor(0.008f, 0.032f, 0.052f, 0.36f))
				.Padding(FMargin(4.0f))
				[
					SNew(SMarisMiniSonarWidget)
				]
			]

			+ SOverlay::Slot()
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Bottom)
			.Padding(FMargin(0.0f, 0.0f, 0.0f, 6.0f))
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("M1200D")))
				.Font(MarisStyleA::FontBold(9))
				.ColorAndOpacity(MarisStyleA::CyanGlow)
			]
		]

		// F2 Toggleable Engineering Overlay (Right Side)
		+ SOverlay::Slot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Top)
		.Padding(FMargin(0.0f, 22.0f, 28.0f, 0.0f))
		[
			SNew(SBox)
			.WidthOverride(250.0f)
			.Visibility_Lambda([this]()
			{
				return (Subsystem.IsValid() && Subsystem->IsEngineeringOverlayOpen())
					? EVisibility::Visible
					: EVisibility::Collapsed;
			})
			[
				SNew(SBorder)
				.BorderImage(&DebugPanelBrush)
				.Padding(FMargin(14.0f))
				[
					SNew(SVerticalBox)

					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 10.0f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("ENGINEERING OVERLAY")))
						.Font(MarisStyleA::FontBold(12))
						.ColorAndOpacity(MarisStyleA::CyanGlow)
					]

					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 8.0f))
					[
						SNew(STextBlock)
						.Font(MarisStyleA::FontRegular(11))
						.ColorAndOpacity(MarisStyleA::TextSecondary)
						.Text_Lambda([this]()
						{
							const float Speed = (Subsystem.IsValid() && Subsystem->GetInteractivePawn())
								? Subsystem->GetInteractivePawn()->GetSpeedMps()
								: 0.0f;
							const FString Veh = Subsystem.IsValid() ? Subsystem->GetSelectedVehicle() : TEXT("BlueROV2");
							return FText::FromString(FString::Printf(TEXT("Vehicle: %s\nSpeed: %.2f m/s"), *Veh, Speed));
						})
					]

					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 4.0f, 0.0f, 6.0f))
					[
						SNew(STextBlock)
						.Text(FText::FromString(TEXT("Water Clarity Preset")))
						.Font(MarisStyleA::FontBold(11))
						.ColorAndOpacity(MarisStyleA::TextPrimary)
					]

					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 4.0f))
					[ MakeWaterBtn(TEXT("PoolClear (28m)"), EAcousticWaterClarityPreset::PoolClear) ]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 4.0f))
					[ MakeWaterBtn(TEXT("OpenOcean (20m)"), EAcousticWaterClarityPreset::OpenOcean) ]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 4.0f))
					[ MakeWaterBtn(TEXT("CoastalHarbor (9m)"), EAcousticWaterClarityPreset::CoastalHarbor) ]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 4.0f))
					[ MakeWaterBtn(TEXT("TurbidEstuary (3.2m)"), EAcousticWaterClarityPreset::TurbidEstuary) ]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 10.0f))
					[ MakeWaterBtn(TEXT("SiltStorm (1.1m)"), EAcousticWaterClarityPreset::SiltStorm) ]

					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.0f, 0.0f, 0.0f, 6.0f))
					[
						SNew(SButton)
						.ButtonStyle(&PillStyle)
						.OnClicked(this, &SMarisMissionHUDWidget::OnToggleLedClicked)
						[
							SNew(STextBlock)
							.Font(MarisStyleA::FontRegular(11))
							.ColorAndOpacity(MarisStyleA::TextPrimary)
							.Text_Lambda([this]()
							{
								const bool bLed = Subsystem.IsValid() && Subsystem->IsPawnLedEnabled();
								return FText::FromString(bLed ? TEXT("LED Spotlights: ON (L)") : TEXT("LED Spotlights: OFF (L)"));
							})
						]
					]

					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SButton)
						.ButtonStyle(&PillStyle)
						.OnClicked(this, &SMarisMissionHUDWidget::OnResetPoseClicked)
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("Reset Rover Pose (R)")))
							.Font(MarisStyleA::FontRegular(11))
							.ColorAndOpacity(MarisStyleA::TextPrimary)
						]
					]
				]
			]
		]
	];
}

void SMarisMissionHUDWidget::SetSonarTexture(UTexture2D* InSonarTex)
{
	if (!InSonarTex)
	{
		return;
	}
	if (!SonarBrush.IsValid())
	{
		SonarBrush = MakeShared<FSlateBrush>();
	}
	SonarBrush->SetResourceObject(InSonarTex);
	SonarBrush->DrawAs = ESlateBrushDrawType::Image;
}

FReply SMarisMissionHUDWidget::OnSelectWaterClarity(EAcousticWaterClarityPreset Preset)
{
	if (Subsystem.IsValid())
	{
		Subsystem->SetRuntimeWaterClarity(Preset);
	}
	return FReply::Handled();
}

FReply SMarisMissionHUDWidget::OnToggleLedClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->TogglePawnLed();
	}
	return FReply::Handled();
}

FReply SMarisMissionHUDWidget::OnResetPoseClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->ResetPawnPose();
	}
	return FReply::Handled();
}

FReply SMarisMissionHUDWidget::OnToggleEngineeringClicked()
{
	if (Subsystem.IsValid())
	{
		Subsystem->ToggleEngineeringOverlay();
	}
	return FReply::Handled();
}
