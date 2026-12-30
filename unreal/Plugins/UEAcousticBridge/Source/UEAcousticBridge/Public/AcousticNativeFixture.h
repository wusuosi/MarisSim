#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "acoustic_c_api.h"

/** Opt-in bundle scene, independent of the world's acoustic scene. */
class UEACOUSTICBRIDGE_API FAcousticNativeFixture
{
public:
    ~FAcousticNativeFixture();
    bool Load(const FString& ManifestPath, const FString& OutputPath, int32 Device, FString& Error);
    bool Arm(const TSharedPtr<FJsonObject>& Update, FString& Error);
    bool IsArmed() const { return bArmed; }
    bool Render(const FTransform& Transform, uint64 Sequence, uint64 SimTimeNs, float* Polar, FString& Error);
    const AcousticSonarConfig& Config() const { return Cfg; }
private:
    struct FPacket {
        AcousticMediumCell Cell{};
        double Epoch = 0;
        // Keep replay inputs in JSON/Python precision until the final ABI cast.
        double Origin[3]{}, AdvectionVelocity[3]{};
        TArray<float> SedRadius, SedDensity, SedWidth, GasRadius, GasDensity, GasWidth;
    };
    AcousticSceneHandle Scene = nullptr;
    AcousticSensorHandle Sensor = nullptr;
    AcousticSonarConfig Cfg{};
    AcousticReceiverCalibration Receiver{};
    AcousticSSPProfile Ssp{};
    TArray<float> Ranges, Gains, Depths, Speeds;
    TArray<FPacket> Packets;
    FString Manifest, BundleId, OutputDir, RawId;
    double Timestamp = 0, LastTimestamp = 0;
    bool bArmed = false, bReset = true, bHasFrame = false, bFailed = false;
};
