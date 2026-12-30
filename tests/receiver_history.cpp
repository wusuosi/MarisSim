#include "AcousticReceiverHistory.h"
#include "AcousticReceiverProfile.h"
#include <cassert>
#include <cstring>
#include <vector>

// Standalone integration of the actual bridge state handoff with ABI v2.
int main() {
    AcousticSceneHandle scene{};
    assert(!acoustic_create_scene_v2(0, &scene));
    AcousticSonarConfig cfg{};
    cfg.struct_size=sizeof(cfg);
    cfg.api_version=ACOUSTIC_API_VERSION;
    cfg.mode=ACOUSTIC_MODE_M1200D_HF_2100KHZ;
    cfg.backend=ACOUSTIC_BACKEND_ELEMENT_HQ;
    cfg.receiver=AcousticReceiverProfile::Select(2100000.f);
    cfg.num_range_bins=64;
    cfg.num_beams=32;
    cfg.num_elements=32;
    cfg.random_seed=33;
    cfg.range_max_m=2.f;
    AcousticPoseMotion pose{};
    for (int i=0;i<4;++i) pose.transform_4x4[5*i]=1;
    const auto n=cfg.num_range_bins*cfg.num_beams;
    std::vector<float> reference(n);
    for (int trial=0;trial<2;++trial) {
        FAcousticReceiverHistory history;
        cfg.gain_db=4;
        assert(history.Bind(cfg).receiver->max_gain_db==cfg.receiver->max_gain_db+4);
        cfg.gain_db=0;
        assert(history.Bind(cfg).receiver->max_gain_db==cfg.receiver->max_gain_db);
        AcousticSensorHandle sensor{};
        assert(!acoustic_create_sensor(scene,&cfg,&sensor));
        for (int j=0;j<3;++j) {
            if (trial && j) {
                // Reapply the same platform noise setting to isolate the
                // effect of native config resets from changing the signal.
                assert(!acoustic_update_sensor_config(sensor,&cfg));
                history.SelfNoiseChanged();
            }
            pose.timestamp_sec=.05*j;
            AcousticReceiverIO io{};
            history.Begin(io,cfg);
            assert(bool(io.restore)==bool(trial && j));
            AcousticRenderOutputs out{};
            out.noise_fork=&io.fork;
            std::vector<float> polar(n);
            out.polar_intensity=polar.data();
            assert(!acoustic_render_ping(sensor,&pose,&out));
            assert(io.snapshot->next_ping==unsigned(j+1));
            if (j==2) {
                if (!trial) reference=polar;
                else assert(!memcmp(reference.data(),polar.data(),n*sizeof(float)));
            }
            history.Commit();
        }
        history.Reset();
        AcousticReceiverIO io{};
        history.Begin(io,cfg);
        assert(!io.restore);
        assert(!acoustic_destroy_sensor(sensor));
    }
    assert(!acoustic_destroy_scene(scene));
}
