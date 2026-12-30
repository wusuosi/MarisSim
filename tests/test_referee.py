"""Native polar fixtures, adversarial controls and real offline model inference."""
import contextlib
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import numpy as np
from PIL import Image
from scipy import ndimage
import torch

from scripts import score_referee as cli
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "python"))
from marissim.eval import referee as ref


def glints():
    """Each lit 4x4 cell has four glints and twelve background pixels."""
    x = np.full(ref.SHAPE, 20, np.uint8)
    for row, col in [(100, 64), (196, 96), (272, 160)]:
        x[row:row+40:2, col:col+64:2] = 220
    x[208:213, 110:115] = 248
    return x


def block_fill(x):
    cells = x.reshape(88, 4, 64, 4).mean((1, 3))
    return np.rint(cells).astype(np.uint8).repeat(4, 0).repeat(4, 1)


class MetricTests(unittest.TestCase):
    def test_physics_truth_only_anchors_and_centimeters(self):
        real = np.full((5, *ref.SHAPE), 40, np.uint8)
        real[1:4, 148:153, 123:134] = 100
        real[4] = 20
        real[4, 148:153, 123:134] = 240
        real[4, [138, 162]] = 5
        peaks = [ref._peak(a) for a in real]
        self.assertEqual(peaks[4][:2], (150, 128))
        sim = real.copy()
        sim[4, 162] = 20
        sim[4, 168] = 10
        sim[4, 170:200, 124:133] = 128
        sim[0, ::2] = 60
        sim[0, 240:250, 140:150] = 255  # cannot change which frame is quiet
        m = ref.physics(real, sim, peaks)
        np.testing.assert_allclose(m["dark_band_offsets_cm"]["real"], np.array([-12, 12])*100*ref.DR_M)
        self.assertAlmostEqual(m["dark_band_offsets_cm"]["error"], 300*ref.DR_M)
        self.assertAlmostEqual(m["dark_band_symmetry_cm"]["error"], 600*ref.DR_M)
        self.assertAlmostEqual(m["strong_bg_drop_ratio"]["real"], 1-(20-30/352)/40)
        self.assertAlmostEqual(m["quiet_bg_flatness_var"]["real"], 0)
        for row in m.values():
            self.assertGreater(row["error"], 0)

    def test_acf_axes_slope_and_moments(self):
        x = np.random.default_rng(42).random(ref.SHAPE)
        target = ref._target(x, (180, 80, 1))
        noise = ref.texture(x, target)
        self.assertAlmostEqual(noise["psd_slope"], 0, delta=.1)
        for axis, name in enumerate(("range", "azimuth")):
            smooth = ref.texture(ndimage.gaussian_filter1d(x, 1.5, axis=axis), target)
            self.assertGreater(smooth[f"fwhm_{name}_bins"], 4.)
            self.assertLess(smooth["psd_slope"], -.5)
            for k in ("nakagami_target_m", "nakagami_background_m"):
                self.assertGreater(smooth[k], noise[k])
        self.assertEqual(ref._nakagami(np.array([0., 1.])), 1)
        self.assertEqual(ref._fwhm(np.array([1., .75, .25, .75])), 3)
        self.assertEqual(ref._fwhm(np.zeros(8)), 0)

    def test_gaps_topology_and_asymmetric_wings(self):
        x = np.zeros(ref.SHAPE)
        x[110, [20, 22, 25, 30, 39]] = .5
        m = ref.sparsity(x)
        np.testing.assert_allclose(m["bounded_gaps"], [.2]*4)
        self.assertEqual(m["mean_gap_beams"], 3.75)
        np.testing.assert_allclose(m["topology"], [1., .2, 1.])
        x[:] = 0
        x[90, 100:104] = [1., .5, .25, .1]
        x[80, 3] = 1  # clipped
        x[70, 90:92] = 1  # plateau
        x[120, [120, 126]] = 1  # competing peaks
        m = ref.sparsity(x)
        self.assertEqual(m["isolated_peaks"], 1)
        np.testing.assert_array_equal(m["wing_left"], np.zeros(8))
        np.testing.assert_allclose(m["wing_right"], [.5, .25, .1, 0, 0, 0, 0, 0])

    def test_gaps_include_non_power_of_two_but_exclude_open_edges(self):
        x = np.zeros(ref.SHAPE)
        x[11, [0, 4, 10]] = 1
        x[11, 9] = 20/255  # neither bright nor dark
        x[12, -1] = 1
        x[13, 0] = 1
        self.assertEqual(ref._mean_gap(x), 3.)
        x[11, 0] = 0
        self.assertEqual(ref._mean_gap(x), 0.)

    def test_band_threshold_and_tails(self):
        x = np.zeros(ref.SHAPE, np.uint8)
        x[:176] = 149
        x[176:260] = 150
        x[260:] = 151
        x[260] = 244
        metrics = ref.sparsity(x/255.)
        np.testing.assert_array_equal(metrics["hot_fraction"], [0, 1, 1])
        np.testing.assert_allclose(metrics["p99"], [149, 150, 244])
        np.testing.assert_allclose(metrics["p999"], [149, 150, 244])

    def test_five_row_window_cannot_follow_prediction(self):
        real = glints()
        peak = ref._peak(real)
        self.assertAlmostEqual(ref._profile_corr(real, real, peak), 1.)
        self.assertEqual(ref._profile_corr(real, np.full_like(real, 30), peak), 0.)
        self.assertLess(ref._profile_corr(real, np.roll(real, 14, axis=1), peak), .5)
        sim = real.copy()
        sim[peak[0]+3:] = 255
        self.assertAlmostEqual(ref._profile_corr(real, sim, peak), 1.)

    def test_sparse_vs_equal_occupancy_and_smear(self):
        real = glints()
        fill = block_fill(real)
        # The 4x4 occupancy gate cannot distinguish these foregrounds.
        def occupancy(x):
            return (x.astype(float)-20).reshape(88, 4, 64, 4).mean((1, 3)) >= 30
        np.testing.assert_array_equal(occupancy(real), occupancy(fill))
        peaks = [ref._peak(real)]
        _, t3 = ref.texture_and_sparsity(real[None], fill[None], peaks)
        for k in ("swd8", "swd16", "topology", "bounded_gaps", "hot_fraction", "p99", "p999"):
            self.assertGreater(t3[k]["error"], 0, k)
        _, repeated = ref.texture_and_sparsity(real[None], fill[None], peaks)
        self.assertEqual(t3, repeated)
        single = np.full_like(real, 10)
        single[130, 100] = 210
        smear = single.copy()
        smear[130, 101:109] = np.arange(180, 20, -20)
        _, t3 = ref.texture_and_sparsity(single[None], smear[None], [ref._peak(single)])
        self.assertEqual(t3["wing_left"]["error"], 0)
        self.assertGreater(t3["wing_right"]["error"], .25)

    def test_empty_or_unpaired_display_rejected_before_metrics(self):
        frames = np.zeros((2, *ref.SHAPE), np.uint8)
        for wrong in (frames[:1], frames[0], frames[:, :, :-1], frames.astype(float)):
            self.assertRaises(ValueError, ref.score_split, frames, wrong, "cpu")
        self.assertRaises(ValueError, ref.score_split, frames[:0], frames[:0], "cpu")


