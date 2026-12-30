"""Offline referee for native r123 polar displays. All errors are lower-is-better.

The replay establishes frame order. Only the recording determines the split,
peak windows, strong/quiet subsets and target masks. Display bytes are never
contrast-stretched or registered to the candidate. No scores feed the renderer.
"""
from __future__ import annotations

import csv
from dataclasses import dataclass
from functools import lru_cache
import hashlib
import json
from pathlib import Path
import re

import numpy as np
from scipy import fft, ndimage

from functools import lru_cache as _lru_cache
from scipy.ndimage import label as _label, maximum_filter as _maximum_filter

from marissim.sonar.recording import read_play
from marissim.sonar.gate import IDS, group_for
from marissim.sonar.recording import FIXTURE_DR_M as DR_M, FIXTURE_SHAPE as SHAPE

MAIN = Path(__file__).resolve().parents[3]
BANDS = {"near": slice(0, 44), "middle": slice(44, 65), "far": slice(65, 88)}


@_lru_cache(maxsize=8)
def _slices(h, w, size):
    rng = np.random.default_rng(42 + size)
    y = rng.integers(h - size + 1, size=128)
    x = rng.integers(w - size + 1, size=128)
    directions = rng.normal(size=(size**2, 64))
    directions /= np.linalg.norm(directions, axis=0)
    return y, x, directions


def _swd(a, b, size):
    y, x, directions = _slices(*a.shape, size)

    def sorted_projections(frame):
        patches = np.lib.stride_tricks.sliding_window_view(frame, (size, size))[y, x]
        return np.sort(patches.reshape(len(y), -1) @ directions, axis=0)

    return np.abs(sorted_projections(a) - sorted_projections(b)).mean()


def sparse(x):
    """Foreground topology, bounded dark runs and signed isolated-peak wings."""
    residual = x - np.median(x, axis=1, keepdims=True)
    hot = residual > 30 / 255
    components, count = _label(hot, structure=np.ones((3, 3)))
    sizes = np.bincount(components.ravel())[1:]
    area = max(1, int(hot.sum()))
    topology = np.array([count / area, sizes.max(initial=0) / area, sizes[sizes <= 4].sum() / area])
    gaps = []
    for width in (1, 2, 4, 8):
        bounded = hot[:, :-width - 1] & hot[:, width + 1:]
        for j in range(1, width + 1):
            bounded &= residual[:, j:j - width - 1] < 12 / 255
        gaps.append(bounded.sum() / area)
    local = (residual == _maximum_filter(residual, (3, 3))) & (residual > .18)
    y, z = np.nonzero(local & (residual == _maximum_filter(residual, (3, 17))))
    safe = (y > 0) & (y + 1 < len(x)) & (z >= 8) & (z + 8 < x.shape[1])
    y, z = y[safe], z[safe]
    dx = np.arange(-8, 9)
    roi = (y[:, None, None] + np.arange(-1, 2)[None, :, None], z[:, None, None] + dx)
    competing = local[roi] & (residual[roi] >= .7 * residual[y, z, None, None])
    valid = competing.sum((1, 2)) == 1
    profiles = residual[y[:, None], z[:, None] + dx][valid]
    if len(profiles):
        normalized = np.clip(profiles / profiles[:, 8:9], 0, 1)
        wings = np.delete(np.mean(normalized, axis=0), 8)
    else:
        wings = np.zeros(16)
    return topology, np.array(gaps), wings, len(profiles)


