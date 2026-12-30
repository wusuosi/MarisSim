"""Paired data must have a live receipt and two stable matching SHM stamps."""
import json
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "python"))
from marissim.water import WaterSession, preset, sensors, source, save_frame
from marissim.ipc_client import MSG_CONFIGURE_SENSOR


class Transport:
    def __init__(self):
        self._slots = {("rov0", k): SimpleNamespace(seq_id=7, sim_time_ns=12345678)
                       for k in ("water_rgb", "water_fls")}
        self.data = {"water_rgb": np.zeros((9, 64, 128), np.float32),
                     "water_fls": np.zeros((5, 512, 512), np.float32)}
        self.layout = {
            "water_rgb": dict(layout="rgb_reference_z_silt_gas_v1", height=64, width=128),
            "water_fls": dict(layout="raw_native_then_wet_silt_gas_shadow_v1", channels=5,
                              rows=512, beams=512, mode="LF", min_m=.1, max_m=10),
        }
        self.change = False

    def rpc(self, op, payload):
        if op == MSG_CONFIGURE_SENSOR:
            return {"water_enabled": payload["water_field"]["enabled"]}
        return dict(seq_id=7, sim_time_s=.012345678, agents={"rov0": {"water_sensors": self.layout}},
                    water_tick=7)

    def refresh_slots(self):
        pass

    def read_slot_view(self, agent, name, copy):
        stamp = self._slots[agent, name]
        if self.change:
            stamp.seq_id += 1
        return (self.data[name].copy() if copy else self.data[name]), stamp.seq_id


class WaterTests(unittest.TestCase):
    def setUp(self):
        self.client = Transport()
        self.session = WaterSession(SimpleNamespace(client=self.client, fixed_fps=50), sensors(128, 64, preview=True), preset(2))

    def test_preset_controls_and_limits(self):
        self.assertEqual([preset(n)["visibility_m"] for n in range(1, 5)], [12, 6.5, 3, 1.25])
        self.assertEqual(preset(4, snow=0)["snow"], 0)
        a = source([1, 2, 3])
        self.assertEqual(a["start_m"], a["end_m"])
        for mode, length in [("HF", 31), ("LF", 41), ("CUSTOM", 12)]:
            with self.assertRaises(ValueError):
                sensors(mode=mode, range_m=length)
        with self.assertRaises(ValueError):
            sensors(1920, 1080)
        with self.assertRaises(ValueError):
            preset(0)

    def test_optical_patches(self):
        self.assertGreater(preset(2)["patchiness"], 0)
        self.assertEqual(preset(2, patchiness=0)["patchiness"], 0)
        self.assertEqual(preset(2, patch_m=.5)["patch_m"], .5)
        for opts in (dict(patchiness=1.1), dict(patch_m=0), dict(patch_m=float("nan"))):
            with self.assertRaises(ValueError):
                preset(2, **opts)
        self.session.configure(preset(3, patch_m=2.4, patchiness=.45))
        cfg = json.loads(self.session.step()["metadata"])["config"]
        self.assertEqual((cfg["patch_m"], cfg["patchiness"]), (2.4, .45))

    def test_ignore_stale_or_torn_frames(self):
        stamp = self.client._slots["rov0", "water_rgb"]
        stamp.seq_id = 6
        with self.assertRaises(RuntimeError):
            self.session.step()
        stamp.seq_id = 7
        stamp.sim_time_ns += 1
        with self.assertRaises(RuntimeError):
            self.session.step()
        stamp.sim_time_ns -= 1
        self.client.change = True
        with self.assertRaises(RuntimeError):
            self.session.step()

    def test_reject_legacy_five_layers(self):
        del self.client.layout["water_fls"]
        self.client.data["water_fls"][1] = 160
        with self.assertRaises(ValueError):
            self.session.step()

    def test_reject_reused_slot_or_mode(self):
        self.client.layout["water_rgb"].update(height=128, width=64)
        with self.assertRaises(ValueError):
            self.session.step()
        self.client.layout["water_rgb"].update(height=64, width=128)
        self.client.layout["water_fls"]["mode"] = "HF"
        with self.assertRaises(RuntimeError):
            self.session.step()

    def test_reject_consistent_but_wrong_resolution(self):
        self.session.rig[0].update(width=1280, height=720)
        with self.assertRaisesRegex(RuntimeError, "shapes"):
            self.session.step()

    def test_reject_replayed_step_and_wrong_dt(self):
        with self.assertRaises(ValueError):
            self.session.step(dt=1/30)
        self.session.step()
        with self.assertRaisesRegex(RuntimeError, "sequence"):
            self.session.step()
        self.session.configure(preset(1), restart=True)
        with self.assertRaisesRegex(RuntimeError, "sequence"):
            self.session.step()

    def test_reject_clock_and_tick_discontinuity(self):
        self.session.last_seq = 6
        self.session.last_tick = 7
        with self.assertRaisesRegex(RuntimeError, "tick"):
            self.session.step()
        self.session.last_tick = 6
        self.session.last_ns = 12345678
        with self.assertRaisesRegex(RuntimeError, "clock"):
            self.session.step()

    def test_pair_roundtrip(self):
        self.client.data["water_rgb"][3:6] = .5
        self.client.data["water_fls"][0] = .75
        self.client.data["water_fls"][-1] = .25
        f = self.session.step()
        self.client.data["water_rgb"][:] = 0
        self.client.data["water_fls"][:] = 0
        with tempfile.TemporaryDirectory() as folder:
            path = save_frame(folder, f)
            with self.assertRaises(FileExistsError):
                save_frame(folder, f)
            with np.load(path, allow_pickle=False) as stored:
                self.assertEqual(stored["reference_rgb"].shape, (64, 128, 3))
                self.assertEqual(stored["reference_rgb"].mean(), .5)
                self.assertEqual(stored["reference_fls"].mean(), .75)
                self.assertEqual(stored["shadow"].mean(), .25)
                self.assertEqual(json.loads(str(stored["metadata"]))["water_tick"], 7)
                self.assertTrue(stored["preview_only"])
                self.assertTrue(json.loads(str(stored["metadata"]))["preview_only"])
