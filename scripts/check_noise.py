"""Supplement the unchanged referee with matched 2-D periodograms and peak densities."""
import argparse
import hashlib
import json
from pathlib import Path
import sys

import numpy as np
from scipy.ndimage import maximum_filter

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from marissim.sonar.paths import CORE
sys.path[:0] = [str(ROOT/"python"), str(CORE/"bindings/python")]
from sim2real.tu160_sim2real.replay import offline
from marissim.eval.metrics import isolated

replay = offline.replay


def tiles(x):
    # Non-overlapping cells fully contained in each range stratum.
    n, h, w = x.shape
    return x[:, :h//8*8, :w//8*8].reshape(n, h//8, 8, w//8, 8).transpose(0, 1, 3, 2, 4)


def spectrum(samples):
    if not len(samples):
        return None
    # Rectangular window. Keep both frequency axes in FFT order, units DN^2/bin.
    power = np.zeros((8, 8))
    total = 0.
    for start in range(0, len(samples), 8192):
        chunk = samples[start:start+8192].astype(float)
        chunk -= chunk.mean(axis=(-1, -2), keepdims=True)
        power += (abs(np.fft.fft2(chunk)/64)**2).sum(axis=0)
        total += np.square(chunk).sum()/64
    np.testing.assert_allclose(power.sum(), total, rtol=1e-10, atol=1e-9)
    return (power/len(samples)).tolist()


def measure(stack, valid, gains, weak, diag):
    z, t, y, b = isolated(stack)
    strong = z[t, y, b] >= 120
    keep = (b >= 16) & (b < 240)
    del z
    peaks = np.zeros_like(stack)
    peaks[t[keep], y[keep], b[keep]] = 1 + strong[keep].astype(np.uint8)
    assert int((peaks == 2).sum()) == diag["metrics"]["peaks"]
    background = ~maximum_filter(valid, (1, 7, 7))
    out = {}
    for lo, hi in ((0, 40), (40, 176), (176, 260), (260, 352)):
        key = f"{lo}-{hi-1}"
        rows = out[key] = {}
        g = gains[:, lo:hi, None]
        pivot = np.median(g)
        for name, mask in (("body", valid), ("background", background)):
            base = mask[:, lo//4:hi//4].repeat(4, 1).repeat(4, 2)
            samples = tiles(stack[:, lo:hi])
            for tag, cond in (("all", True), ("weak", weak), ("strong", ~weak),
                              ("low_gain", g <= pivot), ("high_gain", g > pivot)):
                group = name+"_"+tag
                m = base & cond
                assert int(m.sum()) == diag["regions"][key][group]["n"]
                ok = tiles(m).all(axis=(-1, -2))
                m[:, :, :16] = m[:, :, -16:] = False
                if lo == 0:
                    m[:, 0] = False
                if hi == 352:
                    m[:, -1] = False
                p = peaks[:, lo:hi][m]
                rows[group] = dict(tiles=int(ok.sum()), psd=spectrum(samples[ok]), eligible=len(p),
                                   isolated=int(np.count_nonzero(p)), strong=int((p == 2).sum()),
                                   density=float(np.count_nonzero(p)/len(p)) if len(p) else None)
    return out


def supplement(run, split):
    ref = offline.ref
    data = replay.profiles.load()[0]
    replay.check_lock(run, data)
    tag, ids = replay.SPLITS[split]
    report = json.loads((run/f"{split}.json").read_text())
    assert report["raw_ids"] == list(ids) and report["lock_sha256"] == replay.fixture._sha(run/"lock.json")
    sim = np.empty((len(ids), *ref.SHAPE), np.uint8)
    trace = offline.gain_trace(data)
    for i, (raw, ping) in enumerate(zip(ids, replay.stream(split, data, run), strict=True)):
        trace.append(raw, ping["receiver_state"])
        sim[i] = ping["noisy_display"]
    if trace.report() != report["diagnostics"]["agc"]:
        raise ValueError("Native AGC differs from split receipt")
    real, gains = map(np.stack, zip(*(ref.read_play(ref.checked_path(
        replay.MAIN/f"真实数据/hit_server_{tag}/sonar/pair_{i:06d}.png")) for i in ids)))
    weak = ((real >= 150).sum((1, 2)) < 64)[:, None, None]
    path = ref.checked_path(replay.MAIN/f"environments/sim2real/tu160_sim2real/{tag}-sem.npy")
    assert replay.fixture._sha(path) == report["mask_sha256"]
    mask = np.load(path, mmap_mode="r", allow_pickle=False)
    valid = (mask[np.array(ids)-replay.IDS[tag].start] == 160).reshape(len(ids), 88, 4, 64, 4).sum((2, 4)) >= 2
    out = dict(split=split, receipt_sha256=replay.fixture._sha(run/f"{split}.json"),
               display_sha256=report["score"]["display_sha256"])
    for k, x in (("real", real), ("sim", sim)):
        assert hashlib.sha256(np.ascontiguousarray(x)).hexdigest() == out["display_sha256"][k]
        out[k] = measure(x, valid, gains, weak, report["diagnostics"][k])
    replay.check_lock(run, data)
    offline.write(run/f"{split}-noise.json", out)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("split", choices=replay.SPLITS)
    args = parser.parse_args()
    supplement(offline.ref.checked_path(args.directory), args.split)
