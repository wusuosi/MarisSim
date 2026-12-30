"""CPU contracts for finite-recording sediment coverage and frozen split history."""
import sys
import unittest
from pathlib import Path
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT/'python')]
from marissim.sonar.paths import CORE
sys.path.insert(0, str(CORE/'bindings/python'))
from sim2real.tu160_sim2real.replay import subdelay as replay
from sim2real.tu160_sim2real.tracks import trajectory
from sim2real.tu160_sim2real.tracks import domain


class DomainTests(unittest.TestCase):
    def test_budget_and_density(self):
        old, params, before = replay.settings()
        new, newparams, packets = replay.settings('extended')
        self.assertEqual(params, newparams)
        self.assertEqual(len(packets), 24)
        self.assertEqual(packets[16:], before[1:])
        self.assertEqual(sum(q['number_m3'] for q in packets[:16]), before[0]['number_m3'])
        self.assertEqual({replay.profiles.samples(q) for q in packets}, {871137})
        self.assertLess(len(packets), 4096)
        fast = before[0]
        for q in packets[:16]:
            self.assertAlmostEqual(q['support_m']**3/fast['support_m']**3, 16)
            for k in fast.keys()-{'support_m', 'number_m3'}:
                self.assertEqual(q[k], fast[k])
            self.assertAlmostEqual(np.sqrt(q['support_m']**3*q['number_m3']/871137),
                                   np.sqrt(fast['support_m']**3*fast['number_m3']/871137))
        a, aa = replay.base.sensor(old)
        b, bb = replay.base.sensor(new)
        self.assertEqual(a, b)
        self.assertEqual(bytes(aa), bytes(bb))
        self.assertEqual(replay.settings(), replay.settings('legacy'))
        with self.assertRaises(ValueError):
            replay.settings('typo')

    def test_snapshot_and_keys(self):
        legacy = replay.medium_snapshot(36)
        new = replay.medium_snapshot(36, domain='extended')
        self.assertEqual(len(set(replay.packet_keys('extended'))), 24)
        self.assertEqual(new.cells[16:], legacy.cells[1:])
        self.assertEqual(replay.packet_keys('extended'), [1, *range(10,25), *range(2,10)])
        moving = replay.medium_snapshot(37, domain='extended')
        self.assertAlmostEqual(moving.cells[0].xyz_m[2]-new.cells[0].xyz_m[2], -.032)
        self.assertAlmostEqual(sum(c.sediment_mg_l for c in new.cells[:16]), legacy.cells[0].sediment_mg_l)
        self.assertEqual(len(new.to_c().cells.contents.xyz_m), 3)

    def test_history(self):
        self.assertEqual(replay.timeline([572,52,34]), trajectory.timeline([572,52,34]))
        for split, expected in [('fit',541),('test',175),('transfer',2098)]:
            ids, wanted = trajectory.timeline(None, split)
            self.assertEqual(len(ids), expected)
            reset = trajectory.resets(ids)
            for j, raw in enumerate(ids):
                self.assertEqual(reset[j], j == 0 or ids[j-1]+1 != raw)
            endpoint = ids[-1]
            prefix, _ = trajectory.timeline([endpoint], split)
            start = endpoint
            while start-1 in wanted:
                start -= 1
            self.assertEqual(prefix, tuple(range(start, endpoint+1)))
        for frames, split in [([105],'fit'),([34],'test'),([3],'transfer'),([True],'fit'),([1.0],'fit'),([], 'fit')]:
            with self.assertRaises(ValueError):
                trajectory.timeline(frames, split)
        with self.assertRaises(ValueError):
            trajectory.track('play8')

    def test_full_domain_cpu(self):
        for split, count in [('fit',541),('test',175),('transfer',2098)]:
            report = domain.coverage(split)
            self.assertEqual(report['expected'], count)
            self.assertEqual(report['valid'], count)
            self.assertEqual(report['missing'], 0)
            self.assertGreater(report['min_margin_m'], 0)
        self.assertGreater(domain.coverage('transfer', 'legacy')['missing'], 0)

    def test_frozen_test_and_transfer(self):
        for split in ('test', 'transfer'):
            desc, ids, poses, times = trajectory.track(split)
            path = trajectory.sources(split)[1]
            with np.load(path, allow_pickle=False) as z:
                np.testing.assert_array_equal(ids, z['raw_id'][z['test']])
                np.testing.assert_array_equal(times, z['sonar_s'][z['test']])
                np.testing.assert_array_equal(poses, np.asarray(desc['T_pool_from_body']) @ z['T_body_from_sensor'][z['test']])

    def test_fit_track_parity(self):
        ids, _ = trajectory.timeline([34,52,572])
        original = replay.fixture.trajectory(replay.fixture.assert_fit_only_frames('play2', ids))
        desc, actual_ids, poses, times = trajectory.track('fit', [34,52,572])
        self.assertEqual(actual_ids, ids)
        self.assertEqual(desc, original[0])
        np.testing.assert_array_equal(poses, original[1])
        np.testing.assert_array_equal(times, original[2])


if __name__ == '__main__':
    unittest.main()
