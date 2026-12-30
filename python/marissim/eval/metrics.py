"""Receiver-independent V14 diagnostic definitions for native stacks.

The historical fit modules are hash-pinned and import the V13.5 detector.
Cross-check against their original functions in test_receiver.py.
"""
import cv2
import numpy as np
from scipy.ndimage import maximum_filter
from scipy.spatial import cKDTree

from marissim.sonar.profile import fixture

TOL = dict(coverage=.15, strong=.15, near_wing=.15, far_wing=.15)


def highlights(stack):
    """Full-frame uint8 tails, without peak selection or per-frame scaling."""
    h = np.bincount(stack.ravel(), minlength=256)
    q = [99, 99.9, 99.99, 99.999, 100]
    return dict(histogram=h.tolist(), percentiles=q, dn=np.percentile(stack, q).tolist(),
                count_ge_220=int(h[220:].sum()), count_ge_240=int(h[240:].sum()),
                local_ratio_206=float(h[206]/max(1, np.mean(h[[203, 204, 205, 207, 208, 209]]))))


def isolated(stack):
    """Same native peak and competition tests as v14_fit.sparse, in bytes."""
    z = stack.astype(np.float32)
    z -= np.median(z, axis=2, keepdims=True)
    local = (z == maximum_filter(z, (1, 3, 3))) & (z > .18*255)
    t, y, b = np.nonzero(local & (z == maximum_filter(z, (1, 3, 17))))
    ok = (y > 0) & (y < 351) & (b >= 8) & (b < 248)
    t, y, b = t[ok], y[ok], b[ok]
    roi = (t[:, None, None], y[:, None, None]+np.arange(-1, 2)[None, :, None],
           b[:, None, None]+np.arange(-8, 9))
    valid = (local[roi] & (z[roi] >= .7*z[t, y, b, None, None])).sum((1, 2)) == 1
    return z, t[valid], y[valid], b[valid]


def peak_neighbors(t, y, b):
    """Within-ping clustering in the polar image plane, in physical mm.

    Count each unordered pair once. Resolve its axis relative to the ray
    through the midpoint. +1 is radial and -1 is transverse. This describes
    peak locations, not the orientation of the underlying surface.
    """
    points = XY[y, b]
    paired = pairs = centres = aligned = 0
    axis = 0.
    # isolated() returns frame-major indices, preserved by boolean selection.
    for group in np.split(points, np.flatnonzero(np.diff(t)) + 1):
        if len(group) < 2:
            continue
        tree = cKDTree(group)
        if len(group) >= 3:
            distances, indices = tree.query(group, k=3)
            for i in np.flatnonzero(distances[:, 2] <= 20.):
                a, c = group[indices[i, 1:]] - group[i]
                cosine = abs(a @ c) / (np.linalg.norm(a) * np.linalg.norm(c))
                aligned += int(cosine >= np.cos(np.deg2rad(15)))
                centres += 1
        edges = tree.query_pairs(20., output_type="ndarray")
        if not len(edges):
            continue
        paired += len(np.unique(edges))
        pairs += len(edges)
        a, c = group[edges.T]
        direction, radial = c-a, c+a
        dot = np.sum(direction*radial, axis=1)
        norm = np.sum(direction**2, axis=1)*np.sum(radial**2, axis=1)
        axis += float(np.sum(2*dot**2/norm-1))
    return dict(pairs_20mm=pairs, with_neighbor_20mm=paired,
                radial_cos2=axis/pairs if pairs else None,
                triplets_20mm=dict(centres=centres, aligned=aligned,
                                   fraction=aligned/centres if centres else None))


