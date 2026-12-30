"""Compare the lab camera stage to raw GoPro frames. No editor or GPU required.

The native input is a recorded final-colour UE frame, its fixed intrinsics,
known camera transform and clock. Reference pixels never enter the renderer.
"""
from __future__ import annotations

import argparse
import csv
import ctypes
import hashlib
import json
from pathlib import Path
import secrets
import subprocess
import tempfile

import cv2
import numpy as np
from PIL import Image, ImageDraw
from scipy.spatial.transform import Rotation

ROOT = Path(__file__).resolve().parents[1]
HDR = ROOT / "unreal/Plugins/MarisWater/Source/MarisWater/Public/Water"
ARCHIVE = "outputs/baselines/lookdev/fixture_A_lookdev_v1_photos"


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def raw_uv():
    model = json.loads((ROOT / "configs/sim2real/lab_camera_crop.json").read_text())
    v, u = np.indices((272, 512), dtype=np.float32)
    x, y = (u-256)/256, (v-136)/256
    features = np.stack([np.ones_like(x), x, y, x*x, x*y, y*y, x**3, x*x*y, x*y*y, y**3], 2)
    coords = features @ np.asarray(model["raw_uv"])
    if not ((coords >= 0) & (coords < [675, 379])).all():
        raise ValueError("Raw camera mapping leaves the captured field")
    return coords.astype("f")


def native(folder):
    lib = folder / "lab.so"
    subprocess.run(["g++", "-std=c++20", "-O3", "-Wall", "-Wextra", "-Werror",
                    "-shared", "-fPIC", "-fopenmp", "-I", HDR, ROOT / "tests/lab_camera.cpp",
                    "-o", lib], check=True)
    fn = ctypes.CDLL(str(lib)).process_rgb
    fn.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_void_p]
    fn.restype = ctypes.c_double
    return fn


