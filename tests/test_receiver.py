"""Native display, frozen scoring definitions and Separation from the legacy driver."""
from contextlib import closing
from copy import deepcopy
from dataclasses import replace
from pathlib import Path
import json
import subprocess
import tempfile
import sys
import unittest

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from marissim.sonar.paths import CORE, core_root
sys.path[:0] = [str(ROOT/"python"), str(CORE/"bindings/python")]
from scripts import generate_receiver as generate
from marissim.eval import metrics
from sim2real.tu160_sim2real.replay import base as replay
from marissim.sonar import capture as v15_pairs


class ReceiverTests(unittest.TestCase):
    def test_pinned_and_paired_core_resolution(self):
        self.assertEqual(replay.CORE, generate.CORE)
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)/"host"
            pinned = root/"third_party/ocean-acoustic-fls"
            paired = root.parent/"ocean-acoustic-fls"
            pinned.mkdir(parents=True)
            for source in (paired, pinned):
                header = source/"core/include/acoustic_c_api.h"
                header.parent.mkdir(parents=True)
                header.touch()
                self.assertEqual(core_root(root), source)
            # The sibling build must not take precedence over pinned sources.
            (paired/"build").mkdir()
            (paired/"build/libacoustic_core.so").touch()
            self.assertEqual(core_root(root), pinned)

    def test_covered_backing(self):
        from unittest.mock import Mock
        scene = Mock()
        data, _ = replay.profiles.load()
        spec = dict(recording="play2", rubber_top_m=-1.34)
        slots = replay.fixture_materials(scene, data, spec)
        self.assertNotEqual(slots["concrete"], slots["covered_backing"])
        original = scene.register_materials.call_args_list[0].args[0][slots["concrete"]]
        backing, = scene.register_materials.call_args.args[0]
        self.assertEqual(backing.material_id, slots["covered_backing"])
        self.assertEqual(bytes(backing.structure), bytes(original.structure))
        self.assertEqual(backing.acoustic_impedance, original.acoustic_impedance)
        self.assertAlmostEqual(backing.specular_weight+backing.diffuse_weight, 1.)
        cover = data["tank"]["cover"]
        self.assertAlmostEqual(1.-backing.transmission_loss, cover["return_power"])
        self.assertAlmostEqual(backing.diffuse_weight, cover["beta"])
        self.assertIsNone(backing.beta)  # v2 loss field shares storage with Lambert cap
        self.assertGreater(backing.transmission_loss, 0.)
        self.assertLess(backing.transmission_loss, 1.)
        with self.assertRaises(ValueError):
            replay.fixture_materials(scene, data, dict(spec, rubber_top_m=-1.4))

    def test_glint_partition(self):
        x = np.full((1, 352, 256), 18, np.uint8)
        x[0, 200, [15, 36, 120, 190, 240]] = [255, 138, 218, 137, 255]
        x[0, 200, 119] = 129
        mask = np.zeros((1, 88, 64), bool)
        mask[0, 50, 30] = True
        report = metrics.glints(x, mask)
        self.assertEqual(metrics.statistics(x, mask)["peaks"], 2)
        self.assertEqual(report["inside"]["n"], 1)
        self.assertEqual(report["outside"]["n"], 1)
        self.assertEqual(report["inside"]["half_height_beams"], 2)
        self.assertEqual(report["outside"]["peak_excess_dn"], 120)
        self.assertEqual(report["dark_fraction_lt15"], 15/16)
        self.assertEqual(metrics.glints(x*0, mask)["inside"], {"n": 0})

    def test_glint_neighbors(self):
        # Same position in a different ping cannot supply a neighbor.
        frame = np.array([0, 0, 0, 1])
        y = np.array([200, 203, 206, 200])
        b = np.full(4, 120)
        radial = metrics.peak_neighbors(frame, y, b)
        self.assertEqual(radial["pairs_20mm"], 3)
        self.assertEqual(radial["with_neighbor_20mm"], 3)
        self.assertAlmostEqual(radial["radial_cos2"], 1.)
        self.assertEqual(radial["triplets_20mm"], dict(centres=3, aligned=3, fraction=1.))
        side = metrics.peak_neighbors(frame[:2], y[[0, 0]], b[:2]+[0, 5])
        self.assertAlmostEqual(side["radial_cos2"], -1.)
        far = metrics.peak_neighbors(frame[:2], y[:2]+[0, 10], b[:2])
        self.assertIsNone(far["radial_cos2"])

    def test_cylinder_rims(self):
        from acoustic_sim.scenes import make_cylinder_mesh
        axis = np.array([.1, .2, .4])
        m = make_cylinder_mesh((0, 0, 0), axis, .005, 64, 1, 1, 1, 1, analytic_normals=True)
        normal = m.normals_xyz[m.indices_tri].reshape(64, 4, 3, 3)
        axial = normal @ (axis/np.linalg.norm(axis))
        np.testing.assert_allclose(axial[:, :2], 0, atol=1.e-5)
        np.testing.assert_allclose(axial[:, 2], -1, atol=1.e-6)
        np.testing.assert_allclose(axial[:, 3], 1, atol=1.e-6)
        np.testing.assert_allclose(np.linalg.norm(normal, axis=3), 1, atol=1.e-5)

    def test_layer_threshold(self):
        from types import SimpleNamespace
        from sim2real.tu160_sim2real.replay.offline import pressure_threshold, layer_counts
        display = dict(gamma=7, floor_db=-185, ceiling_db=-46)
        for dn in (1, 100, 150, 240, 255):
            p = pressure_threshold(display, dn)
            limited = p/(1+(p/10**(-46/20))**4)**.25
            self.assertAlmostEqual(255*((20*np.log10(limited)+185)/139)**7, dn-.5)
        with self.assertRaises(ValueError):
            pressure_threshold(display, 0)
        # One gate lifted, the other attenuated. Fixed gain follows the
        # noisy branch even where the two displays give different bytes.
        z = np.array([[.3j, .3], [2, 2j]])*pressure_threshold(display, 150)
        ping = dict(clean_iq=z, response=np.array([2., 1.]),
                    receiver_state=SimpleNamespace(noisy_gain=np.array([2., .25])),
                    clean_fixed=np.array([[160, 160], [140, 140]]),
                    clean_free=np.full((2, 2), 155), noisy_display=np.zeros((2, 2)))
        result = layer_counts(ping, np.eye(2, dtype=bool), display, 150)
        self.assertEqual(result, dict(pixels=2, iq=1, r2=1, fixed=1, free=2, noisy=0,
                                      lowered=1, raised=1, rounding_mismatches=0))

    def test_schema_bridge(self):
        from marissim.sonar import physics
        data, _ = physics.load()
        for section, key, value in (("r1", "self_noise_level", -0.01),
                                    ("r1", "noise_fir_tap", 1.01), ("r1", "tail_scale_db", -1), ("r1", "lna_knee", 2),
                                    ("r3", "headroom_db", -1), ("r3", "max_gain_db", 121)):
            bad = deepcopy(data)
            bad["receiver_calibration"]["devices"]["m1200d"]["hf"][section][key] = value
            with self.assertRaises(ValueError):
                physics.validate(bad)
        bad = deepcopy(data)
        bad["sonar_physics"]["modes"]["hf"]["phase_aberration_rad"] = -1
        with self.assertRaises(ValueError):
            physics.validate(bad)
        self.assertEqual(generate.header(data), generate.OUTPUT.read_text())
        base = generate.OUTPUT.parent.parent
        subprocess.run(["c++", "-std=c++17", "-fsyntax-only", "-x", "c++",
                        "-I", base/"Public", "-I", base/"ThirdParty/include", "-"],
                       input=b'''#include "AcousticReceiverProfile.h"
using namespace AcousticReceiverProfile;
static_assert(HFPlatformNoise > 0 && HFPlatformNoise <= 1);
static_assert(PlatformNoise(1200000.f) == 0.f);
static_assert(PlatformNoise(2100000.f) == HFPlatformNoise);
static_assert(HF.knot_count == sizeof(HF_gain)/sizeof(float));
static_assert(LF.knot_count == sizeof(LF_range_m)/sizeof(float));
static_assert(HFFrontend().struct_size == sizeof(AcousticAdvancedPhysicsConfig));
static_assert(HFFrontend().noise_fir_tap > 0 && HFFrontend().num_subbands == 5);
static_assert(HF.range_m[1] > HF.range_m[0] && HF.gamma > 0);
''', check=True)

    def test_tank_profile(self):
        import ctypes
        import acoustic_sim as ac
        from marissim.sonar import physics
        from marissim.sonar import config as tank
        shared, _ = physics.load()
        data, hashes = tank.load()
        self.assertEqual(hashes[tank.PLAN.name], replay.fixture._sha(tank.PLAN))
        self.assertEqual(physics.load()[0], shared)
        self.assertNotIn("tank", shared)
        self.assertEqual(bytes(tank.frontend(data, "lf")), bytes(physics.frontend(shared, "lf")))
        cfg, adv = replay.sensor(data)
        self.assertEqual(cfg.rays_per_beam, 2048)
        self.assertEqual(ctypes.sizeof(adv), 172)
        self.assertEqual(adv.struct_size, ctypes.sizeof(ac.AcousticAdvancedAcquisitionConfig))
        self.assertLessEqual(adv.fractional_bandwidth*cfg.center_freq_hz, 750/replay.fixture.DR_M)
        self.assertEqual(cfg.receiver.negative_tail_probability, 0)
        self.assertEqual(adv.tgc_end_m, np.float32(cfg.range_max_m))
        self.assertGreater(adv.elevation_height_m, 0)
        self.assertEqual(adv.elevation_steering_rad, np.float32(data["tank"]["acquisition"]["elevation_steering_rad"]))
        self.assertGreater(adv.iq_full_scale, 0)
        self.assertGreater(adv.resonance_fraction, 0)
        self.assertGreater(adv.resonance_time_s, 0)
        self.assertEqual(adv.range_ring_strength, 0)
        self.assertGreater(adv.layer.short_correlation_ratio, 0)
        q = data["tank"]["suspension"]
        self.assertEqual(adv.volume_samples_per_packet, round(4*np.pi/3*q["support_m"]**3*q["number_m3"]))
        cell = tank.suspension(data)
        self.assertEqual(q["kind"], "sediment")
        self.assertEqual(cell.gas_fraction, 0.)
        size = cell.sediment
        number = np.multiply(size.density_m4, size.width_m)
        self.assertAlmostEqual(number.sum(), q["number_m3"])
        self.assertTrue(np.all(np.diff(size.radius_m) > 0))
        # Compute the third moment independently of the numerical quadrature.
        third = q["radius_m"]**3*np.exp(4.5*q["log_radius_sd"]**2)
        mass = 4*np.pi/3*third*q["number_m3"]*2650000
        self.assertAlmostEqual(cell.sediment_mg_l/mass, 1., places=10)
        self.assertAlmostEqual(number @ np.power(size.radius_m, 3)/(number.sum()*third), 1., places=10)
        self.assertEqual(cell.velocity_mps[2], q["speed_z_mps"])
        for group, key, value in (("cover", "return_power", 1.1), ("acquisition", "extra", 0),
                                  ("layer", "grain_ratio", float("nan")),
                                  ("acquisition", "resonance_time_s", 0),
                                  ("acquisition", "tgc_start_m", 2), ("suspension", "support_m", 100)):
            bad = deepcopy(data)
            bad["tank"][group][key] = value
            with self.assertRaises(ValueError):
                tank.validate(bad)
        q["number_m3"] = 0
        self.assertIsNone(tank.suspension(data))
        self.assertEqual(tank.frontend(data, "hf").volume_samples_per_packet, 0)
        self.assertEqual(physics.load()[0], shared)

    def test_suspension_species(self):
        from marissim.sonar import config as tank
        data, _ = tank.load()
        q = data["tank"]["suspension"]
        q.update(kind="bubbles", radius_m=25.e-6, log_radius_sd=0, speed_z_mps=.001)
        tank.validate(data)
        c = tank.suspension(data)
        self.assertEqual(c.sediment_mg_l, 0.)
        self.assertEqual(c.velocity_mps[2], .001)
        self.assertEqual(len(c.bubbles.radius_m), 1)
        self.assertAlmostEqual(c.bubbles.density_m4[0]*c.bubbles.width_m[0], q["number_m3"])
        self.assertAlmostEqual(c.gas_fraction/(4*np.pi/3*q["radius_m"]**3*q["number_m3"]), 1.)
        for key, value in (("kind", "unknown"), ("log_radius_sd", -1.)):
            bad = deepcopy(data)
            bad["tank"]["suspension"][key] = value
            with self.assertRaises(ValueError):
                tank.validate(bad)

    def test_tank_design_schema(self):
        import yaml
        from marissim.sonar import config as tank
        design = tank.plan()
        data, _ = tank.load()
        self.assertEqual(data["materials"]["materials"]["painted_plastic"]["lambert_power"],
                         design["paint_lambert_power"])
        for change in ({"selected": "missing"}, {"per_beam": 256}, {"knots_m": [0, .54, .54]},
                       {"knots_m": [0, .5, .6]},
                       {"profiles": {"front_end": [1.]}}, {"paint_lambert_power": -1.}):
            with self.subTest(change=change), self.assertRaises(ValueError):
                tank.parse(yaml.safe_dump(design | change))
        with self.assertRaises(ValueError):
            tank.parse(tank.PLAN.read_text() + "\ngamma: 7\n")

    def test_joint_design(self):
        from sim2real.tu160_sim2real.replay import calibrate as cal
        data = replay.profiles.load()[0]
        array = data["sonar_physics"]["modes"]["hf"]
        self.assertAlmostEqual(array["element_pitch_m"]*array["center_freq_hz"]/1500., .5, places=9)
        self.assertAlmostEqual(array["aperture_m"], 159*array["element_pitch_m"], places=12)
        chosen = cal.selected(data)
        for name in cal.plan()["profiles"]:
            d = deepcopy(data)
            cal.configure(d, name)
            replay.profiles.validate(d)
            self.assertEqual(cal.selected(d), name)
            self.assertEqual(cal.fitted(d)["hf"]["display"]["gamma"], 7)
            frontend = replay.profiles.frontend(d, "hf")
            for key in ("phase_aberration_rad", "kaiser_beta", "pulse_length_m", "fractional_bandwidth"):
                self.assertEqual(getattr(frontend, key), np.float32(cal.plan()[key]))
            self.assertEqual(d == data, name == chosen)
        bad = deepcopy(data)
        bad["sonar_physics"]["modes"]["hf"]["kaiser_beta"] += .1
        with self.assertRaises(ValueError):
            cal.selected(bad)
        bad = deepcopy(data)
        bad["sonar_physics"]["modes"]["hf"]["element_pitch_m"] *= 1.01
        with self.assertRaises(ValueError):
            cal.selected(bad)
        data["materials"]["materials"]["concrete"]["beta"] = .9
        with self.assertRaises(ValueError):
            cal.selected(data)
        with self.assertRaises(ValueError):
            cal.rank([])

    def test_sub_beam_shoulders(self):
        from scripts.check_offline import profile
        line = np.zeros(51)
        line[25] = 10
        line[19:23], line[28:32] = 1, 3
        line[9:19], line[32:42] = .5, 1.5
        p = profile(line)
        self.assertEqual(p["3-6"]["side_ratios"], [.1, .3])
        self.assertEqual(p["7-16"]["side_ratios"], [.05, .15])
        self.assertEqual(p["3-6"]["mean_square"], 5)
        self.assertEqual(p["7-16"]["ratio"], .1)

    def test_fit_inverts_limiter(self):
        from sim2real.tu160_sim2real.replay import calibrate as cal
        # Same pre-limiter pressure at each knot. Verify forward pressure
        # and gamma after undoing the quiet-field calibration.
        r = (np.arange(352)+.5)*replay.fixture.DR_M
        dn = np.broadcast_to(np.where(r < .3, 24, 51)[None, :, None], (2, 352, 4))
        noise = np.full_like(dn, .002, dtype=float)
        ceiling, gamma = -50, 5
        floor, curve, quiet = cal.response([0, .54], dn, noise, ceiling, gamma)
        self.assertEqual(curve[1]["gain"], 1.)
        pressure = np.array([k["gain"]*.002 for k in curve[:2]])
        limited = pressure/(1+(pressure/10**(ceiling/20))**4)**.25
        restored = 255*((20*np.log10(limited)-floor)/(ceiling-floor))**gamma
        np.testing.assert_allclose(restored, quiet["dn"], atol=.001)
        with self.assertRaises(ValueError):
            cal.response([0, .54], np.full_like(dn, 255), noise, ceiling, gamma)

    def test_upper_histogram(self):
        x = np.array([203, 204, 205, 206, 206, 207, 208, 209, 220, 240, 255], np.uint8)
        stats = metrics.highlights(x)
        self.assertEqual(stats["histogram"][206], 2)
        self.assertEqual(stats["local_ratio_206"], 2)
        self.assertEqual(stats["count_ge_220"], 3)
        self.assertEqual(stats["count_ge_240"], 2)
        self.assertEqual(stats["dn"][-1], 255)

    def test_lf_boost_and_hf_gain_archive(self):
        from scripts import check_agc as check
        from sim2real.tu160_sim2real.replay.offline import write
        data = replay.profiles.load()[0]
        lf = check.lf_control(data)
        for field in ("noisy_db", "free_db"):
            self.assertEqual(lf["control"][field], 0)
            self.assertAlmostEqual(lf["weak"][field], 6, places=4)
            self.assertTrue(0 < lf["knee"][field] < 6)
            self.assertLess(lf["strong"][field], 0)
        self.assertGreater(lf["weak"]["fixed_dn"], lf["control"]["fixed_dn"])

        with tempfile.TemporaryDirectory() as d:
            path = Path(d)/"receipt.json"
            write(path, check.hf_trace(data))
            trace = json.loads(path.read_text())
        self.assertEqual(len(trace["pings"]), 12)
        self.assertNotEqual(trace["summary"]["noisy"], trace["summary"]["free"])
        for arm in ("noisy", "free"):
            stats = trace["summary"][arm]
            self.assertEqual(stats["n"], 12*352)
            self.assertEqual(stats["delta_n"], 10*352)
            self.assertGreater(stats["max_abs_delta_db"], stats["mean_abs_delta_db"])
            self.assertGreater(stats["mean_abs_delta_db"], 0)
            self.assertTrue(0 < stats["upper_fraction"] < 1)
            for ping in trace["pings"]:
                row = ping[arm]
                self.assertEqual(row["n"], 352)
                self.assertEqual(row["mean_abs_delta_db"] is None, ping["raw_id"] in (0, 10))
                levels = [row[k+"_db"] for k in ("min", "p5", "p50", "p95", "max")]
                self.assertEqual(sorted(levels), levels)
                self.assertTrue(np.isfinite(levels).all())

    def run_bridge(self, name):
        base = generate.OUTPUT.parent.parent
        with tempfile.TemporaryDirectory() as d:
            binary = Path(d)/name
            subprocess.run(["c++", "-std=c++17", "-I", base/"Public", "-I", base/"ThirdParty/include",
                            ROOT/f"tests/{name}.cpp", "-L", CORE/"build", "-lacoustic_core",
                            f"-Wl,-rpath,{CORE}/build", "-o", binary], check=True)
            subprocess.run([binary], check=True)

    def test_thruster_history(self):
        self.run_bridge("receiver_history")

    def test_bridge_mode_switch(self):
        self.run_bridge("receiver_modes")

    def test_receiver_imports_and_data_guards(self):
        subprocess.run([sys.executable, "-B", "-c", """
import sys
sys.path.insert(0, "python")
from sim2real.tu160_sim2real.replay import calibrate as v15_calibrate
from marissim.sonar import capture as v15_pairs
from sim2real.tu160_sim2real.replay import offline as v15_offline
from sim2real.tu160_sim2real.replay import base as v15_replay
assert not [k for k in sys.modules if k.startswith("marissim.sonar.") and k.endswith("_receiver")]
"""], cwd=ROOT, check=True)
        self.assertEqual(tuple(len(pair[1]) for pair in replay.SPLITS.values()), (541, 175, 2098))
        self.assertFalse(set(replay.SPLITS["test"][1]) & set(replay.SPLITS["fit"][1]))
        for tag, ids in [("play5", [4]), ("play2", [105]), ("play2", [0, 0]), ("unknown", [0])]:
            with self.assertRaises(ValueError):
                replay.fixture.assert_fit_only_frames(tag, ids)
        for group in ("test", "transfer"):
            with self.assertRaises(ValueError):
                replay.track(group, {}, None)



    def test_native_pair(self):
        import acoustic_sim as ac
        from acoustic_sim.scenes import make_box_mesh
        data = replay.profiles.load()[0]
        with closing(ac.AcousticScene()) as scene:
            slots = replay.profiles.register_materials(scene, data)
            mat = slots["painted_plastic_shell"]
            scene.upsert_mesh(make_box_mesh((.62, 0, 0), (.01, .1, .1), 1, mat, 25, 1))
            cfg, adv = replay.sensor(data)
            pose = ac.AcousticPoseMotion(np.eye(4))
            with closing(ac.AcousticSensor(scene, cfg)) as device:
                device.set_advanced_physics(adv)
                pair = v15_pairs.capture(device, pose, noise_seed=5, reset=True, scene_id="plate", advanced=adv)
                self.assertTrue(pair["visible"].any())
                self.assertTrue((pair["material_id"][pair["visible"]] == mat).all())
                np.testing.assert_array_equal(pair["noisy_gain"], pair["clean_gain_fixed"])
                pose = replace(pose, timestamp_sec=.1)
                second = v15_pairs.capture(device, pose, noise_seed=5, scene_id="plate", advanced=adv)
                resumed = v15_pairs.capture(device, pose, restore=pair["state_after"], scene_id="plate", advanced=adv)
                self.assertEqual(second["state_before"].next_ping, 1)
                self.assertEqual(second["advanced_physics"]["num_subbands"], 5)
                self.assertEqual(second["advanced_physics"]["layer"]["short_log2_sd"], adv.layer.short_log2_sd)
                self.assertEqual(second["advanced_physics"]["iq_full_scale"], adv.iq_full_scale)
                for k in ("clean_iq", "noisy_iq", "clean_display_free", "clean_display_fixed", "noisy_display"):
                    self.assertEqual(second[k].tobytes(), resumed[k].tobytes())

                # Check the actual HF profile, including the pre-LNA noise FIR.
                fresh = replace(pose, timestamp_sec=0.)
                other = device.render_ping(fresh, noise_seed=9, reset=True, clean=True)
                self.assertEqual(other["clean_iq"].tobytes(), pair["clean_iq"].tobytes())
                self.assertNotEqual(other["beam_iq"].tobytes(), pair["noisy_iq"].tobytes())
                silent = replace(cfg, receiver=replace(cfg.receiver, noise_rms=0))
                device.update_config(silent)
                off = device.render_ping(fresh, reset=True, clean=True)
                self.assertEqual(off["beam_iq"].tobytes(), pair["clean_iq"].tobytes())
                for k in ("clean_fixed", "clean_free"):
                    self.assertEqual(off[k].tobytes(), off["noisy_display"].tobytes())
                forced = device.render_ping(fresh, reset=True, forced_gain=pair["noisy_gain"])
                self.assertEqual(forced["noisy_display"].tobytes(), pair["clean_display_fixed"].tobytes())
