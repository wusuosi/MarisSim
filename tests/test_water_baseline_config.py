import importlib.util
from pathlib import Path
import unittest

P = Path(__file__).resolve().parents[1] / 'python/tools/capture_water_baseline.py'
s = importlib.util.spec_from_file_location('capture_water_baseline', P)
m = importlib.util.module_from_spec(s)
s.loader.exec_module(m)

class BaselineConfigTests(unittest.TestCase):
    def test_cases_hold_pose_and_light_constant(self):
        cases = m.build_cases(['PoolClear', 'TurbidEstuary'], [False, True], [-4.2, 0, -2.5, 0, 0, 0])
        self.assertEqual(len(cases), 4)
        self.assertEqual({tuple(c['pose']) for c in cases}, {(-4.2, 0, -2.5, 0, 0, 0)})
        self.assertEqual({(c['clarity'], c['lights_on']) for c in cases}, {('PoolClear', False), ('PoolClear', True), ('TurbidEstuary', False), ('TurbidEstuary', True)})
    def test_rejects_unknown_and_invalid_pose(self):
        with self.assertRaises(ValueError):
            m.build_cases(['typo'], [False], [0]*6)
        with self.assertRaises(ValueError):
            m.build_cases(['PoolClear'], [False], [0]*5)

if __name__ == '__main__':
    unittest.main()