TAGS = ("play2", "play5")
GROUPS = ("fit", "test", "transfer")
TIER_WEIGHTS = dict(tier1=.20, tier2=.20, tier3=.40, tier4=.20)
# Error at half penalty, in the units reported below. Fixed across runs, not
# calibrated on test/transfer. Collapse related vectors before weighting them.
SCALES = {
    "tier1": dict(dark_band_offsets_cm=1., dark_band_symmetry_cm=1.,
                  dark_band_valley_ratio=.2, quiet_bg_flatness_var=.001,
                  quiet_bg_level=.03, strong_bg_drop_ratio=.15, shadow_contrast=.2),
    "tier2": dict(fwhm_range_bins=1., fwhm_azimuth_bins=1., psd_slope=1.,
                  nakagami_target_m=.5, nakagami_background_m=.5),
    "tier3": dict(swd8=.02, swd16=.02, topology=.10, foreground_fraction=.02,
                  bounded_gaps=.01, mean_gap_beams=4., wing_left=.08, wing_right=.08,
                  isolated_peaks=10., hot_fraction=.001, p99=25., p999=35.,
                  peak_profile_corr=.5),
    "tier4": dict(dists=.2, dinov2_cosine_distance=.2),
}
# Peer runs cannot change preprocessing, denominators or the learned models.
WEIGHTS_SHA256 = {
    "dinov2_vits14_pretrain.pth": "b938bf1bc15cd2ec0feacfe3a1bb553fe8ea9ca46a7e1d8d00217f29aef60cd9",
    "vgg16-397923af.pth": "397923af8e79cdbb6a7127f12361acd7a2f83e06b05044ddf496e83de57a5bf0",
    "weights.pt": "f5e65c96230b7f6ca995691647d482237e4cab8a50c5c4a5784f219ef0748218",
}


def protocol():
    return dict(version="v14", receiver="r123", shape=SHAPE, dr_m=DR_M,
                intensity="uint8 / 255, no frame normalization", weights_sha256=WEIGHTS_SHA256,
                tier_weights=TIER_WEIGHTS, half_penalty=SCALES,
                loss="mean(error / (error + half_penalty)) within tier; lower is better",
                total="equal available test and transfer, fit descriptive, guardrail advisory",
                band_rows={k: [4*v.start, 4*v.stop-1] for k, v in BANDS.items()},
                hot_threshold=150, tail_units="display bytes, all pixels per band",
                topology=["components/area", "largest/area", "area of size <=4/area"],
                gap_widths_beams=[1, 2, 4, 8], mean_gap_beams="all bracketed dark runs, empty = 0",
                wing_offsets=[list(range(-8, 0)), list(range(1, 9))],
                swd="128 paired patches, 64 unit projections, seed 42 + size",
                regions="real peak and bright 4x4 blocks beyond row 39, one-block margin; background outside",
                perception="native DISTS, DINOv2 ViT-S/14 CLS cosine at 224x224",
                display_sha256="concatenated native row-major bytes in raw_ids order",
                background_profile="mean of outer 1/8 strips; strong/quiet real peak quintiles")


# Replay input ----------------------------------------------------------------

PLAY8 = re.compile(r"play[ _-]*0*8(?!\d)", re.I)


def checked_path(path):
    """Do not follow redirects, including links in ancestor directories."""
    path = Path(path).absolute()
    if ".." in path.parts or PLAY8.search(str(path)):
        raise ValueError(f"Forbidden path (Play 8 is locked): {path}")
    for part in (*reversed(path.parents), path):
        if part.is_symlink():
            raise ValueError(f"Refusing redirected path: {part}")
    return path


def frame_group(tag, raw_id):
    # group_for alone silently maps unknown datasets to Play 2.
    if (tag not in TAGS or isinstance(raw_id, bool) or not isinstance(raw_id, (int, np.integer))
            or raw_id not in IDS[tag]):
        raise ValueError(f"Forbidden frame {tag} {raw_id}; only Play 2 and Play 5")
    return group_for(tag, int(raw_id))


def _truth(tag, raw_id):
    frame_group(tag, raw_id)
    path = checked_path(MAIN / f"真实数据/hit_server_{tag}/sonar/pair_{raw_id:06d}.png")
    image, _ = read_play(path)  # validates and removes four little-endian gain bytes
    if image.shape != SHAPE:
        raise ValueError(f"Invalid recording shape: {path}")
    return image


