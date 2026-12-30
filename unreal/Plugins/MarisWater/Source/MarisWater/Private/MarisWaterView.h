#pragma once
#include "SceneViewExtension.h"

class UMarisWaterSubsystem;
class UPrimitiveComponent;

class FMarisWaterView final : public FWorldSceneViewExtension
{
public:
    FMarisWaterView(const FAutoRegister& Register, UMarisWaterSubsystem* Owner);
    virtual void SetupView(FSceneViewFamily& Family,FSceneView& View) override;
    virtual void SubscribeToPostProcessingPass(EPostProcessingPass Pass,const FSceneView& View,
        FPostProcessingPassDelegateArray& Callbacks,bool bEnabled) override;
private:
    TWeakObjectPtr<UMarisWaterSubsystem> Water;
    TArray<TWeakObjectPtr<UPrimitiveComponent>> LegacySnow;
    bool bCached=false;
};
