"""Synthetic MarisWater / optical packet / two-frequency FLS integration."""
from contextlib import closing
from copy import deepcopy
import ctypes as ct
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from marissim.sonar.paths import CORE

BRIDGE = ROOT/"unreal/Plugins/UEAcousticBridge/Source/UEAcousticBridge"
WATER = ROOT/"unreal/Plugins/MarisWater/Source/MarisWater/Public"
sys.path.insert(0, str(ROOT/"python"))
from marissim.sonar import physics as profiles


class MediumTests(unittest.TestCase):
    def test_emitted_bubble_spectra(self):
        from marissim.water import preset
        cfg = preset(1)
        env = profiles.load()[0]["environment"]
        self.assertAlmostEqual(cfg["microbubble_share"],
                               sum(row["volume_share"] for row in env["bubbles"]["spectrum"][:2]))
        for key, upper in (("gas_size", 5), ("microbubble_share", 1),
                           ("microbubble_decay_per_s", 10), ("bubble_decay_per_s", 10)):
            for value in (True, -1, upper + .01, float("nan"), float("inf")):
                with self.assertRaises(ValueError):
                    preset(1, **{key: value})
            self.assertEqual(preset(1, **{key: upper})[key], upper)
        with tempfile.TemporaryDirectory() as d:
            exe = Path(d)/"bubble"
            subprocess.run(["c++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-I", BRIDGE/"Public", "-I", BRIDGE/"ThirdParty/include",
                            "-I", WATER, "-I", CORE/"core/src/physics",
                            ROOT/"tests/bubble_medium.cpp", "-o", exe], check=True)
            subprocess.run([exe], check=True)

    def test_profile(self):
        data, _ = profiles.load()
        self.assertEqual(profiles.medium_header(data), (WATER/"Water/MediumProfile.h").read_text())
        for name in ("sediment", "bubbles"):
            for key, value in [("width_m", 0), ("volume_share", .8), ("density_m4", 1e18)]:
                bad = deepcopy(data)
                bad["environment"][name]["spectrum"][0][key] = value
                with self.assertRaises(ValueError):
                    profiles.validate(bad)
        sys.path.insert(0, str(CORE/"bindings/python"))
        s = data["environment"]["sediment"]
        s["concentration_mg_l"] = 10.
        for row in s["spectrum"]:
            row["density_m4"] = .01/2650*row["volume_share"]/(4*np.pi/3*row["radius_m"]**3*row["width_m"])
        cell = profiles.medium_cell(data, (1, 0, -1), .2)
        self.assertEqual(cell.sediment_mg_l, 10)
        self.assertEqual(len(cell.sediment.width_m), 2)

    @unittest.skipUnless((CORE/"build/libacoustic_core.so").exists(), "build the paired core")
    def test_step(self):
        sys.path.insert(0, str(CORE/"bindings/python"))
        import acoustic_sim as ac
        from acoustic_sim.scenes import make_box_mesh
        with tempfile.TemporaryDirectory() as d, closing(ac.AcousticScene()) as scene:
            target = Path(d)/"step.so"
            subprocess.run(["c++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                            "-shared", "-fPIC", "-I", BRIDGE/"Public", "-I", BRIDGE/"ThirdParty/include",
                            "-I", WATER, "-I", CORE/"core/src/physics", ROOT/"tests/medium_s5.cpp",
                            CORE/"build/libacoustic_core.so", "-Wl,-rpath,"+str(CORE/"build"), "-o", target], check=True)
            step = ct.CDLL(str(target)).publish_frame
            step.argtypes = [ct.c_void_p, ct.c_int, ct.POINTER(ct.c_double)]
            mesh = make_box_mesh((2.125, 0, -1), (.25, 2, 2), 1, 8, 1, 1)
            mesh.normals_xyz = np.zeros_like(mesh.vertices_xyz)
            scene.upsert_mesh(mesh)
            scene.register_materials([ac.AcousticMaterial(8, 9e6, 0, 1, .01, longitudinal_speed_mps=1500)])
            cfg = ac.AcousticSonarConfig(mode=ac.AcousticMode.CUSTOM, num_elements=16,
                num_beams=1, num_range_bins=513, rays_per_beam=1, max_bounces=1,
                range_min_m=0, range_max_m=4, azimuth_fov_deg=1, elevation_fov_deg=30,
                element_pitch_m=1e-9, output_mask=29, self_noise_level=0)
            with closing(ac.AcousticSensor(scene, cfg)) as sensor:
                iq = {1200000: [], 2100000: []}
                optics = []
                for stage in range(4):
                    receipt = (ct.c_double*4)()
                    self.assertEqual(step(scene._handle, stage, receipt), 0)
                    optics.append(list(receipt[:3]))
                    for freq, series in iq.items():
                        cfg.center_freq_hz = freq
                        sensor.update_config(cfg)
                        sensor.set_advanced_physics(ac.AcousticAdvancedPhysicsConfig(
                            fractional_bandwidth=.18, num_subbands=5, ambient_noise_pressure=0))
                        pose = ac.AcousticPoseMotion(ac.make_pose_matrix(0, 0, -1), timestamp_sec=receipt[3])
                        series.append(sensor.render_ping(pose, clean=True)["clean_iq"][:, 0])
                print("MarisWater center gas, peak gas, center red", optics)
                self.assertEqual(optics[0], optics[3])
                self.assertGreater(optics[1][1], 0)
                self.assertGreater(optics[2][0], optics[1][0])
                self.assertNotEqual(optics[2][2], optics[0][2])
                for freq, (clear, enter, transit, gone) in iq.items():
                    self.assertEqual((gone.shape, gone.dtype), (clear.shape, clear.dtype))
                    self.assertTrue(np.isfinite(gone).all())
                    self.assertEqual(gone.tobytes(), clear.tobytes())
                    self.assertGreater(abs(clear[256]), 0)
                    self.assertEqual(enter[256], clear[256])
                    ratio = transit[256]/clear[256]
                    self.assertLess(abs(ratio), .999)
                    self.assertGreater(np.linalg.norm(transit[:200]), 0)
                    self.assertEqual(np.linalg.norm(gone[:200]), 0)
                    print(f"MarisWater {freq} Hz shadow {20*np.log10(abs(ratio)):.4f} dB, "
                          f"cloud energy {np.linalg.norm(transit[:200])**2:.6g}, restored bitwise")

    def test_native_receipts(self):
        from types import SimpleNamespace
        from marissim.water import read_s5, s5_sensors
        rig = s5_sensors(128, 64)
        layouts, slots, data = {}, {}, {}
        for item in rig:
            key = item["id"]
            slots["rov", key] = SimpleNamespace(seq_id=9, sim_time_ns=20000000)
            if "mode" in item:
                layouts[key] = dict(layout="native_medium_v2", faults_enabled=False, water_tick=8, mode=item["mode"],
                                    channels=1, rows=512, beams=512, min_m=.1, max_m=10.)
                data[key] = np.zeros((1, 512, 512), np.float32)
            else:
                layouts[key] = dict(layout="maris_water_view_bgra8_v1", water_tick=8, height=64, width=128)
                data[key] = np.full((64, 128, 4), [1, 2, 3, 4], np.uint8)
        ack = dict(agents={"rov": {"water_sensors": layouts}}, seq_id=9, sim_time_s=.02, water_tick=8)
        client = SimpleNamespace(_slots=slots, refresh_slots=lambda: None,
                                 read_slot_view=lambda a, k, copy: (data[k].copy(), 9))

        def read():
            return read_s5(client, ack, "rov", rig)

        self.assertEqual(read()["rgb"][0, 0].tolist(), [3, 2, 1])
        for key, bad in (("mode", "LF"), ("water_tick", 7), ("layout", "preview_only"),
                         ("channels", 5), ("max_m", 20), ("preview_only", True), ("faults_enabled", True)):
            layouts["water_hf"][key] = bad
            with self.assertRaises(ValueError):
                read()
            layouts["water_hf"] = dict(layouts["water_lf"], mode="HF")
        slots["rov", "water_hf"].sim_time_ns -= 1
        with self.assertRaises(RuntimeError):
            read()
