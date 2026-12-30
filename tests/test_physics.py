"""Offline contract checks. Never load the editor or inspect a UE scene."""
from copy import deepcopy
from pathlib import Path
import re
import subprocess
import sys
import unittest
from unittest.mock import Mock

import yaml

ROOT = Path(__file__).resolve().parents[1]
BRIDGE = ROOT / "unreal/Plugins/UEAcousticBridge/Source/UEAcousticBridge"
sys.path.insert(0, str(ROOT / "python"))
from marissim.sonar import physics as profiles
from marissim.water import sensors
from marissim.sonar import capture as v15_pairs


class ProfileTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.config, cls.hashes = profiles.load()

    def test_catalog(self):
        self.assertEqual(len(self.hashes), 4)
        self.assertEqual(self.hashes, profiles.load()[1])
        lib = self.config["materials"]
        self.assertEqual(len(lib["materials"]), 15)
        self.assertEqual(set(lib["interfaces"]), {"water_air"})
        shell = lib["structures"]["painted_plastic_shell"]
        self.assertEqual(shell["thickness_m"], .001)
        self.assertEqual(lib["materials"][shell["material"]]["model"], "elastic_halfspace")

    def test_invalid_profiles(self):
        for path, value in (
            ("environment.ssp", [{"depth_m": 1, "speed_mps": 1500}]*2),
            ("environment.ssp", [{"depth_m": z, "speed_mps": 1500} for z in (4, 4.00000001)]),
            ("environment.bubbles.spectrum", [{"radius_m": .0001, "density_m4": 1e40}]),
            ("environment.temperature_c", float("nan")),
            ("environment.bubbles.gas_fraction", .1),
            ("environment.water_layers", True),
            ("materials.materials.steel", self.config["materials"]["materials"]["soft_mud"]),
            ("materials.materials.steel.cs_mps", 0),
            ("materials.materials.steel.semantic_id", 160),
            ("materials.interfaces.water_air.cs_mps", 100),
            ("materials.structures.painted_plastic_shell.material", "soft_mud"),
            ("materials.structures.painted_plastic_shell.thickness_m", -1),
            ("sonar_physics.backend", "other"),
            ("sonar_physics.device", "unregistered"),
            ("sonar_physics.modes.hf.aperture_m", .001),
            ("sonar_physics.modes.lf.num_subbands", 4),
            ("sonar_physics.modes.lf.num_beams", True),
            ("receiver_calibration.devices.m1200d.lf.r2", [{"row": 0, "gain": 1}]),
            ("receiver_calibration.devices.m1200d.lf.r2", [{"range_m": 1, "gain": 1}]*2),
            ("receiver_calibration.devices.m1200d.hf.r3.attack_s", 0),
        ):
            with self.subTest(path=path):
                cfg = deepcopy(self.config)
                *parents, key = path.split(".")
                target = cfg
                for field in parents:
                    target = target[field]
                target[key] = value
                with self.assertRaises(ValueError):
                    profiles.validate(cfg)

    def test_duplicate_key(self):
        with self.assertRaises(ValueError):
            yaml.load("version: 2\nversion: 2", Loader=profiles.UniqueKeys)

    def test_preview_boundary(self):
        self.assertFalse(any(item["water_layers"] for item in sensors()))
        self.assertTrue(all(item["water_layers"] for item in sensors(preview=True)))
        sensor = Mock()
        sensor.render_ping.return_value = {"preview_only": True}
        with self.assertRaisesRegex(ValueError, "preview-only"):
            v15_pairs.capture(sensor, None, noise_seed=2, scene_id="preview", advanced=Mock())


class BridgeTests(unittest.TestCase):
    def test_v2_symbols(self):
        header = BRIDGE / "ThirdParty/include/acoustic_c_api.h"
        source = (BRIDGE / "Private/AcousticCoreLoader.cpp").read_text()
        decl = (BRIDGE / "Public/AcousticCoreLoader.h").read_text()
        bindings = re.findall(r'BindSym\("(acoustic_\w+)", Api\.(\w+)\)', source)
        self.assertEqual(len(bindings), 16)
        self.assertEqual(set(re.findall(r'\b(acoustic_\w+)\(', header.read_text())),
                         {sym for sym, _ in bindings})
        for sym, field in bindings:
            self.assertIn(f"decltype(&{sym}) {field} = nullptr", decl)
        self.assertIn(("acoustic_create_scene_v2", "create_scene"), bindings)
        # Project headers must be usable by a strict C translation unit.
        subprocess.run(["cc", "-std=c11", "-Werror", "-pedantic", "-fsyntax-only",
                        "-I", header.parent, "-xc", "-"], input=b'''
#include "acoustic_c_api.h"
_Static_assert(ACOUSTIC_API_VERSION == 2, "version mismatch");
void setup(AcousticRenderOutputs *out, AcousticNoiseFork *fork) {
    out->noise_fork = fork;
    fork->enable_clean = 1;
}
''', check=True)
        for core in (ROOT / "third_party/ocean-acoustic-fls", ROOT.parent / "ocean-acoustic-fls"):
            original = core / "core/include/acoustic_c_api.h"
            if original.exists():
                self.assertEqual(header.read_bytes(), original.read_bytes())
                break
