#pragma once
#include "AcousticReceiverProfile.h"
#include "AcousticReceiverHistory.h"

// Both creation and runtime switches start from a complete mode preset.
// Grid overrides belong to the IPC slot and must keep its dimensions.
namespace AcousticModeProfile {
inline constexpr void Apply(AcousticSonarConfig& Config, AcousticMode Mode, bool Receiver)
{
    using namespace AcousticReceiverProfile;
    if (Mode == ACOUSTIC_MODE_M1200D_HF_2100KHZ) ApplyHF(Config);
    else ApplyLF(Config);
    Config.receiver = Receiver ? Select(Config.center_freq_hz) : nullptr;
    Config.self_noise_level = Receiver ? PlatformNoise(Config.center_freq_hz) : .35f;
    Config.gain_db = Receiver ? 0.f : 3.f;
    Config.rays_per_beam = 512;
    Config.max_bounces = 3;
    Config.sidelobe_level_db = -30.f;
}

// Keep sub-metre grids intact. Do not let the core silently substitute
// another range underneath the bridge metadata.
inline constexpr bool SetRange(AcousticSonarConfig& Config, float MinM, float MaxM)
{
    const bool Custom = Config.mode == ACOUSTIC_MODE_CUSTOM;
    if (!Custom && MinM == 0.f) MinM = .1f;
    if (!(MinM >= 0.f && MaxM > MinM)) return false;
    if (!Custom && MaxM > (Config.mode == ACOUSTIC_MODE_M1200D_HF_2100KHZ ? 30.f : 40.f)) return false;
    Config.range_min_m = MinM;
    Config.range_max_m = MaxM;
    return true;
}

inline constexpr AcousticAdvancedPhysicsConfig Frontend(const AcousticSonarConfig& Config)
{
    using namespace AcousticReceiverProfile;
    auto Profile = Config.center_freq_hz == 2100000.f ? HFFrontend() : LFFrontend();
    Profile.pulse_length_m = Config.pulse_length_m;
    return Profile;
}

// A failed creation or advanced-profile upload must not retire the live
// sensor. Use exactly the same transaction on first use and on a mode change.
template<class World, class Error>
bool Install(World& Subsystem, const AcousticSonarConfig& Config,
             const AcousticAdvancedPhysicsConfig* Profile, FAcousticReceiverHistory& History,
             AcousticSensorHandle& Sensor, Error& OutError)
{
    AcousticSensorHandle Pending = nullptr;
    if (!Subsystem.CreateSensor(History.Bind(Config), Pending, OutError, Profile)) return false;
    if (Sensor) Subsystem.DestroySensor(Sensor);
    Sensor = Pending;
    History.Reset();
    return true;
}
}
