"""Offline, synthetic PNGs only. No editor or real experiment folder required."""

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import lookdev_sheet as qa


class SheetTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.run_dir = Path(temp.name)
        self.out = self.run_dir / "sheets"
        for i, level in enumerate(qa.LEVELS):
            for phase, offset in (("before", 0), ("after", 80)):
                root = self.run_dir / phase / level
                root.mkdir(parents=True)
                for j, name in enumerate(qa.CAMERAS):
                    Image.new("RGB", (32, 18), (i * 10 + offset, j * 15, 1)).save(
                        root / f"{name}.png"
                    )

    def file(self, name, stage="before"):
        return self.run_dir / stage / qa.LEVELS[0] / name

    def test_relative_luminance_and_clipping(self):
        bands = np.array([[[0, 0, 0]], [[128, 128, 128]], [[255, 255, 255]]], np.uint8)
        result = qa.measure(Image.fromarray(bands), "test")
        self.assertAlmostEqual(result["middle"]["mean_y"], 0.21586, places=5)
        self.assertEqual(result["top"]["black_pct"], 100.0)
        self.assertEqual(result["bottom"]["white_pct"], 100.0)
        self.assertAlmostEqual(result["full"]["white_pct"], 100 / 3)
        self.assertEqual(qa.stats(np.array([[[255, 0, 0]]]))["any_255_pct"], 100.0)
        self.assertEqual(qa.stats(np.array([[[255, 0, 0]]]))["white_pct"], 0)

    def test_before_only_and_changed_baseline(self):
        self.file("C01.png", "after").unlink()
        before = qa.build(self.run_dir, True)
        self.assertEqual(len(before["images"]), 32)
        self.assertEqual(len(before["level_mae_96x54_rgb8"]["before/C01"]), 6)
        self.assertEqual(
            len(before["view_mae_96x54_rgb8"]["before/" + qa.LEVELS[0]]), 28
        )
        self.assertEqual(before["integrity"], "PASS")
        self.assertFalse((self.out / "key.json").exists())
        self.file("C01.png").write_bytes(self.file("C02.png").read_bytes())
        self.assertEqual(qa.build(self.run_dir, True)["integrity"], "FAIL")
        self.assertEqual(json.loads((self.out / "before.json").read_text()), before)
        report = qa.build(self.run_dir)
        self.assertTrue(
            any("Frozen capture changed" in msg for msg in report["errors"])
        )
        self.assertFalse((self.out / "blind").exists())

    def test_missing_corrupt_mismatched_identical(self):
        self.file("C01.png").unlink()
        self.file("C02.png").write_bytes(b"bad")
        Image.new("RGB", (64, 36)).save(self.file("C03.png"))
        self.file("C04.png").write_bytes(self.file("C05.png").read_bytes())
        self.file("C06.png").write_bytes(self.file("C06.png").read_bytes() + b"extra")
        self.file("C07_BaseColor.png").write_bytes(self.file("C07.png").read_bytes())
        report = qa.build(self.run_dir)
        self.assertEqual(len(report["errors"]), 3)
        self.assertEqual(report["integrity"], "FAIL")
        for hint in ("identical views", "trailing data", "Unpaired diagnostic"):
            self.assertTrue(any(hint in m for m in report["warnings"]))
        self.assertEqual(
            report["view_mae_96x54_rgb8"]["before/" + qa.LEVELS[0]]["C04/C05"], 0
        )
        self.assertFalse((self.out / "key.json").exists())

    def test_render_blind_and_engineering_sets(self):
        if not qa.FONT.is_file():
            self.skipTest("Noto CJK required for rendering")
        for stage in qa.STAGES:
            self.file("C03_BaseColor.png", stage).write_bytes(
                self.file("C03.png", stage).read_bytes()
            )
        qa.build(self.run_dir, True)
        with patch.object(qa.secrets, "choice", return_value=-1):
            report = qa.build(self.run_dir)
        self.assertFalse(report["errors"])
        self.assertEqual(len(report["images"]), 66)
        self.assertEqual(len(report["pair_mae_rgb8"]), 33)
        self.assertAlmostEqual(report["pair_mae_rgb8"][qa.LEVELS[0] + "/C01"], 80 / 3)
        key = json.loads((self.out / "key.json").read_text())
        self.assertEqual(key[qa.LEVELS[0] + "/C03"], ["after", "before"])
        for role, red in (("blind", 80), ("engineering", 0)):
            files = list((self.out / role).iterdir())
            self.assertEqual(len(files), 9)
            self.assertTrue(all(p.suffix == ".png" for p in files))
            for kind in ("Lit", "Diagnostics"):
                with Image.open(
                    self.out / role / f"{qa.LEVELS[0]}_{kind}_01.png"
                ) as page:
                    self.assertEqual(page.getpixel((500, 400))[0], red)
                    self.assertEqual(page.getpixel((1600, 400))[0], 80 - red)
        with self.assertRaises(FileExistsError):
            qa.build(self.run_dir)
