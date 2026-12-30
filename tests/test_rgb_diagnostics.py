import importlib.util
from pathlib import Path
import unittest
import numpy as np

PATH = Path(__file__).resolve().parents[1] / 'python/tools/rgb_diagnostics.py'
spec = importlib.util.spec_from_file_location('rgb_diagnostics', PATH)
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)

class DiagnosticsTests(unittest.TestCase):
    def test_constant_color_and_clipping(self):
        image = np.full((4, 4, 3), [255, 128, 0], dtype=np.uint8)
        metrics = mod.image_metrics(image)
        np.testing.assert_allclose(metrics['mean_rgb'], [255, 128, 0])
        self.assertAlmostEqual(metrics['clipped_high_fraction'], 1.0)
        self.assertAlmostEqual(metrics['clipped_low_fraction'], 1.0)
        self.assertAlmostEqual(metrics['luma_p95_p05_contrast'], 0.0)

    def test_grayscale_contrast_and_invalid_input(self):
        image = np.zeros((2, 2, 3), dtype=np.uint8)
        image[:, 1] = 255
        self.assertGreater(mod.image_metrics(image)['luma_p95_p05_contrast'], 0.99)
        with self.assertRaises(ValueError):
            mod.image_metrics(np.zeros((4, 4), dtype=np.uint8))

if __name__ == '__main__':
    unittest.main()
