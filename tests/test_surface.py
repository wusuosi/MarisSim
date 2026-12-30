"""Synthetic S4 comparisons through the actual v2 ABI and the compiled UE catalog."""
from contextlib import closing
from copy import deepcopy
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
sys.path.insert(0, str(ROOT/"python"))
from marissim.sonar import physics as profiles


class LibraryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data, _ = profiles.load()

    def test_lambert_bounds(self):
        for field, value in [("lambert_power", 0), ("beta", 1.1), ("lambert_mu_db", 2),
                             ("longitudinal_loss_np_m", -1), ("shear_loss_np_m", 1)]:
            data = deepcopy(self.data)
            data["materials"]["materials"]["soft_mud"][field] = value
            with self.assertRaises(ValueError):
                profiles.validate(data)

    def test_bridge(self):
        self.assertEqual(profiles.bridge_header(self.data), (BRIDGE/"Public/AcousticCatalog.h").read_text())
        self.assertEqual((CORE/"core/include/acoustic_c_api.h").read_bytes(),
                         (BRIDGE/"ThirdParty/include/acoustic_c_api.h").read_bytes())
        with tempfile.TemporaryDirectory() as d:
            binary = Path(d)/"surface_s4"
            subprocess.run(["c++", "-O3", "-std=c++20", "-I", BRIDGE/"Public",
                            "-I", BRIDGE/"ThirdParty/include", "-I", CORE/"core/src/physics",
                            ROOT/"tests/surface_s4.cpp", "-o", binary], check=True)
            subprocess.run([binary], check=True)

    @unittest.skipUnless((CORE/"build/libacoustic_core.so").exists(), "requires a local acoustic core build")
    def test_frequency_angle_material(self):
        sys.path.insert(0, str(CORE/"bindings/python"))
        from acoustic_sim import wrapper as ac
        self.assertEqual(Path(ac.get_lib()._name).resolve(), (CORE/"build/libacoustic_core.so").resolve())
        with closing(ac.AcousticScene()) as scene:
            slots = profiles.register_materials(scene, self.data)
            self.assertEqual(set(slots), set(profiles.MATERIALS) | {"water_air", "painted_plastic_shell", "steel_plate"})
            scene.set_environment(ac.AcousticSSPProfile([0], [1500], turbidity_backscatter=0, sea_state=0))
            cfg = ac.AcousticSonarConfig(mode=ac.AcousticMode.CUSTOM, num_beams=1, num_range_bins=129,
                num_elements=16, rays_per_beam=1, element_pitch_m=1e-9, self_noise_level=0,
                max_bounces=1, range_min_m=0, range_max_m=2, azimuth_fov_deg=.00001,
                elevation_fov_deg=20, output_mask=29)
            names = "steel wood painted_plastic fine_sand soft_mud painted_plastic_shell steel_plate".split()
            with closing(ac.AcousticSensor(scene, cfg)) as sensor:
                data = {}
                for frequency, bw, width in [(1200000, .18, .6), (2100000, .30, .4)]:
                    cfg.center_freq_hz = frequency
                    cfg.beam_width_deg = width
                    sensor.update_config(cfg)
                    sensor.set_advanced_physics(ac.AcousticAdvancedPhysicsConfig(
                        fractional_bandwidth=bw, num_subbands=5, ambient_noise_pressure=0,
                        elem_phase_mismatch_rad=0, phase_aberration_rad=0, elem_gain_mismatch_std=0))
                    for angle in (0, 20, 35, 60):
                        s, c = np.sin(np.deg2rad(angle)), np.cos(np.deg2rad(angle))
                        vertices = np.array([[1-s*y, c*y, z] for y, z in [(-1,-1),(1,-1),(1,1),(-1,1)]])
                        for key, slot in slots.items():
                            scene.upsert_mesh(ac.AcousticMesh(1, vertices, np.array([[0,1,2],[0,2,3]]),
                                              np.array([slot,slot]), semantic_id=42, instance_id=1))
                            ping = sensor.render_ping(ac.AcousticPoseMotion(np.eye(4)), clean=True)
                            value = ping["clean_iq"][64,0]
                            self.assertTrue(np.isfinite(value) and abs(value)>0, (frequency, angle, key))
                            self.assertAlmostEqual(ping["gt_range_normal"][64,0,0], 1., places=5)
                            self.assertAlmostEqual(-ping["gt_range_normal"][64,0,1], c, places=5)
                            data[frequency, angle, key] = value
                        row = [data[frequency, angle, k] for k in names]
                        self.assertEqual(len(set(row)), len(row))
                        print(f"{frequency} Hz, {angle} deg |IQ|", dict(zip(names, np.round(np.abs(row).astype(float), 6).tolist())))
            for key in names:
                self.assertNotEqual(data[1200000, 0, key], data[2100000, 0, key])
                self.assertNotEqual(data[1200000, 0, key], data[1200000, 35, key])
            for f in (1200000, 2100000):
                self.assertGreater(abs(data[f,0,"steel"]), abs(data[f,0,"soft_mud"]))
                self.assertGreater(abs(data[f,0,"fine_sand"]), abs(data[f,0,"soft_mud"]))