class ReplayTests(unittest.TestCase):
    def setUp(self):
        runs = cli.ROOT / "outputs/runs"
        runs.mkdir(parents=True, exist_ok=True)
        temp = tempfile.TemporaryDirectory(dir=runs)
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.main = self.root / "recording"
        self.enterContext(patch.object(ref, "MAIN", self.main))

    def png(self, tag, i, image, gain=1):
        folder = self.main / f"真实数据/hit_server_{tag}/sonar"
        folder.mkdir(parents=True, exist_ok=True)
        raw = np.zeros((352, 260), np.uint8)
        raw[:, 0] = gain
        raw[:, 4:] = image
        path = folder / f"pair_{i:06d}.png"
        Image.fromarray(raw).save(path)
        return path

    def replay(self, name="candidate", n2=2, n5=2, image=None):
        root = self.root / name
        for tag, n in zip(ref.TAGS, (n2, n5)):
            folder = root / "receivers/r123/dual" / tag
            folder.mkdir(parents=True)
            img = glints() if image is None else image
            np.save(folder / "view.npy", np.broadcast_to(img, (n, *ref.SHAPE)))
        return root

    def test_frozen_splits_and_prefix(self):
        def counts(n2, n5):
            groups = [ref.frame_group(t, i) for t, n in zip(ref.TAGS, (n2, n5)) for i in ref.IDS[t][:n]]
            return [groups.count(g) for g in ref.GROUPS]
        self.assertEqual(counts(716, 2098), [541, 175, 2098])
        self.assertEqual(counts(548, 635), [420, 128, 635])
        self.assertEqual(counts(106, 1), [105, 1, 1])
        self.assertEqual(ref.IDS["play5"][0], 4)

    def test_forbidden_tags_and_paths_before_io(self):
        with patch.object(ref, "read_play") as read, patch.object(ref.np, "load") as load:
            for tag, i in [("play8", 1309), ("play8", 2617), ("play2", True), ("play5", 3),
                           ("play5", 2102), ("play2", 716), ("play3", 4)]:
                self.assertRaises(ValueError, ref._truth, tag, i)
            for name in ("Play 8", "hit_server_play8", "play_08-1309"):
                self.assertRaises(ValueError, ref.load_replay, self.root / name)
            read.assert_not_called()
            load.assert_not_called()

    def test_redirected_or_mislabeled_data(self):
        root = self.replay()
        png = self.png("play2", 0, glints())
        png.with_name("pair_000001.png").symlink_to(png)
        self.assertRaisesRegex(ValueError, "redirected", ref._truth, "play2", 1)
        view = root/"receivers/r123/dual/play5/view.npy"
        view.unlink()
        view.symlink_to(root/"receivers/r123/dual/play2/view.npy")
        self.assertRaisesRegex(ValueError, "redirected", ref.load_replay, root)
        (root/"summary.json").write_text(json.dumps({"alignment": {"play8": {"frames": 1}}}))
        self.assertRaisesRegex(ValueError, "Play 8", ref.load_replay, root)

    def test_missing_truth_gain_and_exact_copy(self):
        root = self.replay(n2=1, n5=1)
        self.png("play2", 0, glints(), gain=0)
        self.assertRaisesRegex(ValueError, "gain", ref.score_replays, [root], "cpu")
        self.png("play2", 0, glints())
        self.assertRaises(FileNotFoundError, ref.score_replays, [root], "cpu")
        self.png("play5", 4, np.flipud(glints()))
        self.assertRaisesRegex(ValueError, "Copied", ref.score_replays, [root], "cpu")

    def test_no_resize_truncation_or_float_reinterpretation(self):
        root = self.replay()
        path = root/"receivers/r123/dual/play2/view.npy"
        for x in (np.zeros((1, 351, 256), np.uint8), np.zeros((1, *ref.SHAPE), float),
                  np.zeros((0, *ref.SHAPE), np.uint8), np.zeros(ref.SHAPE, np.uint8)):
            np.save(path, x)
            self.assertRaises(ValueError, ref.load_replay, root)
        np.save(path, glints()[None])
        (root/"summary.json").write_text(json.dumps({"alignment": {"play2": {"frames": 2}, "play5": {}}}))
        self.assertRaisesRegex(ValueError, "alignment", ref.load_replay, root)

    def test_pose_and_csv_must_match_view_order(self):
        root = self.replay()
        folder = root/"dual/play5"
        folder.mkdir(parents=True)
        np.savez(folder/"pose.npz", ids=[0, 1])
        self.assertRaisesRegex(ValueError, "pose IDs", ref.load_replay, root)
        np.savez(folder/"pose.npz", ids=[4, 5])
        table = root/"receivers/r123/dual/play5/frames.csv"
        header = "tag,id,group,mode\n"
        rows = "".join(f"play5,{i},transfer,{mode}\n" for i in (4, 5) for mode in "AB")
        for bad in (rows.replace("transfer", "fit"), rows.replace("play5", "play8"), rows[:23]):
            table.write_text(header + bad)
            self.assertRaises(ValueError, ref.load_replay, root)
        table.write_text(header + rows)
        self.assertEqual(ref.load_replay(root).lengths, {"play2": 2, "play5": 2})

    def test_guardrail_uses_r123_and_reports_signed_regressions(self):
        root = self.replay()
        def record(fp):
            return dict(n=2, matched=dict(fp=fp, fn=.2, count=.1), view=dict(iou=.7, far=.4, mm=2.))
        g = dict(status="FAIL", scores={k: record(.3) for k in ("fitB", "transferB")},
                 reference={k: record(.1) for k in ("fitB", "transferB")})
        (root/"v134_compare.json").write_text(json.dumps(g))
        self.assertEqual(ref.load_replay(root).legacy["status"], "FAIL")
        (root/"summary.json").write_text(json.dumps({"primary": "peak"}))
        self.assertEqual(ref.load_replay(root).legacy["status"], "MISSING")
        path = root/"receivers/r123/v134_compare.json"
        path.write_text(json.dumps(g))
        legacy = ref.load_replay(root).legacy
        self.assertEqual(legacy["splits"]["transfer"]["worse"], ["matched.fp"])
        self.assertEqual(legacy["splits"]["fit"]["view"]["far"], .4)
        g["scores"]["fitB"]["n"] = 1
        path.write_text(json.dumps(g))
        self.assertRaises(ValueError, ref.load_replay, root)

    def test_single_and_compare_from_png_common_prefix(self):
        close = self.replay("close", n2=1, n5=2)
        fill = self.replay("fill", n2=2, n5=1, image=block_fill(glints()))
        truth = glints()
        truth[0, 0] += 1
        for tag in ref.TAGS:
            for i in ref.IDS[tag][:2]:
                self.png(tag, i, truth)
        self.assertTrue(np.array_equal(ref._truth("play5", 4), truth))
        # A legacy FAIL cannot veto a good candidate. Ignore stale, perfect reports.
        (fill/"referee_v14.json").write_text('{"loss": 0}')
        (close/"v134_compare.json").write_text(json.dumps(dict(status="FAIL", scores={
            g+"B": dict(n=n, matched=dict(fp=.4, fn=.4, count=.2), view=dict(iou=.3, far=.3, mm=5))
            for g, n in (("fit", 1), ("transfer", 2))
        })))
        board = self.root/"results"
        with contextlib.redirect_stdout(io.StringIO()), patch.object(
            ref, "perception", return_value=dict(dists=dict(error=.2), dinov2_cosine_distance=dict(error=.2))
        ):
            cli.main([str(close)])
            cli.main(["--compare", str(fill), str(close), "--out-dir", str(board)])
        result = json.loads((close/"referee_v14.json").read_text())
        self.assertEqual(result["splits"]["transfer"]["raw_ids"], [4, 5])
        self.assertEqual(result["splits"]["test"]["n"], 0)
        self.assertIsNone(result["splits"]["test"]["loss"])
        self.assertEqual(result["loss"], result["splits"]["transfer"]["loss"])
        self.assertEqual(result["guardrail"]["status"], "FAIL")
        data = json.loads((board/"leaderboard_v14.json").read_text())
        a, b = data["leaderboard"]
        self.assertEqual(a["directory"], str(close))
        self.assertLess(a["loss"], b["loss"])
        self.assertEqual(a["scored"], {"play2": 1, "play5": 1})
        self.assertEqual(a["scored"], b["scored"])
        self.assertFalse(a["guardrail"]["same_prefix"])
        for group in ("fit", "transfer"):
            da, db = (run["splits"][group]["display_sha256"] for run in (a, b))
            self.assertEqual(da["real"], db["real"])
            self.assertNotEqual(da["sim"], db["sim"])
            m = b["splits"][group]["tier3"]["metrics"]
            self.assertEqual(len(m["hot_fraction"]["mae_by_axis"]), 3)
        md = (board/"leaderboard_v14.md").read_text()
        self.assertIn("FAIL*", md)
        self.assertIn("transfer 1", md)

    def test_test_and_transfer_equal_weights_fit_descriptive(self):
        root = self.replay(n2=106, n5=2)
        with patch.object(ref, "_truth", return_value=np.zeros(ref.SHAPE, np.uint8)), patch.object(
            ref, "score_split", side_effect=lambda a, b, d: dict(n=len(a), loss={105: .9, 1: .1, 2: .3}[len(a)])
        ):
            row, = ref.score_replays([root], "cpu")
        self.assertEqual(row["splits"]["test"]["raw_ids"], [105])
        self.assertEqual(row["ranked_splits"], ["test", "transfer"])
        self.assertAlmostEqual(row["loss"], .2)

    def test_cli_rejects_missing_input_and_external_writes(self):
        with contextlib.redirect_stderr(io.StringIO()):
            for args in ([], ["--compare", "only_one"], [str(self.root)], [str(cli.ROOT.parent)]):
                self.assertRaises(SystemExit, cli.main, args)
        self.assertFalse((self.root/"referee_v14.json").exists())

    def test_missing_or_corrupt_weights_fail_offline(self):
        with patch("torch.hub.download_url_to_file", side_effect=AssertionError) as download:
            path = self.root/"weights.pt"
            self.assertRaises(FileNotFoundError, ref._checkpoint, path)
            path.write_bytes(b"not model weights")
            self.assertRaisesRegex(ValueError, "checksum", ref._checkpoint, path)
            download.assert_not_called()