def glints(x, mask):
    """Partition the existing strong-peak population by frozen 4x4 footprint.

    Peak location is a display-space diagnostic, not a material attribution.
    Row-centred excess, half-height width and shoulder ratios use the same
    samples as statistics(). The dark fraction includes non-peak pixels.
    """
    z, t, y, b = isolated(x)
    keep = (b >= 16) & (b < 240) & (z[t, y, b] >= 120)
    t, y, b = t[keep], y[keep], b[keep]
    inside = mask[t, y//4, b//4]
    excess = z[t, y, b]
    offsets = np.arange(-16, 17)
    ratio = np.clip(z[t[:, None], y[:, None], b[:, None]+offsets] / excess[:, None], 0, 1)
    width = sum(np.cumprod(ratio[:, 16::step] >= .5, axis=1).sum(1) for step in (1, -1))-1
    result = {}
    for key, pick in (("inside", inside), ("outside", ~inside)):
        row = result[key] = dict(n=int(pick.sum()))
        if pick.any():
            row.update(peak_neighbors(t[pick], y[pick], b[pick]))
            row.update(peak_excess_dn=float(excess[pick].mean()), half_height_beams=float(width[pick].mean()))
            for label, lo, hi in (("near", 3, 6), ("far", 7, 16)):
                band = (abs(offsets) >= lo) & (abs(offsets) <= hi)
                row[label] = float(ratio[pick][:, band].mean())
    footprint = mask.repeat(4, 1).repeat(4, 2)
    if footprint.any():
        result["mean_dn"] = float(x[footprint].mean())
        result["dark_fraction_lt15"] = float((z[footprint] < 15).mean())
    return result


def statistics(x, mask, *, strata=False):
    """Sufficient totals for pooling whole contiguous sections without bridging gaps."""
    z, t, y, b = isolated(x)
    blocks = z.reshape(len(x), 88, 4, 64, 4).mean((2, 4))[mask]
    far = x[:, 260:][mask[:, 65:].repeat(4, 1).repeat(4, 2)]
    keep = (b >= 16) & (b < 240)
    t, y, b = t[keep], y[keep], b[keep]
    peak = z[t, y, b]
    strong = peak >= 120
    offsets = np.arange(-16, 17)
    profile = z[t[:, None], y[:, None], b[:, None]+offsets]
    ratio = np.clip(profile/peak[:, None], 0, 1)
    bands = {"near_wing": (3, 6), "far_wing": (7, 16)}
    indices = {k: (abs(offsets) >= a) & (abs(offsets) <= b) for k, (a, b) in bands.items()}
    totals = dict(n=len(x), cells=len(blocks), covered=int((blocks >= 30).sum()),
                  strong_blocks=int((blocks >= 70).sum()), far_pixels=len(far),
                  far_hot=int((far >= 150).sum()), peaks=int(strong.sum()))
    for key, cols in indices.items():
        totals[key] = float(ratio[strong][:, cols].mean(1).sum(dtype=float))
    if not strata:
        return totals
    details = {}
    width = sum(np.cumprod(ratio[:, 16::step] >= .5, axis=1).sum(1) for step in (1, -1))-1
    for label, selected in (("strong", strong), ("weak", ~strong)):
        for lo, hi in ((0, 176), (176, 260), (260, 352)):
            group = selected & (y >= lo) & (y < hi)
            row = details[f"{label}_{lo}_{hi-1}"] = dict(n=int(group.sum()))
            if group.any():
                row["half_height_beams"] = float(width[group].mean())
                for k, cols in indices.items():
                    a = profile[group][:, cols]
                    row[k] = dict(mean_excess_dn=float(a.mean()), mean_square_dn=float((a*a).mean()),
                                  ratio=float(ratio[group][:, cols].mean()))
    return details


def pool(parts):
    x = {k: sum(p[k] for p in parts) for k in parts[0]}
    if not x["cells"] or not x["peaks"]:
        raise ValueError("Missing body or isolated peak denominator")
    return dict(n=x["n"], cells=x["cells"], coverage=x["covered"]/x["cells"],
                strong=x["strong_blocks"]/x["cells"], far_hot=x["far_hot"], far_pixels=x["far_pixels"],
                peaks=x["peaks"], near_wing=x["near_wing"]/x["peaks"], far_wing=x["far_wing"]/x["peaks"])


def chunks(ids):
    # Never bridge a withheld run boundary. Keep all partial end blocks.
    runs = np.split(np.arange(len(ids)), np.flatnonzero(np.diff(ids) != 1)+1)
    return [r[i:i+35] for r in runs for i in range(0, len(r), 35)]


def interval(parts, truth):
    keys = list(TOL) + ["peaks", "far_hot"]
    samples = []
    for draw in np.random.default_rng(7).integers(len(parts), size=(2000, len(parts))):
        sim, real = (pool([items[i] for i in draw]) for items in (parts, truth))
        samples.append([sim[k]/real[k]-1 if real[k] else np.nan for k in keys])
    a = np.array(samples)
    return {key: dict(valid=int(np.isfinite(x).sum()), relative95=np.nanquantile(x,[.025,.975]).tolist())
            for key, x in zip(keys, a.T) if np.isfinite(x).any()}


def region(x, valid, ids):
    y = x[valid]
    if not len(y):
        return dict(n=0)
    # Background covariance on same-row pairs, excluding intervals across missing IDs.
    z = x.astype("f")-np.median(x, axis=2, keepdims=True).astype("f")
    def acf(lag):
        if lag:
            a, b = z[:, :, :-lag], z[:, :, lag:]
            ok = valid[:, :, :-lag] & valid[:, :, lag:]
        else:
            a, b = z[:-1], z[1:]
            ok = valid[:-1] & valid[1:] & (np.diff(ids) == 1)[:, None, None]
        if not ok.any():
            return None
        u, v = a[ok], b[ok]
        u -= u.mean()
        v -= v.mean()
        return dict(n=len(u), value=float((u @ v)/max(1.e-12, np.linalg.norm(u)*np.linalg.norm(v))))
    return dict(n=len(y), zero=float((y == 0).mean()), quantiles=np.percentile(y,[5,50,95,99,99.9]).tolist(),
                hot=float((y >= 150).mean()), histogram=np.bincount(y, minlength=256).tolist(),
                acf1=acf(1), acf8=acf(8), temporal=acf(0))


def grid_mm():
    cfg = fixture()["candidate"]
    w, h = cfg["azimuth_bins"], cfg["range_bins"]
    a = np.radians(((np.arange(w)+.5)/w-.5)*cfg["azimuth_fov_deg"])
    r = cfg["range_min_m"] + (np.arange(h)+.5)*(cfg["range_max_m"]-cfg["range_min_m"])/h
    return r[:, None, None]*np.stack((np.sin(a), np.cos(a)), 1)[None]*1000


def distances(xy, truth, prediction):
    """Both directed medians for each ping, as in v135_phase1.channel."""
    x, y = xy[truth], xy[prediction]
    if not len(x) or not len(y):
        raise ValueError("Spatial distances require both bright masks to be nonempty")
    a = cKDTree(x).query(y)[0]
    b = cKDTree(y).query(x)[0]
    return max(np.median(a), np.median(b)), (a > 10).mean(), (b > 10).mean()


XY = grid_mm()


def frame(x):
    # Evaluation only, matching fixture_metrics.signal / bright.
    smooth = cv2.GaussianBlur(x.astype("f"), (0, 0), 2.)
    smooth -= np.median(smooth, axis=1, keepdims=True)
    signal = x.astype("f") - np.median(x, axis=1, keepdims=True)
    return signal.reshape(88, 4, 64, 4).mean((1, 3)) >= 30, smooth > np.quantile(smooth, .985)


def aggregate(rows, name):
    data = [row[name] for row in rows]
    cells = sum(r["cells"] for r in data)
    weak = [r[name]["recall"] for r in rows if r["weak"]]
    return dict(n=len(rows), cells=cells, weak_n=len(weak),
                matched={k: sum(r[k] for r in data)/cells for k in ("fp", "fn", "count")},
                view=dict(iou=float(np.mean([r["iou"] for r in data])),
                          far=sum(r["far"] for r in data)/sum(r["far_n"] for r in data),
                          mm=float(np.median([r["mm"] for r in data])),
                          weak=float(np.mean(weak)) if weak else None))
