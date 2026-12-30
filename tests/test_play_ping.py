"""Play recordings store row metadata in the image, unlike the 377x512 recording."""

import sys
import unittest
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "python"))
from marissim.sonar import recording


class PlayPingTest(unittest.TestCase):
    def test_decode_keeps_centres_and_edges(self):
        x = np.zeros((2, 352, 260), np.uint8)
        x[..., :4] = [1, 2, 3, 0]
        x[..., 4:] = np.arange(256, dtype=np.uint8)
        x[:, 0, 4] = 77
        x[0, -1, -1] = 3
        beams, gain = recording.decode_play(x[:, ::-1])
        self.assertEqual(beams.shape, (2, 352, 256))
        self.assertEqual(gain.shape, (2, 352))
        np.testing.assert_array_equal(gain, 0x030201)
        self.assertEqual(beams[0, 0, -1], 3)
        self.assertEqual(beams[1, 0, -1], 255)
        self.assertEqual(beams[1, -1, 0], 77)
        np.testing.assert_array_equal(beams[1, :, 127:129], x[1, ::-1, 131:133])

    def test_rejects_other_layouts(self):
        for data in (
            np.ones((352, 256), np.uint8),
            np.ones((377, 512), np.uint8),
            np.ones((352, 260), np.uint16),
            np.zeros((352, 260), np.uint8),
            np.full((352, 260), 255, np.uint8),
        ):
            with self.assertRaises(ValueError):
                recording.decode_play(data)

    @unittest.skipUnless(
        (recording.DATA / "hit_server_play2").is_dir(), "local captures"
    )
    def test_real_grid_and_sample_values(self):
        for name in ("play2", "play5", "play8"):
            stream = recording.load(name)
            self.assertFalse(stream.grid_is_measured)
            self.assertEqual(stream.grid["num_beams"], 256)
            self.assertTrue(any("camera-anchored" in note for note in stream.notes))
            if name in ("play2", "play5"):
                self.assertAlmostEqual(stream.grid["range_max_m"], 1.02)
                self.assertAlmostEqual(stream.grid["azimuth_max_deg"], 29.3)
                self.assertEqual(stream.grid["elevation_fov_deg"], 20.0)
                self.assertFalse(
                    any("nominal assumptions" in note for note in stream.notes)
                )
            samples = stream.load_many([0, len(stream) - 1])
            self.assertEqual(samples.shape, (2, 352, 256))
            for i, j in enumerate((0, -1)):
                with Image.open(stream.sonar_paths[j]) as im:
                    data = np.asarray(im)
                np.testing.assert_array_equal(samples[i], data[:, 4:].astype("f") / 255)
                self.assertTrue(np.all(data[:, 3] == 0))

    @unittest.skipUnless((recording.DATA / "plane220261111").is_dir(), "local captures")
    def test_plane_stream_has_no_prefix(self):
        stream = recording.load("plane")
        self.assertTrue(stream.grid_is_measured)
        self.assertEqual(stream.load(0).shape, (377, 512))


if __name__ == "__main__":
    unittest.main()
