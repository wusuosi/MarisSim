#pragma once
#include "acoustic_c_api.h"
#include <vector>

// Config updates intentionally reset the native receiver. Carry both gain
// memories and the Philox counter across automatic self-noise changes only.
// Use separate banks so an unsuccessful ping cannot overwrite the last receipt.
class FAcousticReceiverHistory
{
public:
    // The UE gain control sets a trim on the calibrated AGC boost cap.
    // Keep the generated profile immutable across updates and sensors.
    AcousticSonarConfig Bind(AcousticSonarConfig Config)
    {
        if (Config.receiver)
        {
            Calibration = *Config.receiver;
            Calibration.max_gain_db += Config.gain_db;
            Config.receiver = &Calibration;
        }
        return Config;
    }

    void Reset()
    {
        State[0] = State[1] = {};
        Current = 0;
        Restore = false;
    }

    void SelfNoiseChanged()
    {
        Restore = State[Current].next_ping != 0;
    }

    void Begin(AcousticReceiverIO& IO, const AcousticSonarConfig& Config)
    {
        const auto Rows = Config.num_range_bins;
        if (State[Current].rows != Rows) Reset();
        const unsigned Next = 1 - Current;
        Gains[Next].resize(2 * Rows);
        State[Next] = {Rows, 0, 0, 0, Gains[Next].data(), Gains[Next].data() + Rows};
        IO = {};
        IO.struct_size = sizeof(IO);
        IO.fork.noise_seed = Config.random_seed;
        IO.fork.enable_clean = 2;
        IO.snapshot = &State[Next];
        if (Restore) IO.restore = &State[Current];
    }

    void Commit()
    {
        Current = 1 - Current;
        Restore = false;
    }

private:
    AcousticReceiverCalibration Calibration{};
    std::vector<float> Gains[2];
    AcousticReceiverState State[2]{};
    unsigned Current = 0;
    bool Restore = false;
};