def _check_ids(folder, tag, ids):
    pose = checked_path(folder / "dual" / tag / "pose.npz")
    if pose.exists():
        with np.load(pose, allow_pickle=False) as archive:
            actual = archive["ids"]
            if actual.dtype.kind not in "iu" or not np.array_equal(actual, ids):
                raise ValueError(f"Unpaired pose IDs: {pose}")
    table = checked_path(folder / "receivers/r123/dual" / tag / "frames.csv")
    if table.exists():
        with table.open(newline="") as stream:
            expected = ((tag, str(i), frame_group(tag, i), m) for i in ids for m in ("A", "B"))
            rows = ((r["tag"], r["id"], r["group"], r["mode"]) for r in csv.DictReader(stream))
            if any(a != b for a, b in zip(rows, expected, strict=True)):
                raise ValueError(f"Unpaired frame table: {table}")


def _legacy_metrics(row, n):
    if row["n"] != n:
        raise ValueError("Unpaired guardrail frame count")
    result = {}
    for section, keys in (("matched", ("fp", "fn", "count")), ("view", ("iou", "far", "mm"))):
        result[section] = {}
        for k in keys:
            x = row[section][k]
            if type(x) not in (float, int) or not np.isfinite(x) or x < 0 or (k != "mm" and x > 1):
                raise ValueError(f"Invalid guardrail {section}.{k}")
            result[section][k] = x
    return result


def guardrail(folder, counts, primary):
    # The top-level copy can belong to peak, even with r123 views present.
    path = checked_path(folder / "receivers/r123/v134_compare.json")
    if not path.exists() and primary == "r123":
        path = checked_path(folder / "v134_compare.json")
    if not path.exists():
        return dict(status="MISSING", splits={})
    data = json.loads(path.read_text())
    splits = {}
    for group, n in counts.items():
        if not n:
            continue
        key = group + "B"
        current = _legacy_metrics(data["scores"][key], n)
        item = dict(n=n, **current)
        if "reference" in data:
            base = _legacy_metrics(data["reference"][key], n)
            item["reference"] = base
            item["worse"] = [
                f"{section}.{k}" for section, values in current.items() for k, x in values.items()
                if (x < base[section][k] if k in ("iou", "far") else x > base[section][k])
            ]
        splits[group] = item
    return dict(status=data.get("status", "UNKNOWN"), source=str(path.relative_to(folder)), splits=splits)


@dataclass
class Replay:
    folder: Path
    views: dict
    legacy: dict

    @property
    def lengths(self):
        return {t: len(x) for t, x in self.views.items()}


def load_replay(folder):
    folder = checked_path(folder)
    receiver = folder / "receivers/r123/dual"
    for dual in (receiver, folder / "dual"):
        if checked_path(dual).is_dir():
            for child in dual.iterdir():
                if child.name.lower().startswith("play") and child.name not in TAGS:
                    raise ValueError(f"Unexpected replay tag: {child.name}")
    summary = {}
    for name in ("summary.json", "run.json"):
        meta = checked_path(folder / name)
        if meta.exists():
            data = json.loads(meta.read_text())
            if PLAY8.search(json.dumps(data)):
                raise ValueError(f"Play 8 is locked: {meta}")
            if name == "summary.json":
                summary = data
    if "receivers" in summary and "r123" not in summary["receivers"]:
        raise ValueError("Missing r123 in replay metadata")
    if "alignment" in summary and set(summary["alignment"]) != set(TAGS):
        raise ValueError("Unexpected alignment datasets")
    views = {}
    counts = dict.fromkeys(GROUPS, 0)
    for tag in TAGS:
        path = checked_path(receiver / tag / "view.npy")
        x = np.load(path, mmap_mode="r", allow_pickle=False)
        if (x.dtype != np.uint8 or x.ndim != 3 or x.shape[1:] != SHAPE
                or not 0 < len(x) <= len(IDS[tag])):
            raise ValueError(f"Expected a native uint8 replay prefix: {path}")
        if "alignment" in summary:
            row = summary["alignment"][tag]
            if row["frames"] != len(x) or ("full" in row and row["full"] != (len(x) == len(IDS[tag]))):
                raise ValueError(f"Replay length disagrees with alignment: {tag}")
        ids = IDS[tag][:len(x)]
        _check_ids(folder, tag, ids)
        for i in ids:
            counts[frame_group(tag, i)] += 1
        views[tag] = x
    return Replay(folder, views, guardrail(folder, counts, summary.get("primary", "r123")))


