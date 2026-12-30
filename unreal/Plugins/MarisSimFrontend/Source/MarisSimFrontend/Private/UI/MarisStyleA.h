#pragma once

#include "CoreMinimal.h"
#include "Brushes/SlateColorBrush.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Styling/CoreStyle.h"
#include "Styling/SlateTypes.h"

namespace MarisStyleA
{
	inline const FLinearColor CyanGlow(0.0f, 0.90f, 1.0f, 1.0f);         // #00E5FF
	inline const FLinearColor CyanSoft(0.0f, 0.72f, 0.85f, 0.22f);
	inline const FLinearColor DeepBackdrop(0.015f, 0.045f, 0.075f, 0.72f);
	inline const FLinearColor CardDark(0.025f, 0.075f, 0.115f, 0.82f);
	inline const FLinearColor CardSelected(0.025f, 0.115f, 0.165f, 0.90f);
	inline const FLinearColor SubtleBorder(0.35f, 0.65f, 0.80f, 0.28f);
	inline const FLinearColor TextPrimary(0.95f, 0.98f, 1.0f, 1.0f);
	inline const FLinearColor TextSecondary(0.70f, 0.84f, 0.92f, 0.88f);
	inline const FLinearColor TextMuted(0.55f, 0.68f, 0.76f, 0.78f);
	inline const FLinearColor AmberWarn(1.0f, 0.72f, 0.18f, 1.0f);

	inline FSlateFontInfo FontBold(int32 Size)
	{
		return FCoreStyle::GetDefaultFontStyle("Bold", Size);
	}

	inline FSlateFontInfo FontRegular(int32 Size)
	{
		return FCoreStyle::GetDefaultFontStyle("Regular", Size);
	}

	inline const FSlateBrush* WhiteBrush()
	{
		return FCoreStyle::Get().GetBrush("GenericWhiteBox");
	}

	inline FButtonStyle MakeGlassButtonStyle(bool bPrimaryAccent = false)
	{
		FButtonStyle Style;
		const FLinearColor NormalBg = bPrimaryAccent
			? FLinearColor(0.0f, 0.86f, 0.98f, 0.92f)
			: FLinearColor(0.03f, 0.09f, 0.14f, 0.55f);
		const FLinearColor HoverBg = bPrimaryAccent
			? FLinearColor(0.20f, 0.95f, 1.0f, 1.0f)
			: FLinearColor(0.0f, 0.45f, 0.58f, 0.50f);
		const FLinearColor PressBg = bPrimaryAccent
			? FLinearColor(0.0f, 0.70f, 0.85f, 1.0f)
			: FLinearColor(0.0f, 0.62f, 0.76f, 0.65f);
		const FLinearColor Outline = bPrimaryAccent
			? FLinearColor(0.65f, 1.0f, 1.0f, 0.95f)
			: FLinearColor(0.0f, 0.85f, 1.0f, 0.45f);

		Style.SetNormal(FSlateRoundedBoxBrush(NormalBg, 6.0f, Outline, 1.5f));
		Style.SetHovered(FSlateRoundedBoxBrush(HoverBg, 6.0f, CyanGlow, 2.0f));
		Style.SetPressed(FSlateRoundedBoxBrush(PressBg, 6.0f, CyanGlow, 2.0f));
		Style.SetDisabled(FSlateRoundedBoxBrush(FLinearColor(0.04f, 0.06f, 0.08f, 0.45f), 6.0f, SubtleBorder, 1.0f));
		Style.SetNormalPadding(FMargin(16.0f, 10.0f));
		Style.SetPressedPadding(FMargin(16.0f, 11.0f, 16.0f, 9.0f));
		return Style;
	}

	inline FButtonStyle MakeMenuItemStyle(bool bActiveHighlight)
	{
		FButtonStyle Style;
		const FLinearColor NormalBg = bActiveHighlight
			? FLinearColor(0.0f, 0.45f, 0.60f, 0.34f)
			: FLinearColor(0.01f, 0.04f, 0.07f, 0.16f);
		const FLinearColor Outline = bActiveHighlight ? CyanGlow : FLinearColor(0.3f, 0.65f, 0.8f, 0.18f);
		Style.SetNormal(FSlateRoundedBoxBrush(NormalBg, 5.0f, Outline, bActiveHighlight ? 1.8f : 1.0f));
		Style.SetHovered(FSlateRoundedBoxBrush(FLinearColor(0.0f, 0.55f, 0.72f, 0.42f), 5.0f, CyanGlow, 2.0f));
		Style.SetPressed(FSlateRoundedBoxBrush(FLinearColor(0.0f, 0.68f, 0.84f, 0.55f), 5.0f, CyanGlow, 2.0f));
		Style.SetNormalPadding(FMargin(18.0f, 11.0f));
		Style.SetPressedPadding(FMargin(18.0f, 12.0f, 18.0f, 10.0f));
		return Style;
	}
}
