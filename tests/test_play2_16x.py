"""CPU checks for the Play 2 development preset."""

import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from marissim.sonar.paths import CORE

sys.path.insert(0, str(CORE / "bindings/python"))
from sim2real.tu160_sim2real.replay import subdelay as replay


class Play2Tests(unittest.TestCase):
    def test_native_receiver(self):
        original, _ = replay.profiles.load()
        data, fixture, packets = replay.settings()
        cfg, adv = replay.base.sensor(data)
        ref, front = replay.base.sensor(original)
        self.assertEqual(cfg, ref)
        self.assertAlmostEqual(cfg.receiver.noise_rms, 0.001407)
        self.assertEqual(adv.delay_step_s * 16, front.delay_step_s)
        self.assertEqual(adv.kaiser_beta, front.kaiser_beta)
        self.assertEqual(len(packets), 9)
        self.assertEqual(adv.volume_samples_per_packet, 871137)
        self.assertEqual(fixture["end_rms_m"], 0.00015)
        self.assertEqual(original, replay.profiles.load()[0])

    def test_clip_history(self):
        ids, selected = replay.timeline([572, 52, 34])
        self.assertEqual(ids, (*range(53), *range(560, 573)))
        self.assertEqual(selected, {34, 52, 572})
        self.assertEqual(len(replay.timeline(None)[0]), 541)

    def test_fit_only(self):
        for frames in ([], [105], [-1], [52, 716]):
            with self.assertRaises(ValueError):
                replay.timeline(frames)
