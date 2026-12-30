// Compile the UE preset and installation path against the real ABI, without UE.
#include "AcousticModeProfile.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <vector>

using namespace AcousticModeProfile;
constexpr auto LFMode = ACOUSTIC_MODE_M1200D_LF_1200KHZ;
constexpr auto HFMode = ACOUSTIC_MODE_M1200D_HF_2100KHZ;

struct World {
    AcousticSceneHandle scene{};
    bool CreateSensor(const AcousticSonarConfig& cfg, AcousticSensorHandle& sensor,
                      int& error, const AcousticAdvancedPhysicsConfig* profile) {
        error = acoustic_create_sensor(scene, &cfg, &sensor);
        if (error) return false;
        if (profile && (error = acoustic_set_advanced_physics(sensor, profile))) {
            DestroySensor(sensor);
            return false;
        }
        return true;
    }
    void DestroySensor(AcousticSensorHandle sensor) { assert(!acoustic_destroy_sensor(sensor)); }
};

struct Device {
    AcousticSonarConfig cfg{};
    AcousticSensorHandle handle{};
    FAcousticReceiverHistory history;

    Device() {
        cfg.struct_size = sizeof(cfg);
        cfg.api_version = ACOUSTIC_API_VERSION;
        cfg.backend = ACOUSTIC_BACKEND_ELEMENT_HQ;
        cfg.random_seed = 42;
        cfg.output_mask = ACOUSTIC_OUT_POLAR_INTENSITY | ACOUSTIC_OUT_BEAM_IQ;
    }
    ~Device() { assert(!acoustic_destroy_sensor(handle)); }

    bool change(World& world, AcousticMode mode, bool reject = false, float range = 0.f) {
        auto next = cfg;
        Apply(next, mode, true);
        assert(next.rays_per_beam == 512 && next.max_bounces == 3);
        assert(next.num_elements == (mode == HFMode ? 160u : 256u));
        assert(next.element_pitch_m == (mode == HFMode ? 0.00035714285714285714f : .000625f));
        assert(next.num_beams == 512 && next.num_range_bins == 512);
        assert(next.range_max_m == (mode == HFMode ? 10.f : 40.f));
        if (range > 0) {
            assert(SetRange(next, next.range_min_m, range));
            assert(next.range_max_m == range);
        }
        auto profile = Frontend(next);
        assert(profile.pulse_length_m == (mode == HFMode ? .00225f : .0045f));
        assert(profile.elevation_sidelobe_strength == 1 && profile.num_subbands == 5);
        assert(profile.kaiser_beta == (mode == HFMode ? 1.45f : 2.1f));
        assert(profile.phase_aberration_rad == (mode == HFMode ? 0.09f : .18f));
        assert(profile.fractional_bandwidth == (mode == HFMode ? .30f : .18f));
        assert(profile.noise_fir_tap == (mode == HFMode ? 0.36f : 0.f));
        if (reject) profile.num_subbands = 2;
        int error = 0;
        if (!Install(world, next, &profile, history, handle, error)) return false;
        cfg = next;
        return true;
    }

    std::vector<unsigned char> ping(unsigned index) {
        const auto rows = cfg.num_range_bins, n = rows*cfg.num_beams;
        AcousticReceiverIO io{};
        history.Begin(io, cfg);
        assert(!io.restore);
        io.fork.enable_clean |= 1;
        std::vector<float> planes(n*6);
        std::vector<unsigned char> bytes(n*3);
        io.noisy_display = bytes.data();
        io.clean_fixed = bytes.data()+n;
        io.clean_free = bytes.data()+2*n;
        io.fork.clean_iq_re = planes.data();
        io.fork.clean_iq_im = planes.data()+n;
        io.fork.clean_polar = planes.data()+2*n;
        AcousticRenderOutputs out{};
        out.noise_fork = &io.fork;
        out.beam_iq_re = planes.data()+3*n;
        out.beam_iq_im = planes.data()+4*n;
        out.polar_intensity = planes.data()+5*n;
        AcousticPoseMotion pose{};
        for (int i=0; i<4; ++i) pose.transform_4x4[i*5] = 1;
        pose.timestamp_sec = .05*index;
        assert(!acoustic_render_ping(handle, &pose, &out));
        assert(io.snapshot->next_ping == index+1 && io.snapshot->seed == cfg.random_seed);
        assert(std::any_of(planes.begin(), planes.begin()+2*n, [](float x) {return x != 0;}));
        auto append = [&](const float* data, size_t count) {
            const auto* begin = reinterpret_cast<const unsigned char*>(data);
            bytes.insert(bytes.end(), begin, begin+count*sizeof(float));
        };
        append(planes.data(), planes.size());
        append(io.snapshot->noisy_gain, rows);
        append(io.snapshot->free_gain, rows);
        history.Commit();
        return bytes;
    }
};

int main() {
    World world;
    assert(!acoustic_create_scene_v2(0, &world.scene));
    AcousticMaterialDesc mat{};
    mat.acoustic_impedance = 9.e6f;
    mat.specular_weight = mat.diffuse_weight = .5f;
    mat.roughness_rms_m = .0001f;
    mat.corr_length_m = .05f;
    assert(!acoustic_register_materials(world.scene, &mat, 1));
    const float vertices[] = {.35f,-.2f,-.2f, .35f,-.2f,.2f, .35f,.2f,.2f, .35f,.2f,-.2f};
    const uint32_t indices[] = {0,1,2, 0,2,3};
    AcousticMeshDesc mesh{};
    mesh.mesh_id = mesh.instance_id = 1;
    mesh.num_vertices = 4;
    mesh.num_triangles = 2;
    mesh.vertices_xyz = vertices;
    mesh.indices_tri = indices;
    assert(!acoustic_upsert_mesh(world.scene, &mesh));
    for (float range : {0.f, .5f}) for (auto target : {LFMode, HFMode}) {
        Device hot, cold;
        assert(hot.change(world, target == HFMode ? LFMode : HFMode));
        hot.ping(0);
        const auto live = hot.handle;
        assert(!hot.change(world, target, true) && hot.handle == live);
        hot.ping(1);
        hot.history.SelfNoiseChanged(); // leave a pending restore from the old mode
        hot.cfg.rays_per_beam = 32;
        hot.cfg.max_bounces = 1;
        hot.cfg.gain_db = 7;
        hot.cfg.self_noise_level = .8f;
        assert(hot.change(world, target, false, range) && cold.change(world, target, false, range));
        for (unsigned j=0; j<3; ++j) {
            const auto a = hot.ping(j), b = cold.ping(j);
            assert(a == b);
            std::printf("target %.0f range %.2f ping %u: %zu bytes equal\n",
                        hot.cfg.center_freq_hz,hot.cfg.range_max_m,j,a.size());
        }
    }
    assert(!acoustic_destroy_scene(world.scene));
}
