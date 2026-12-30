"""Synthetic r123 prefix replays and fixed-prompt receipts. No UE or recordings."""
import contextlib
import copy
import hashlib
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import numpy as np
from PIL import Image

from scripts import pack_visual_blind as blind

NATIVE_TRUTH = blind.ref._truth


def pixels(source, tag, raw_id):
    # Asymmetry in both axes exposes flips, wrong offsets and interpolation.
    r, b = np.indices((352, 256), dtype=np.uint16)
    return ((r + b * 3 + raw_id + (17 if tag == "play5" else 0)) % 61
            + {"R": 0, "baseline": 70, "candidate": 140}[source]).astype(np.uint8)


def receipt(mapping):
    cases = []
    for name, row in mapping.items():
        scores = {f"V{i}": 0 for i in range(1, 9)}
        if len(row["raw_ids"]) == 1:
            scores["V7"] = "N/A"
        pref = "A" if row["slot_A"] == "candidate" else "B"
        cases.append(dict(case_id=name, scores_A=scores.copy(), scores_B=scores.copy(),
                          preference="TIE" if row["control_type"] == "identical" else pref))
    return dict(overall_verdict="PASS", summary="两侧无阻断", cases=cases, defects=[],
                reviewed_count=len(cases), missing_or_unusable=[])


def case(data, name):
    return next(c for c in data["cases"] if c["case_id"] == name)


def defect(data, name, slot, severity=3, start=120, offset=0):
    case(data, name)["scores_" + slot]["V1"] = severity
    if severity == 3:
        data["overall_verdict"] = "FAIL"
    data["defects"].append(dict(
        case_id=name, slot=slot, dimension="V1", frame_offset=offset, severity=severity,
        region=dict(range_rows=[start, start + 10], beam_columns=[30, 52], description="机翼"),
        reference="稀疏", observation="连续灰块", verification="复核覆盖率", confidence="high"))


class BlindTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.prompt = self.root / "test-prompt.md"
        self.prompt.write_text("Synthetic review fixture.", encoding="utf-8")
        self.enterContext(patch.object(blind, "PROMPT", self.prompt))
        self.runs = [self.root / "B1", self.root / "V14_candidate"]
        self.out = self.root / "review"
        self.public = self.out / "blind_pack"
        self.private = self.out / "private"
        self.truth = self.enterContext(patch.object(blind.ref, "_truth",
                                                    side_effect=lambda t, i: pixels("R", t, i)))

    def test_missing_local_prompt_fails_before_creating_output(self):
        self.prompt.unlink()
        with self.assertRaisesRegex(ValueError, "local review prompt"):
            blind.pack(*self.runs, self.out, "dev")
        self.assertFalse(self.out.exists())

    def inputs(self, tag, length):
        for role, run in zip(blind.ROLES, self.runs):
            path = run / "receivers/r123/dual" / tag
            path.mkdir(parents=True, exist_ok=True)
            ids = blind.ref.IDS[tag][:length]
            np.save(path / "view.npy", np.stack([pixels(role, tag, i) for i in ids]))
            folder = run / "dual" / tag
            folder.mkdir(parents=True, exist_ok=True)
            np.savez(folder / "pose.npz", ids=ids)

    def build(self, mode="dev"):
        if mode == "formal":
            self.inputs("play2", 140)
            self.inputs("play5", 25)
        else:
            self.inputs("play2", 10)
        with contextlib.redirect_stdout(io.StringIO()):
            blind.main(["--mode", mode, "--baseline", str(self.runs[0]), "--candidate",
                        str(self.runs[1]), "--out-dir", str(self.out), "--seed", "42",
                        "--case-count", "12" if mode == "formal" else "5"])
        self.mapping = json.loads((self.private / "mapping.json").read_text())
        self.controls = {r["control_type"]: k for k, r in self.mapping.items() if r["control_type"]}
        self.swap = self.controls["swapped"]
        self.source = self.mapping[self.swap]["source_case"]
        self.ordinary = next(k for k, r in self.mapping.items() if not r["control_type"]
                             and k != self.source)
        return receipt(self.mapping)

    def reveal(self, *reviews):
        paths = []
        for i, data in enumerate(reviews):
            path = self.root / f"reviewer{i}.json"
            path.write_text(json.dumps(data))
            paths.append(str(path))
        with contextlib.redirect_stdout(io.StringIO()):
            blind.main(["--reveal", str(self.out), "--reviewers", *paths])
        return json.loads((self.out / "revealed.json").read_text())

    def test_dev_rejects_forbidden_frames_before_io(self):
        for tag, ids in [("play2", [105]), ("play5", [4]), ("play8", [1309]),
                         ("unknown", [0]), ("play2", [716])]:
            with self.subTest(tag=tag, ids=ids), self.assertRaises(ValueError):
                blind.read_case({}, "dev", tag, ids)
        self.truth.assert_not_called()

    def test_window_checked_in_full_before_io(self):
        for mode, ids in [("dev", [101, 102, 103, 104, 105]),
                          ("formal", [136, 137, 138, 139, 140]),
                          ("formal", [110, 111, 113, 114, 115])]:
            with self.subTest(ids=ids), self.assertRaises(ValueError):
                blind.read_case({}, mode, "play2", ids)
        self.truth.assert_not_called()

    def test_dev_mixed_prefix_indexes_only_fit_and_never_opens_play5(self):
        self.inputs("play2", 145)
        accesses = []

        class Proxy:
            def __getitem__(self, index):
                accesses.append(index)
                return pixels("baseline", "play2", index)

            def __len__(self):
                return 145

        for run in self.runs:
            poison = run / "receivers/r123/dual/play5"
            poison.mkdir()
            (poison / "view.npy").write_bytes(b"must not open")
        original = blind.load_views

        def load(run, mode):
            views = original(run, mode)
            self.assertEqual(set(views), {"play2"})
            if run == self.runs[0]:
                views["play2"] = Proxy()
            return views

        with patch.object(blind, "load_views", side_effect=load):
            blind.pack(*self.runs, self.out, "dev", case_count=8)
        self.assertTrue(accesses)
        self.assertEqual([c.args for c in self.truth.call_args_list], [("play2", i) for i in accesses])
        self.assertTrue(all(i < 105 or 140 <= i < 145 for i in accesses))

    def test_path_lock_and_redirection(self):
        for name in ("Play 8", "hit_server_play8", "play_08-1309", "play9", "../other"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                blind.load_views(self.root / name, "dev")
        self.inputs("play2", 6)
        alias = self.root / "alias"
        alias.symlink_to(self.runs[0])
        with self.assertRaises(ValueError):
            blind.load_views(alias, "dev")
        (self.runs[0] / "summary.json").write_text('{"alignment":{"play8":{}}}')
        with self.assertRaises(ValueError):
            blind.load_views(self.runs[0], "dev")
        self.truth.assert_not_called()

    def test_rejects_invalid_input_or_copied_truth(self):
        self.inputs("play2", 10)
        path = self.runs[0] / "receivers/r123/dual/play2/view.npy"
        np.save(path, np.zeros((10, 352, 256), np.float32))
        with self.assertRaisesRegex(ValueError, "uint8"):
            blind.pack(*self.runs, self.out, "dev", case_count=3)
        np.save(path, np.stack([pixels("R", "play2", i) for i in range(10)]))
        with self.assertRaisesRegex(ValueError, "Copied truth"):
            blind.pack(*self.runs, self.out, "dev", case_count=3)
        self.assertFalse(self.public.exists())

    def test_missing_or_reordered_ids_and_csv_fallback(self):
        self.inputs("play2", 6)
        run = self.runs[0]
        pose = run / "dual/play2/pose.npz"
        np.savez(pose, ids=range(105, 111))
        with self.assertRaisesRegex(ValueError, "Unpaired"):
            blind.pack(*self.runs, self.out, "dev", case_count=3)
        pose.unlink()
        with self.assertRaisesRegex(ValueError, "Missing frame IDs"):
            blind.pack(*self.runs, self.out, "dev", case_count=3)
        self.truth.assert_not_called()
        table = run / "receivers/r123/dual/play2/frames.csv"
        table.write_text("tag,id,group,mode\n" + "".join(
            f"play2,{i},fit,{m}\n" for i in range(6) for m in "AB"))
        blind.pack(*self.runs, self.out, "dev", case_count=3)

    def test_native_recording_decoder_with_synthetic_gain_prefix(self):
        self.inputs("play2", 6)
        folder = self.root / "真实数据/hit_server_play2/sonar"
        folder.mkdir(parents=True)
        for i in range(6):
            raw = np.zeros((352, 260), np.uint8)
            raw[:, 0] = 1
            raw[:, 4:] = pixels("R", "play2", i)
            Image.fromarray(raw).save(folder / f"pair_{i:06d}.png")
        with patch.object(blind.ref, "MAIN", self.root), patch.object(blind.ref, "_truth", NATIVE_TRUTH):
            blind.pack(*self.runs, self.out, "dev", case_count=3)
        mode, mapping = blind.verify_pack(self.out)
        self.assertEqual(mode, "dev")
        with Image.open(self.public / "C01.png") as image:
            np.testing.assert_array_equal(np.asarray(image)[24:376, 4:260],
                                          pixels("R", "play2", mapping["C01"]["raw_id"])[::-1])

    def test_formal_fixed_count_and_insufficient_sequences(self):
        for count, length in [(10, 140), (12, 114)]:
            with self.assertRaises(ValueError):
                blind.sample_cases("formal", {"play2": length, "play5": 30}, count, 42)

    def test_formal_anonymity_hashes_pixels_and_sequences(self):
        self.build("formal")
        names = {f"C{i:02d}.png" for i in range(1, 15)} | {"prompt.md"}
        self.assertEqual({p.name for p in self.public.iterdir()}, names)
        self.assertEqual((self.public / "prompt.md").read_bytes(), blind.PROMPT.read_bytes())
        self.assertEqual({p.name for p in self.private.iterdir()},
                         {"hashes.json", "mapping.json", "sampling.json"})
        self.assertEqual(json.loads((self.private / "hashes.json").read_text()),
                         {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                          for p in self.public.iterdir()})
        self.assertEqual(len(self.mapping), 14)
        self.assertEqual(set(self.controls), {"swapped", "identical"})
        self.assertEqual(self.mapping[self.source]["raw_ids"], self.mapping[self.swap]["raw_ids"])
        for slot, reverse in (("A", "B"), ("B", "A")):
            self.assertEqual(self.mapping[self.swap]["slot_" + slot],
                             self.mapping[self.source]["slot_" + reverse])
        groups = {"test": [], "transfer": []}
        for name, row in self.mapping.items():
            tag, ids = row["tag"], row["raw_ids"]
            self.assertEqual(ids, list(range(ids[0], ids[0] + len(ids))))
            self.assertTrue(all(blind.ref.frame_group(tag, i) == row["split"] for i in ids))
            if not row["control_type"]:
                groups[row["split"]].append(ids)
            self.assertEqual(row["slot_A"] == row["slot_B"], row["control_type"] == "identical")
            with Image.open(self.public / f"{name}.png") as image:
                self.assertEqual(image.info, {})
                self.assertEqual(image.mode, "L")
                actual = np.array(image)
            for j, i in enumerate(ids):
                y = 24 + 540 * j
                for col, role in enumerate(("R", row["slot_A"], row["slot_B"])):
                    x = 4 + 264 * col
                    expected = pixels(role, tag, i)[::-1]
                    np.testing.assert_array_equal(actual[y:y+352, x:x+256], expected)
                    zoom = expected[132:220, 64:192].repeat(2, 0).repeat(2, 1)
                    np.testing.assert_array_equal(actual[y+356:y+532, x:x+256], zoom)
        for blocks in groups.values():
            self.assertEqual(sorted(map(len, blocks)), [1, 1, 1, 1, 5, 5])
            self.assertEqual(len({i for ids in blocks for i in ids}), 14)
        with self.assertRaises(ValueError):
            blind.pack(*self.runs, self.out, "formal")

    def test_dev_reveal_and_no_baseline_veto(self):
        data = self.build()
        row = self.mapping[self.ordinary]
        slot = "A" if row["slot_A"] == "baseline" else "B"
        defect(data, self.ordinary, slot)
        result = self.reveal(data)
        self.assertEqual(result["verdict"], "PASS")
        self.assertEqual(result["reviewers"][0]["findings"][0]["role"], "baseline")
        self.assertEqual(len(result["reviewers"][0]["preferences"]), 5)

    def test_identical_preference_and_severity(self):
        data = self.build()
        name = self.controls["identical"]
        case(data, name)["preference"] = "A"
        self.assertEqual(self.reveal(data)["verdict"], "INCONCLUSIVE")
        case(data, name)["preference"] = "TIE"
        defect(data, name, "A", 2)
        self.assertEqual(self.reveal(data)["verdict"], "INCONCLUSIVE")
        defect(data, name, "B", 2)
        self.assertEqual(self.reveal(data)["verdict"], "PASS")

    def test_swapped_preference_and_defect_location(self):
        data = self.build()
        self.assertEqual(self.reveal(data)["verdict"], "PASS")
        a, b = case(data, self.source), case(data, self.swap)
        b["preference"] = a["preference"]
        self.assertEqual(self.reveal(data)["verdict"], "INCONCLUSIVE")
        b["preference"] = "B" if a["preference"] == "A" else "A"
        defect(data, self.source, "A", 2)
        defect(data, self.swap, "B", 2, start=250)
        self.assertEqual(self.reveal(data)["verdict"], "INCONCLUSIVE")
        data["defects"][1]["region"]["range_rows"] = [118, 129]
        self.assertEqual(self.reveal(data)["verdict"], "PASS")

    def test_opposite_observations_at_same_location_fail_both_controls(self):
        data = self.build()
        same = self.controls["identical"]
        for first, second in ((same, same), (self.source, self.swap)):
            with self.subTest(first=first):
                review = copy.deepcopy(data)
                defect(review, first, "A", 2)
                defect(review, second, "B", 2)
                review["defects"][1]["observation"] = "过于碎片化"
                self.assertEqual(self.reveal(review)["verdict"], "INCONCLUSIVE")

    def test_formal_consensus_disagreement_and_invalid_controls(self):
        a = self.build("formal")
        b = copy.deepcopy(a)
        self.assertEqual(self.reveal(a)["verdict"], "INCONCLUSIVE")
        self.assertEqual(self.reveal(a, b)["verdict"], "INCONCLUSIVE")
        b["summary"] = "独立检查已完成"
        self.assertEqual(self.reveal(a, b)["verdict"], "PASS")
        name = next(k for k, v in self.mapping.items() if len(v["raw_ids"]) == 5
                    and not v["control_type"] and k != self.source)
        slot = "A" if self.mapping[name]["slot_A"] == "candidate" else "B"
        defect(a, name, slot, offset=2)
        self.assertEqual(self.reveal(a, b)["verdict"], "INCONCLUSIVE")
        defect(b, name, slot, start=220, offset=2)
        self.assertEqual(self.reveal(a, b)["verdict"], "INCONCLUSIVE")
        b["defects"][0]["region"]["range_rows"] = [117, 128]
        b["defects"][0]["observation"] = "过于碎片化"
        self.assertEqual(self.reveal(a, b)["verdict"], "INCONCLUSIVE")
        b["defects"][0]["observation"] = "连续灰块。"
        self.assertEqual(self.reveal(a, b)["verdict"], "FAIL")
        case(b, self.controls["identical"])["preference"] = "B"
        self.assertEqual(self.reveal(a, b)["verdict"], "INCONCLUSIVE")

    def test_no_pass_on_incomplete_or_malformed_evidence(self):
        data = self.build()
        for edit in (lambda d: d["cases"].pop(),
                     lambda d: d.update(missing_or_unusable=["C01"]),
                     lambda d: case(d, self.ordinary).update(preference="UNABLE"),
                     lambda d: d["cases"][0]["scores_A"].update(V4=3),
                     lambda d: defect(d, self.ordinary, "A", start=350)):
            broken = copy.deepcopy(data)
            edit(broken)
            self.assertEqual(self.reveal(broken)["verdict"], "INCONCLUSIVE")

    def test_detects_changed_mapping_and_public_content(self):
        data = self.build()
        for path in (self.public / "prompt.md", self.public / "C01.png",
                     self.private / "mapping.json", self.private / "hashes.json"):
            original = path.read_bytes()
            path.write_bytes(b"{}")
            self.assertEqual(self.reveal(data)["verdict"], "INCONCLUSIVE")
            path.write_bytes(original)
        (self.public / "B1.txt").write_text("leak")
        self.assertEqual(self.reveal(data)["verdict"], "INCONCLUSIVE")


if __name__ == "__main__":
    unittest.main()