# Physical structure ----------------------------------------------------------

def _peak(real):
    import cv2

    # Native V14 five-row window. Exclude receiver lines from peak search.
    response = cv2.GaussianBlur(real.astype(np.float32), (0, 0), 2.)
    response -= np.median(response, axis=1, keepdims=True)
    r, b = np.unravel_index(response[64:320].argmax(), (256, SHAPE[1]))
    return r+64, b, response[r+64, b]


def _background(x):
    width = SHAPE[1] // 8
    return (x[:, :, :width].mean(2) + x[:, :, -width:].mean(2)) / 510.


def _physics(x, peaks, strong, quiet):
    bg = _background(x)
    offsets, valleys, shadows = [], [], []
    distances = np.arange(round(.025 / DR_M), round(.065 / DR_M) + 1)
    for i in strong:
        row, beam, _ = peaks[i]
        bins = row + np.array([[-1], [1]]) * distances
        idx = bins[np.arange(2), bg[i, bins].argmin(1)]
        offsets.append((idx-row) * DR_M * 100)
        valleys.append(bg[i, idx] / max(1/255, np.median(bg[i])))
        cut = slice(max(0, beam-4), beam+5)
        echo = x[i, row-2:row+3, cut].mean()
        tail = x[i, row+round(.05/DR_M):row+round(.15/DR_M), cut].mean()
        shadows.append((echo-tail) / max(1., echo+tail))
    offsets = np.asarray(offsets)
    values = dict(dark_band_offsets_cm=offsets, dark_band_symmetry_cm=abs(offsets.sum(1)),
                  dark_band_valley_ratio=np.asarray(valleys), shadow_contrast=np.asarray(shadows),
                  quiet_bg_level=bg[quiet].mean(1), quiet_bg_flatness_var=bg[quiet].var(1))
    if len(x) > 1:
        values["strong_bg_drop_ratio"] = np.array([1 - bg[strong].mean()/max(1/255, bg[quiet].mean())])
    return values


def _errors(real, sim):
    """Aggregate absolute differences *before* averaging over frames and axes."""
    result = {}
    for key, x in real.items():
        y = sim[key]
        errors = np.abs(x-y)
        result[key] = dict(real=np.mean(x, axis=0).tolist(), sim=np.mean(y, axis=0).tolist(),
                           error=float(errors.mean()))
        if errors.ndim > 1:
            result[key]["mae_by_axis"] = errors.mean(axis=0).tolist()
    return result


def physics(real, sim, peaks):
    order = np.argsort([p[2] for p in peaks], kind="stable")
    k = (len(order)+4)//5
    return _errors(*(_physics(x, peaks, order[-k:], order[:k]) for x in (real, sim)))


# Speckle ---------------------------------------------------------------------

