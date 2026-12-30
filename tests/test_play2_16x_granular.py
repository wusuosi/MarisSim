"""CPU regression checks for the approved 16x Play 2 fit reference."""

import sys
import unittest
from pathlib import Path
from unittest.mock import patch

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from marissim.sonar.paths import CORE

sys.path.insert(0, str(CORE / "bindings/python"))
from sim2real.tu160_sim2real.replay import granular
from sim2real.tu160_sim2real.replay import subdelay as replay
from sim2real.tu160_sim2real.geometry import surfaces
from sim2real.tu160_sim2real.release.native_bundle import SceneRecorder


class GranularTests(unittest.TestCase):
    def test_sensor_is_local_to_the_profile(self):
        before = replay.settings("extended")
        sensor, fixture = replay.base.sensor, surfaces.Fixture
        data, packets, cfg, adv, solid = granular.setup(granular.load())
        self.assertIs(sensor, replay.base.sensor)
        self.assertIs(fixture, surfaces.Fixture)
        self.assertEqual(before, replay.settings("extended"))
        self.assertEqual(packets, before[2])
        self.assertEqual(len(packets), 24)
        self.assertEqual(cfg.random_seed, 42)
        self.assertAlmostEqual(adv.kaiser_beta, .9936284422874451)
        self.assertAlmostEqual(cfg.receiver.gamma, 7.152884569296148)
        self.assertEqual(solid.p["optical_shape"], 2)
        self.assertEqual(solid.q["optical_shape"], 1)
        self.assertEqual(data["tank"]["layer"]["unresolved_log2_sd"], .71)
        self.assertEqual(before[0]["tank"]["layer"]["unresolved_log2_sd"], 1.008761617033)

    def test_scope_and_bounds(self):
        for raw in (105, 139, 699, 716):
            with self.assertRaises(ValueError):
                next(granular.render([raw]))
        text = granular.PLAN.read_text()
        for invalid in (text.replace("split: fit", "split: transfer"),
                        text.replace("value: 0.71,", "value: -1,"),
                        text.replace("-0.20955895583479534", "-999")):
            self.assertNotEqual(text, invalid)
            with patch.object(Path, "read_bytes", return_value=invalid.encode()):
                with self.assertRaises(ValueError):
                    granular.load()

    def test_timeline(self):
        reference = granular.load()["reference"]
        ids, _ = replay.timeline()
        self.assertEqual(len(ids), reference["frames"])
        self.assertEqual([i for i in ids if i - 1 not in ids], reference["reset_ids"])
        warm, requested = replay.timeline([142, 421])
        self.assertEqual(warm, (140, 141, 142, 420, 421))
        self.assertEqual(requested, {142, 421})

    @unittest.skipUnless(replay.fixture.MESH.is_file() and replay.base.DECODER.is_file(),
                         "needs the local aircraft mesh and decoder")
    def test_aircraft_and_material_slots(self):
        data, _, _, _, solid = granular.setup(granular.load())
        desc = granular.track("fit", [0])[0]
        scene = SceneRecorder()
        slots = replay.base.fixture_materials(scene, data, desc)
        solid.register(scene, slots, desc)
        replay.base.geometry(scene, desc, slots, prepare_mesh=solid.assign)
        aircraft = scene.meshes[1]
        self.assertEqual(len(aircraft.indices_tri), 7014)
        self.assertTrue(np.all(aircraft.tri_material_ids[-76:] == slots["strap"]))
        self.assertEqual(np.count_nonzero(aircraft.tri_material_ids == slots["panel"]), 1353)
        self.assertEqual(np.count_nonzero(aircraft.tri_material_ids == slots["painted_plastic"]), 1138)
        panel = scene.materials[slots["panel"]]
        self.assertEqual(panel["structure"]["backing"], 1)
        self.assertAlmostEqual(panel["structure"]["thickness_m"], .00218212843)
        self.assertAlmostEqual(panel["specular_weight"], .249996249)
        self.assertNotEqual(panel["specular_weight"], scene.materials[slots["painted_plastic_shell"]]["specular_weight"])
        points = aircraft.vertices_xyz[aircraft.indices_tri[-76:]].astype(float)
        normals = np.cross(points[:, 1] - points[:, 0], points[:, 2] - points[:, 0])
        self.assertTrue((np.linalg.norm(normals, axis=1) > 1e-7).all())


if __name__ == "__main__":
    unittest.main()
