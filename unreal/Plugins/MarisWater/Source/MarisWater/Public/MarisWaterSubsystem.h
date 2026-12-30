#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Water/WaterPreview.h"
#include "MarisWaterSubsystem.generated.h"

class FMarisWaterView;
class FRenderTarget;

// A fresh receipt per capture, shared only with its own render family. The
// render thread signals scheduling, the camera also requires successful readback.
struct FMarisWaterCapture
{
    const FRenderTarget* Target=nullptr;
    uint32 Step=0;
    TAtomic<bool> bSubmitted{false};
};
using FMarisWaterRequest=TSharedPtr<FMarisWaterCapture,ESPMode::ThreadSafe>;

UCLASS()
class MARISWATER_API UMarisWaterSubsystem final : public UTickableWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    virtual bool IsTickableInEditor() const override { return true; }
    virtual bool IsTickable() const override { return bPreview && !Controls.paused; }
    virtual void Tick(float Dt) override;
    virtual TStatId GetStatId() const override;

    bool IsLab() const { return bLab; }
    bool IsControlledBySession() const { return bExternal; }
    bool IsPreviewing() const { return bPreview; }
    // An IPC field can have the same tint as a preset without requesting
    // the lab camera response. Only explicit lab capture or preset 0 opt in.
    bool UsesLabExposure() const { return bPreview ? Controls.level==0 : bLabCapture; }
    bool IsVisible() const { return bLab && (bPreview || bExternal) && State && State->cfg.enabled; }
    TSharedPtr<MarisWater::Field> GetField() const { return State; }
    void SetPreview(bool bEnabled);
    void UpdateControls(bool bReset=false);
    void StartLabCapture();
    bool Configure(const FJsonObject& Config);

    MarisWater::Preview Controls;
    // Only valid for the synchronous game-thread construction of this capture.
    FMarisWaterRequest RequestedCapture;
    double LastBuildMs=0;
    FVector2f LastFocal=FVector2f::ZeroVector;
    int32 LastBytes=0, LastDropped=0;

private:
    TSharedPtr<MarisWater::Field> State;
    TSharedPtr<FMarisWaterView,ESPMode::ThreadSafe> Extension;
    bool bLab=false, bLabCapture=false, bPreview=false, bExternal=false;
};