def _fwhm(line):
    """Full width from the interpolated first half-maximum of an even ACF."""
    if line[0] <= 1e-12:
        return 0.
    half = .5*line[0]
    hits = np.flatnonzero(line[:len(line)//2+1] <= half)
    if not hits.size:
        return float(len(line))
    j = hits[0]
    return 2 * (j-1 + (line[j-1]-half)/(line[j-1]-line[j]))


@lru_cache(maxsize=1)
def _radial_bins():
    y, x = (fft.fftfreq(n) for n in SHAPE)
    radius = np.hypot(y[:, None], x)
    edges = np.linspace(.20, .48, 15)
    bins = np.searchsorted(edges, radius.ravel())
    log_freq = np.log((edges[1:]+edges[:-1])/2)
    log_freq -= log_freq.mean()
    return bins, np.bincount(bins)[1:-1], log_freq / (log_freq @ log_freq)


def _nakagami(x):
    # Moment estimator on squared *display* amplitudes, not pressure IQ.
    q = np.square(x)
    return q.mean()**2 / max(1e-12, q.var())


def _target(real, peak):
    z = real - np.median(real, axis=1, keepdims=True)
    blocks = z.reshape(88, 4, 64, 4).mean((1, 3)) >= 30/255
    blocks[:10] = False  # reserve the first 40 receiver rows outside the target
    blocks[peak[0]//4, peak[1]//4] = True
    return ndimage.maximum_filter(blocks, 3).repeat(4, 0).repeat(4, 1)


def texture(x, target):
    residual = x - ndimage.gaussian_filter(x, 3.)
    power = abs(fft.fft2(residual))**2
    acf = fft.ifft2(power).real
    bins, counts, weights = _radial_bins()
    psd = np.bincount(bins, weights=power.ravel())[1:-1] / counts
    return dict(fwhm_range_bins=_fwhm(acf[:, 0]), fwhm_azimuth_bins=_fwhm(acf[0]),
                psd_slope=np.log(psd + 1e-12) @ weights,
                nakagami_target_m=_nakagami(x[target]), nakagami_background_m=_nakagami(x[~target]))


# Sparsity --------------------------------------------------------------------

def _profile_corr(real, sim, peak):
    r, b, _ = peak
    cut = np.s_[r-2:r+3, max(0, b-24):b+25]
    x, y = (a[cut].mean(0) for a in (real, sim))
    a, b = x-x.mean(), y-y.mean()
    norm = np.linalg.norm(a) * np.linalg.norm(b)
    if norm < 1e-12:
        # A constant prediction must not delete a difficult reference peak.
        return float(np.array_equal(x, y))
    return float(np.clip((a @ b) / norm, -1, 1))


def _mean_gap(residual):
    # Pair each dark run's start and exclusive end in row order. Neither image
    # boundaries nor intermediate-strength shoulders qualify as bright brackets.
    dark = residual < 12/255
    changes = np.diff(dark.astype(np.int8), axis=1, prepend=np.int8(0), append=np.int8(0))
    rows, left = np.nonzero(changes == 1)
    right = np.nonzero(changes == -1)[1]
    inside = (left > 0) & (right < residual.shape[1])
    rows, left, right = rows[inside], left[inside], right[inside]
    bounded = (residual[rows, left-1] > 30/255) & (residual[rows, right] > 30/255)
    return float((right-left)[bounded].mean()) if bounded.any() else 0.


def sparsity(x):
    # Same 8-connected components, bracketed runs and isolated signed 3x17
    # windows as v14_fit. Also track area and counts to penalize empty returns.
    topology, gaps, wings, n = sparse(x)
    residual = x - np.median(x, axis=1, keepdims=True)
    bands = [x[4*s.start:4*s.stop] for s in BANDS.values()]
    p99, p999 = np.array([np.quantile(y, [.99, .999]) for y in bands]).T * 255
    return dict(topology=topology, foreground_fraction=np.mean(residual > 30/255),
                bounded_gaps=gaps, mean_gap_beams=_mean_gap(residual),
                wing_left=wings[:8], wing_right=wings[8:], isolated_peaks=n,
                hot_fraction=np.array([(y >= 150/255).mean() for y in bands]), p99=p99, p999=p999)


def _columns(rows):
    return {k: np.array([row[k] for row in rows]) for k in rows[0]}


def texture_and_sparsity(real, sim, peaks):
    textures, sparse_rows = ([], []), ([], [])
    paired = []
    for a, b, peak in zip(real, sim, peaks, strict=True):
        x, y = a/255., b/255.
        target = _target(x, peak)
        for i, frame in enumerate((x, y)):
            textures[i].append(texture(frame, target))
            sparse_rows[i].append(sparsity(frame))
        paired.append((_swd(x, y, 8), _swd(x, y, 16), _profile_corr(x, y, peak)))
    t2 = _errors(*map(_columns, textures))
    t3 = _errors(*map(_columns, sparse_rows))
    small, large, corr = map(float, np.mean(paired, axis=0))
    t3.update(swd8=dict(error=small), swd16=dict(error=large),
              peak_profile_corr=dict(correlation=corr, error=1-corr))
    return t2, t3


# Frozen perception -----------------------------------------------------------

def _checkpoint(path):
    import torch

    with path.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != WEIGHTS_SHA256[path.name]:
            raise ValueError(f"Wrong checksum for frozen weights: {path}")
        stream.seek(0)
        return torch.load(stream, map_location="cpu", weights_only=True)


def _local_dists(cache):
    """Reuse the package's forward and L2 pooling without its pretrained=True constructor."""
    import DISTS_pytorch
    from DISTS_pytorch.DISTS_pt import DISTS, L2pooling
    import torch
    from torchvision.models.vgg import cfgs, make_layers

    class OfflineDISTS(DISTS):
        def __init__(self):
            torch.nn.Module.__init__(self)
            vgg = make_layers(cfgs["D"])
            state = _checkpoint(cache / "vgg16-397923af.pth")
            vgg.load_state_dict({k[9:]: v for k, v in state.items() if k.startswith("features.")})
            self.chns = [3, 64, 128, 256, 512, 512]
            # VGG relu1_2 ... relu5_3. DISTS replaces the four intervening max pools.
            start = 0
            for i, end in enumerate((4, 9, 16, 23, 30), 1):
                if start:
                    vgg[start] = L2pooling(channels=self.chns[i-1])
                setattr(self, f"stage{i}", vgg[start:end])
                start = end
            self.register_buffer("mean", torch.tensor([.485, .456, .406]).view(1, 3, 1, 1))
            self.register_buffer("std", torch.tensor([.229, .224, .225]).view(1, 3, 1, 1))
            weights = _checkpoint(Path(DISTS_pytorch.__file__).with_name("weights.pt"))
            for k in ("alpha", "beta"):
                self.register_buffer(k, weights[k])

    return OfflineDISTS()


@lru_cache(maxsize=1)
def frozen_models(device):
    import timm
    from timm.models.vision_transformer import checkpoint_filter_fn

    cache = Path.home() / ".cache/torch/hub/checkpoints"
    state = _checkpoint(cache / "dinov2_vits14_pretrain.pth")
    dino = timm.create_model("vit_small_patch14_dinov2", pretrained=False, img_size=224, num_classes=0)
    dino.load_state_dict(checkpoint_filter_fn(state, dino), strict=True)
    return tuple(m.eval().requires_grad_(False).to(device) for m in (_local_dists(cache), dino))


def _validate_pair(real, sim):
    if (real.shape != sim.shape or real.ndim != 3 or not len(real) or real.shape[1:] != SHAPE
            or real.dtype != np.uint8 or sim.dtype != np.uint8):
        raise ValueError("Expected paired, nonempty uint8 (N, 352, 256) stacks")


def perception(real, sim, device):
    """Paired native DISTS and 1 - cosine of full-frame DINOv2 CLS embeddings."""
    import torch
    from torch.nn import functional as F

    _validate_pair(real, sim)
    dists, dino = frozen_models(device)
    distances = []
    with torch.inference_mode():
        for i in range(0, len(real), 4):
            pair = np.concatenate((real[i:i+4], sim[i:i+4]))
            x = torch.as_tensor(pair, device=device, dtype=torch.float32)[:, None] / 255
            rgb = x.expand(-1, 3, -1, -1)
            d = dists(*rgb.chunk(2)).reshape(-1)
            frames = F.interpolate(rgb, (224, 224), mode="bicubic", align_corners=False,
                                   antialias=True).clamp_(0, 1)
            features = dino((frames-dists.mean)/dists.std)
            cosine = F.cosine_similarity(*features.chunk(2))
            distances.append(torch.stack((d, 1-cosine), dim=1).clamp_min(0))
        a, b = torch.cat(distances).double().mean(0).tolist()
    return dict(dists=dict(error=a), dinov2_cosine_distance=dict(error=b))


# Scoring ---------------------------------------------------------------------

def _tier(name, metrics):
    terms = []
    for k, row in metrics.items():
        error = row["error"]
        if not np.isfinite(error) or error < 0:
            raise ValueError(f"Invalid {name}.{k} error")
        row["penalty"] = error / (error + SCALES[name][k])
        terms.append(row["penalty"])
    return dict(loss=float(np.mean(terms)), metrics=metrics)


def score_split(real, sim, device):
    _validate_pair(real, sim)
    peaks = [_peak(x) for x in real]
    t1 = physics(real, sim, peaks)
    t2, t3 = texture_and_sparsity(real, sim, peaks)
    t4 = perception(real, sim, device)
    tiers = {k: _tier(k, v) for k, v in zip(TIER_WEIGHTS, (t1, t2, t3, t4), strict=True)}
    loss = sum(w*tiers[k]["loss"] for k, w in TIER_WEIGHTS.items())
    digests = {name: hashlib.sha256(np.ascontiguousarray(x)).hexdigest()
               for name, x in (("real", real), ("sim", sim))}
    return dict(n=len(real), display_sha256=digests, loss=loss, **tiers)


def _fingerprints(stack):
    return {hashlib.sha256(x.tobytes()).digest() for x in stack}


def score_replays(folders, device):
    """Recompute from pixels on identical raw IDs, even for mixed prefix lengths."""
    runs = [load_replay(path) for path in folders]
    if not runs or len({r.folder for r in runs}) != len(runs):
        raise ValueError("Expected distinct replay directories")
    common = {t: min(r.lengths[t] for r in runs) for t in TAGS}
    truth = {}
    fingerprints = set()
    for tag in TAGS:
        # Validate *all* supplied pairs, also those outside the common prefix.
        ids = IDS[tag][:max(r.lengths[tag] for r in runs)]
        truth[tag] = np.stack([_truth(tag, i) for i in ids])
        fingerprints.update(_fingerprints(truth[tag]))
    for run in runs:
        for x in run.views.values():
            if fingerprints.intersection(_fingerprints(x)):
                raise ValueError(f"Copied recording frame in {run.folder}")

    reports = []
    for run in runs:
        splits = {}
        for group in GROUPS:
            tag = "play5" if group == "transfer" else "play2"
            ids = IDS[tag][:common[tag]]
            indices = [j for j, i in enumerate(ids) if frame_group(tag, i) == group]
            result = dict(n=0, loss=None)
            if indices:
                result = score_split(truth[tag][indices], run.views[tag][indices], device)
            splits[group] = dict(tag=tag, raw_ids=[ids[j] for j in indices], **result)
        ranked = [k for k in ("test", "transfer") if splits[k]["n"]]
        loss = float(np.mean([splits[k]["loss"] for k in ranked]))
        reports.append(dict(directory=str(run.folder), device=device, available=run.lengths,
                            scored=common, full=all(common[t] == len(IDS[t]) for t in TAGS),
                            ranked_splits=ranked, loss=loss, splits=splits,
                            guardrail=dict(same_prefix=common == run.lengths, **run.legacy)))
    return reports