class Record:
    def __init__(self, root, play):
        data = root / "真实数据" / f"hit_server_play{play}"
        ue = root / ARCHIVE / f"play{play}/1"
        self.folder = data / "camera"
        self.ue = np.load(ue / "camera_rgb.npy", mmap_mode="r")
        self.uv = raw_uv()
        params = json.loads((ue / "parameters.json").read_text())
        camera = params["camera"]
        model = json.loads((ROOT / "configs/sim2real/optical_camera.json").read_text())
        with (data / "synchronization_matches.csv").open() as stream:
            rows = list(csv.DictReader(stream))
        with np.load(ue / "replay.npz") as rec:
            ids = self.ids = rec["raw_id"]
            self.test = rec["test"]
            n = len(ids)
            assert len(rows) == (716 if play == 2 else 2102)
            assert params["scene"]["map"] == f"/MarisEnv_Tu160Sim2Real/Maps/L_Play{play}OpticalFixture"
            assert camera["fixed_ev100"] == 4.5 and params["selection"] == list(range(n))
            assert self.ue.dtype == np.uint8 and self.ue.shape == (n, 272, 512, 3)
            np.testing.assert_allclose(camera["intrinsics_px"], model["lens"][:4], rtol=0, atol=1e-7)
            np.testing.assert_array_equal(ids, np.arange(0 if play == 2 else 4, len(rows)))
            np.testing.assert_array_equal(self.test, ids//35%4 == 3 if play == 2 else np.ones(n, bool))
            np.testing.assert_array_equal(rec["seq"], np.arange(6, 6+n))
            t0 = int(rows[ids[0]]["camera_utc_unix_ns"])
            for key in ("camera", "sonar"):
                t = np.array([int(rows[i][key+"_utc_unix_ns"]) for i in ids])
                np.testing.assert_allclose((t-t0)*1e-9, rec[key+"_s"], rtol=0, atol=1e-8)
            for i in ids:
                assert int(rows[i]["pair_index"]) == i and rows[i]["camera_image"] == f"pair_{i:06}.jpg"
            # Same camera carried on the actual synchronized UE sensor pose,
            # not on the adjacent raw camera timestamp.
            mount = np.eye(4)
            mount[:3, 3] = camera["offset_m"]
            mount[:3, :3] = Rotation.from_euler("xyz", camera["rpy_deg"], degrees=True).as_matrix()
            tf = rec["T_pool_from_sensor"] @ mount
            tf[:, 1, :] *= -1       # pool left -> UE right
            tf[:, :, 1] *= -1       # camera left -> UE right
            basis = tf[:, :3, [3, 0, 1, 2]].transpose(0, 2, 1).reshape(n, 12)
            optics = np.tile(camera["intrinsics_px"], (n, 1))
            # Five 20 ms warmups, first replay step 1 ms, then recorded deltas.
            t = rec["sonar_s"]
            self.frames = np.ascontiguousarray(np.c_[basis, optics, .101 + t-t[0]], dtype="f")
            assert np.isfinite(self.frames).all()
        self.inputs = {str(p.relative_to(root)): sha(p) for p in (
            ue/"parameters.json", ue/"replay.npz", ue/"camera_rgb.npy", data/"synchronization_matches.csv")}

    def reference(self, i):
        file = self.folder / f"pair_{self.ids[i]:06}.jpg"
        raw = cv2.imread(str(file), cv2.IMREAD_REDUCED_COLOR_4)
        if raw is None or raw.shape != (380, 676, 3):
            raise ValueError(str(file))
        return cv2.remap(raw, self.uv, None, cv2.INTER_LINEAR)[:, :, ::-1].copy()

    def render(self, fn, i):
        rgb = self.ue[i].copy()
        ms = fn(rgb.ctypes.data, 512, 272, self.frames[i].ctypes.data)
        return rgb, ms


def measure(frames):
    # Mean absolute error, 1-D Wasserstein distance per channel averaged
    # across RGB (8-bit bins), and mean BT.709 luma per frame.
    ref = frames[0]
    hist, luma = [], []
    for img in frames:
        channels = cv2.split(img)
        cdf = np.stack([cv2.calcHist([c], [0], None, [256], [0, 256])[:, 0] for c in channels])
        hist.append(np.cumsum(cdf, axis=1, dtype=np.float64)/(img.shape[0]*img.shape[1]))
        luma.append(np.dot(cv2.mean(img)[:3], [.2126, .7152, .0722]))
    mae = [np.mean(cv2.mean(cv2.absdiff(ref, im))[:3]) for im in frames[1:]]
    w1 = [np.abs(hist[0]-h).sum()/3 for h in hist[1:]]
    return [*mae, *w1, *luma]


def summary(a):
    out = {"frames": len(a)}
    def score(name, values, ids):
        before, after = values.T
        out[name] = dict(before=before.mean(), after=after.mean(),
                         p95=np.percentile(values, 95, axis=0).tolist(),
                         improved=int((after < before).sum()),
                         worse_ids=ids[after > before].astype(int).tolist(),
                         worst_id=int(ids[after.argmax()]))
    score("mae", a[:, 1:3], a[:, 0])
    score("w1", a[:, 3:5], a[:, 0])
    adjacent = np.diff(a[:, 0]) == 1
    delta = np.diff(a[:, 5:8], axis=0)[adjacent]
    out["adjacent_pairs"] = len(delta)
    score("luma_change", np.abs(delta[:, 1:]-delta[:, :1]), a[1:, 0][adjacent])
    out["render_ms_p50_p95_p99_max"] = np.percentile(a[:, 8], [50, 95, 99, 100]).tolist()
    return out


def evaluate(root, out):
    out.mkdir(parents=True, exist_ok=False)
    blind = out/"blind"
    blind.mkdir()
    order, report = {}, {}
    cv2.setNumThreads(1)
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        fn = native(Path(tmp))
        for play in (2, 5):
            record = Record(root, play)
            measured = []
            sample = np.flatnonzero(record.test)
            take = sample[np.rint(np.linspace(0, len(sample)-1, 6)).astype(int)]
            for i, key in enumerate(record.ids):
                processed, ms = record.render(fn, i)
                frames = [record.reference(i), record.ue[i], processed]
                measured.append([key, *measure(frames), ms])
                if i not in take:
                    continue
                name = f"{play}-{len(order)%6+1}"
                flip = secrets.randbits(1)
                order[name] = dict(raw_id=int(key), candidate="A" if flip else "B")
                sheet = Image.new("RGB", (1552, 300), "#0b191e")
                columns = [frames[0], frames[1+flip], frames[2-flip]]
                for j, img in enumerate(columns):
                    sheet.paste(Image.fromarray(img), (520*j, 28))
                    ImageDraw.Draw(sheet).text((520*j+6, 7), ["Reference", "A", "B"][j], fill="white")
                sheet.save(blind / (name+".png"))
            values = np.array(measured)
            np.savetxt(out/f"play{play}.csv", values, delimiter=",", fmt="%.8f", comments="",
                       header="id,mae_before,mae_after,w1_before,w1_after,Y_real,Y_before,Y_after,render_ms")
            report[f"play{play}"] = summary(values[record.test])
            report[f"play{play}"]["inputs"] = record.inputs
            if play == 2:
                report["fit"] = summary(values[~record.test])
            print(play, len(values), report[f"play{play}"]["mae"]["after"], flush=True)
    for name, data in [("key", order), ("metrics", report)]:
        (out/(name+".json")).write_text(json.dumps(data, allow_nan=False, indent=2)+"\n")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("out", type=Path)
    p.add_argument("--source", type=Path, default=ROOT, help="Checkout containing lab captures")
    args = p.parse_args()
    evaluate(args.source, args.out)