@unittest.skipUnless(torch.cuda.is_available(), "GPU smoke requires CUDA")
class FrozenGpuTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Exercise cold loading under a network tripwire, including torchvision.
        ref.frozen_models.cache_clear()
        cls.enterClassContext(patch("socket.socket.connect", side_effect=AssertionError("network")))
        cls.enterClassContext(patch("torch.hub.download_url_to_file", side_effect=AssertionError("download")))
        cls.models = ref.frozen_models("cuda")
        cls.addClassCleanup(ref.frozen_models.cache_clear)

    def test_frozen_and_sensitive(self):
        for model in self.models:
            self.assertFalse(model.training)
            self.assertTrue(all(not p.requires_grad and p.is_cuda for p in model.parameters()))
        x = glints()
        real = np.stack([x]*5)
        same = ref.perception(real, real, "cuda")
        altered = ref.perception(real, np.stack([block_fill(x)]*5), "cuda")
        for k in ("dists", "dinov2_cosine_distance"):
            self.assertLess(same[k]["error"], 1e-5)
            self.assertGreater(altered[k]["error"], .001)

    def test_offline_dists_matches_package_stages(self):
        # Independently construct the package reference with its VGG factory
        # replaced before the call. No pretrained torchvision path is entered.
        from types import SimpleNamespace
        import DISTS_pytorch
        from torchvision.models.vgg import cfgs, make_layers

        vgg = make_layers(cfgs["D"])
        state = ref._checkpoint(Path.home()/".cache/torch/hub/checkpoints/vgg16-397923af.pth")
        vgg.load_state_dict({k.removeprefix("features."): v for k, v in state.items() if k.startswith("features.")})
        with patch("torchvision.models.vgg16", return_value=SimpleNamespace(features=vgg)):
            original = DISTS_pytorch.DISTS(load_weights=False)
        weights = ref._checkpoint(Path(DISTS_pytorch.__file__).with_name("weights.pt"))
        with torch.inference_mode():
            original.alpha.copy_(weights["alpha"])
            original.beta.copy_(weights["beta"])
            x = torch.as_tensor(np.stack([glints(), block_fill(glints())]), device="cuda")
            a, b = (x[:, None].float().expand(-1, 3, -1, -1)/255).chunk(2)
            torch.testing.assert_close(original.eval().cuda()(a, b), self.models[0](a, b))

    def test_composite_resists_filling_shuffling_and_erasure(self):
        real = glints()[None]
        noise = np.random.default_rng(42).integers(-5, 6, real.shape)
        close = (real + noise).astype(np.uint8)
        same = ref.score_split(real, real, "cuda")
        self.assertLess(same["loss"], 1e-5)
        near = ref.score_split(real, close, "cuda")
        for fake in (block_fill(real[0])[None], np.zeros_like(real), np.roll(real, 55, axis=2),
                     ndimage.gaussian_filter(real, sigma=(0, .5, 2.))):
            report = ref.score_split(real, fake, "cuda")
            self.assertGreater(report["loss"], near["loss"] + .02)
            self.assertGreater(report["tier3"]["loss"], near["tier3"]["loss"])
            json.dumps(report, allow_nan=False)


if __name__ == "__main__":
    unittest.main()
