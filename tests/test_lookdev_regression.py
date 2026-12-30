"""Small, offline legacy capture pairs. Never start Unreal or modify a captured run."""

import csv
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import lookdev_regression as qa


def dump(path, obj):
    path.write_text(json.dumps(obj))


def fixture(root, side):
    sessions = {}
    hashes = dict.fromkeys(
        (
            *qa.BINARY,
            *qa.REPLAY_CODE,
            "configs/sim2real/play_rig.json",
            "configs/sim2real/lab_bindings.json",
            qa.LAB + "Materials/LabPool6x3/M_Dark.uasset",
            *(
                f"unreal/Plugins/UEAcousticBridge/Content/PhysicalMaterials/PM_{m}.uasset"
                for m in ("Concrete", "Steel", "Rubber")
            ),
        ),
        "a" * 64,
    )
    for tag, ids in qa.IDS.items():
        hashes.update(
            dict.fromkeys(
                (
                    f"configs/sim2real/{tag}_fixture.json",
                    f"configs/sim2real/{tag}_camera.csv",
                    f"真实数据/hit_server_{tag}/synchronization_matches.csv",
                ),
                "a" * 64,
            )
        )
        name = f"L_{tag.capitalize()}OpticalFixture"
        hashes[qa.MAPS + name + ".umap"] = side * 64
        n = len(ids)
        for repeat in (1, 2):
            dest = root / tag / str(repeat)
            (dest / "reference").mkdir(parents=True)
            session = f"ms_{side}_{tag}_{repeat}"
            sessions[f"{tag}/{repeat}"] = session
            (dest / "runtime.log").write_text(
                f"MarisSim IPC server ready in {name} (session={session}).\n"
                "Applied acoustic profile to sonar, frequency 2100000 Hz, elevation parameter 36.000 deg, sidelobe strength 1.0000\n"
            )
            for arm, p in (("sonar", dest), ("reference", dest / "reference")):
                dump(
                    p / "parameters.json",
                    {
                        "sensor": {
                            "id": arm,
                            "range_bins": qa.GRID[0],
                            "azimuth_bins": qa.GRID[1],
                            "output_gt": True,
                            "output_decomp": True,
                        },
                        "scene": {"recording": tag, "map": f"/MarisEnv_Tu160Sim2Real/Maps/{name}"},
                        "step": 1,
                        "selection": list(range(n)),
                    },
                )
                d = np.full((n, *qa.GRID), 0.5, np.float16)
                np.savez(
                    p / "replay.npz",
                    raw_id=ids,
                    test=(ids // 35 % 4 == 3) if tag == "play2" else np.ones(n, bool),
                    seq=np.arange(n) + 6,
                    sonar_s=ids * 0.1,
                    camera_s=ids * 0.1 + 0.01,
                    telemetry=np.tile([0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 1.0], (n, 1)),
                    T_pool_from_sensor=np.tile(np.eye(4), (n, 1, 1)),
                    polar=d,
                    direct=d / 2,
                    semantic=np.full(d.shape, 166, np.uint16),
                )
                with (p / "frames.csv").open("w", newline="") as f:
                    w = csv.writer(f)
                    w.writerow(["raw_id", *qa.METRICS])
                    w.writerows([k, 0.31, 0.5, 2.0, 3.0] for k in ids)
    dump(root / "complete.json", sessions)
    dump(
        root / "inputs.json",
        {"frames": {k: len(v) for k, v in qa.IDS.items()}, "head": "abc", "sha256": hashes},
    )


class RegressionTests(unittest.TestCase):
    def setUp(self):
        self.enterContext(
            patch.object(qa, "IDS", {"play2": np.array([0, 1, 105]), "play5": np.array([4, 5])})
        )
        self.enterContext(patch.object(qa, "GRID", (3, 4)))
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.b, self.a, self.out = root / "b", root / "a", root / "report"
        fixture(self.b, "b")
        fixture(self.a, "a")

    def change(self, path, key, idx, value):
        with np.load(path) as d:
            fields = dict(d)
        fields[key][idx] = value
        np.savez(path, **fields)

    def report(self):
        result = qa.run(self.b, self.a, self.out)
        self.assertEqual(result, qa.read(self.out / "report.json"))
        return result

    def test_pass_only_if_all_six_pairs_match(self):
        result = self.report()
        self.assertEqual(result["verdict"], "PASS")
        self.assertTrue(result["strict_equal"])
        self.assertEqual(len(result["channels"]), 4)
        self.assertEqual(len(result["channels"]["play5/reference"]["pairs"]), 6)
        with (self.out / "frames.csv").open() as f:
            self.assertEqual(len(list(csv.DictReader(f))), 5 * 2 * 6)
        with self.assertRaises(FileExistsError):
            self.report()

    def test_deterministic_shift_fails_even_for_one_cell_in_control(self):
        for repeat in ("1", "2"):
            self.change(
                self.a / "play5" / repeat / "reference/replay.npz", "direct", (1, 0, 0), 0.125
            )
        result = self.report()
        self.assertEqual(result["verdict"], "FAIL")
        channel = result["channels"]["play5/reference"]
        self.assertEqual(channel["fields"]["polar"], "PASS")
        stable = channel["cells_equal_within_each_version_but_different_across"]
        self.assertEqual(stable, {"semantic": 0, "direct": 1, "polar": 0})
        d = channel["pairs"]["B1-A2"]["direct"]
        self.assertEqual(d["changed_cells"], 1)
        self.assertEqual(d["worst_raw_id"], 5)
        self.assertAlmostEqual(d["mae"], 0.125 / 24)
        self.assertEqual(d["max_abs"], 0.125)

    def test_semantic_mismatch_is_categorical(self):
        for repeat in ("1", "2"):
            self.change(self.a / "play2" / repeat / "replay.npz", "semantic", (0, 0, 1), 0)
        result = self.report()
        self.assertEqual(result["verdict"], "FAIL")
        d = result["channels"]["play2/sonar"]["pairs"]["B1-A1"]["semantic"]
        self.assertEqual(d["changed_cells"], 1)
        self.assertNotIn("mae", d)

    def test_jitter_even_matching_cross_pairs_cannot_pass(self):
        for root in (self.a, self.b):
            self.change(root / "play2/2/replay.npz", "polar", (2, 0, 0), 0.50048828125)
        result = self.report()
        self.assertEqual(result["verdict"], "INCONCLUSIVE")
        self.assertFalse(result["strict_equal"])
        d = result["channels"]["play2/sonar"]["pairs"]
        self.assertEqual(d["B1-A1"]["polar"]["changed_cells"], 0)
        self.assertEqual(d["B1-B2"]["polar"]["changed_cells"], 1)
        self.assertEqual(d["B2-A1"]["polar"]["changed_cells"], 1)

    def test_duplicate_sessions(self):
        dump(self.a / "complete.json", qa.read(self.b / "complete.json"))
        self.assertEqual(self.report()["verdict"], "INCONCLUSIVE")

    def test_missing_binary(self):
        p = self.a / "inputs.json"
        inv = qa.read(p)
        del inv["sha256"][qa.BINARY[0]]
        dump(p, inv)
        self.assertEqual(self.report()["verdict"], "INCONCLUSIVE")

    def test_core_change(self):
        p = self.a / "inputs.json"
        inv = qa.read(p)
        inv["sha256"][qa.BINARY[-1]] = "c" * 64
        dump(p, inv)
        self.assertEqual(self.report()["verdict"], "INCONCLUSIVE")

    def test_clock_mismatch(self):
        self.change(self.a / "play5/1/replay.npz", "camera_s", 1, 0.9)
        self.assertEqual(self.report()["verdict"], "INCONCLUSIVE")

    def test_mixed_log_cannot_use_a_different_sessions_receipt(self):
        p = self.a / "play5/1/runtime.log"
        previous = (self.b / "play5/1/runtime.log").read_text()
        p.write_text(previous + p.read_text().splitlines()[0])
        self.assertEqual(self.report()["verdict"], "INCONCLUSIVE")

    def test_protected_material_change(self):
        path = self.a / "inputs.json"
        inv = qa.read(path)
        inv["sha256"][qa.LAB + "Materials/LabPool6x3/M_Dark.uasset"] = "c" * 64
        dump(path, inv)
        self.assertEqual(self.report()["verdict"], "INCONCLUSIVE")

    def test_no_nonfinite_cells(self):
        self.change(self.b / "play2/2/replay.npz", "polar", (0, 0, 0), np.nan)
        self.assertEqual(self.report()["verdict"], "INCONCLUSIVE")

    def test_reverse_p50_is_reported_separately(self):
        for repeat in ("1", "2"):
            p = self.a / "play2" / repeat / "frames.csv"
            p.write_text(p.read_text().replace("2.0,3.0", "2.0,4.0"))
        d = self.report()["channels"]["play2/sonar"]
        self.assertEqual(d["fields"]["echo_sim_p50_mm"], "FAIL")
        self.assertEqual(d["fields"]["echo_real_p50_mm"], "PASS")
