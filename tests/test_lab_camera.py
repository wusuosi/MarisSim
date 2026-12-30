"""Exercise the native lab stage without a UE instance or any real recordings."""
import ctypes
from pathlib import Path
import subprocess
import tempfile
import unittest

import numpy as np

ROOT = Path(__file__).resolve().parents[1]


class LabTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)
        library = Path(cls.temp.name) / "lab.so"
        headers = ROOT / "unreal/Plugins/MarisWater/Source/MarisWater/Public/Water"
        subprocess.run(["g++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-shared", "-fPIC", "-fopenmp", "-I", headers, ROOT / "tests/lab_camera.cpp",
                        "-o", library], check=True)
        cls.native = ctypes.CDLL(str(library)).process_rgb
        cls.native.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_void_p]
        cls.native.restype = ctypes.c_double

    def setUp(self):
        self.rgb = np.random.default_rng(17).integers(0, 256, (95, 167, 3), dtype=np.uint8)
        self.pose = np.array([0, 0, -.74, 1, 0, 0, 0, 1, 0, 0, 0, 1, 121, 120, 83, 47, 0], "f")

    def render(self):
        buf = self.rgb.copy()
        self.native(buf.ctypes.data, buf.shape[1], buf.shape[0], self.pose.ctypes.data)
        return buf

    def test_outside_is_exact(self):
        for origin in ((0, 0, 0), (0, 0, 1), (3, 0, -.8), (0, -1.5, -.8), (0, 0, -1.34)):
            self.pose[:3] = origin
            np.testing.assert_array_equal(self.render(), self.rgb)

    def test_repeat_and_motion(self):
        first = self.render()
        self.assertFalse(np.array_equal(first, self.rgb))
        self.pose[-1] = 2
        self.assertFalse(np.array_equal(first, self.render()))
        self.pose[-1] = 0
        np.testing.assert_array_equal(first, self.render())

    def test_distance_and_light(self):
        self.rgb.fill(127)
        far = self.render().mean((0, 1))
        self.pose[0] = 2.4
        close = self.render().mean((0, 1))
        self.assertGreater(close[1], far[1])
        self.assertGreater(far[1], far[0])
        self.assertGreater(close[0]/close[1], far[0]/far[1])

    def test_surface_and_tight_views(self):
        for z in (-.001, -.5, -1.339):
            self.pose[2] = z
            self.pose[3:12] = (0, 0, 1, 0, 1, 0, -1, 0, 0)
            self.pose[12:14] = 25
            self.assertLess(self.render().mean(), 120)
