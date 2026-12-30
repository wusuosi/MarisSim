#include "MarisWaterSubsystem.h"
#include "MarisWaterView.h"
#include "Water/WaterRuntime.h"
#include "Engine/World.h"

void UMarisWaterSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    State=MakeShared<MarisWater::Field>();
    const FString Raw=GetWorld()->GetOutermost()->GetName();
    const FString Package=GetWorld()->WorldType==EWorldType::PIE ? UWorld::RemovePIEPrefix(Raw) : Raw;
    bLab=Package==TEXT("/MarisEnv_Tu160Sim2Real/Maps/L_Tu160Sim2RealPool") ||
         Package==TEXT("/MarisEnv_Tu160Sim2Real/Maps/L_Play2RigidReplay") ||
         Package==TEXT("/MarisEnv_Tu160Sim2Real/Maps/L_Play2OpticalFixture") ||
         Package==TEXT("/MarisEnv_Tu160Sim2Real/Maps/L_Play5OpticalFixture");
    if (bLab && !IsRunningCommandlet() && !IsRunningDedicatedServer())
        Extension=FSceneViewExtensions::NewExtension<FMarisWaterView>(this);
}

void UMarisWaterSubsystem::Deinitialize()
{
    bLab=bLabCapture=bPreview=bExternal=false;
    Extension.Reset();
    State.Reset();
    Super::Deinitialize();
}

void UMarisWaterSubsystem::SetPreview(bool bEnabled)
{
    if (!bLab || bExternal || bPreview==bEnabled) return;
    bPreview=bEnabled;
    if (bEnabled) UpdateControls(true);
    else
    {
        State->reset();
        State->cfg.enabled=false;
        LastBuildMs=0;
        LastFocal=FVector2f::ZeroVector;
        LastBytes=LastDropped=0;
    }
}

void UMarisWaterSubsystem::UpdateControls(bool bReset)
{
    if (!bPreview || bExternal) return;
    if (bReset) State->reset();
    Controls.apply(*State);
}

void UMarisWaterSubsystem::StartLabCapture()
{
    // An explicitly requested sensor uses the simulation clock from its first
    // step. Never import UI state into a capture or override an IPC config.
    if (!bLab || bExternal) return;
    bPreview=false;
    State->reset();
    MarisWater::Preview{}.apply(*State);
    bLabCapture=true;
    bExternal=true;
}

bool UMarisWaterSubsystem::Configure(const FJsonObject& Config)
{
    // The first successful IPC config takes the clock, including an explicit
    // disable. Never inherit local preview tracers or edit a recorded session.
    if (!MarisWater::configure(Config,*State)) return false;
    if (bPreview) State->reset();
    bLabCapture=false;
    bExternal=true;
    bPreview=false;
    return true;
}

void UMarisWaterSubsystem::Tick(float Dt)
{
    Super::Tick(Dt);
    if (!bPreview || Controls.paused) return;
    State->beginInputs();
    State->advance(FMath::Clamp(Dt,0.f,.1f));
}

TStatId UMarisWaterSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UMarisWaterSubsystem,STATGROUP_Tickables);
}
