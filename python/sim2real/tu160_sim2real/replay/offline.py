"""Fit-lock and independently score one complete split in memory."""
import argparse
import hashlib
import json
from pathlib import Path
import time

import numpy as np
from scipy.ndimage import maximum_filter

from sim2real.tu160_sim2real.replay import base as replay
from marissim.eval import referee as ref
from marissim.eval.metrics import (XY, TOL, aggregate, chunks, distances, frame, glints, highlights, interval,
                              isolated, pool, region, statistics)


def write(path, obj):
    raw = json.dumps(obj, ensure_ascii=False, allow_nan=False, indent=2)
    with path.open("x") as f:
        f.write(raw+"\n")


def lock(directory, data):
    from sim2real.tu160_sim2real.replay import calibrate as calibration
    result = json.loads((directory/"fit-final.json").read_text())
    if (result["raw_ids"] != list(replay.fixture.FIT_IDS) or result["n"] != 541
            or result["profile"] != calibration.selected(data)
            or result["plan_sha256"] != replay.fixture._sha(calibration.PLAN)
            or any(result[k] != v for k, v in calibration.fitted(data).items())):
        raise ValueError("Fit receipt and joint YAML disagree")
    search = directory/"fit-search.json"
    if search.exists():
        rows = json.loads(search.read_text())
        ranked = calibration.rank(rows)
        winner = {k: v for k, v in ranked[0].items() if k != "fit"}
        if rows != ranked or (winner | {"raw_ids": result["raw_ids"]}) != result:
            raise ValueError("Ranking or winner differs from the fitted profile")
    write(directory/"lock.json", replay.locked_manifest(directory, data))


def guard(real, sim, valid):
    rows = []
    for x, y, mask in zip(real, sim, valid, strict=True):
        target, bright = frame(x)
        test, pred = frame(y)
        extra, miss = int((mask & test & ~target).sum()), int((mask & ~test & target).sum())
        hit = bright & pred
        row = dict(cells=int(mask.sum()), fp=extra, fn=miss, count=abs(extra-miss),
                   iou=float(hit.sum()/(bright | pred).sum()), mm=float(distances(XY, bright, pred)[0]),
                   far=int(hit[210:].sum()), far_n=int(bright[210:].sum()), recall=float(hit.sum()/bright.sum()))
        rows.append(dict(weak=bool((x >= 150).sum() < 64), v15=row))
    return aggregate(rows, "v15")


def diagnostics(real, sim, gains, valid, ids):
    blocks = chunks(ids)
    weak = (real >= 150).sum((1, 2)) < 64
    bg = ~maximum_filter(valid, (1, 7, 7))
    out = dict(blocks=[[ids[s[0]], ids[s[-1]]] for s in blocks])
    for k, x in (("real", real), ("sim", sim)):
        parts = [statistics(x[s], valid[s]) for s in blocks]
        total = pool(parts)
        report = out[k] = dict(metrics=total, parts=parts, upper=highlights(x), glints=glints(x, valid),
                               far_all=int((x[:, 260:] >= 150).sum()),
                               peak_strata=statistics(x, valid, strata=True))
        if k == "sim":
            truth = out["real"]
            report["ci"] = interval(parts, truth["parts"])
            report["errors"] = {a: total[a]/truth["metrics"][a]-1 for a in (*TOL, "peaks", "far_hot")
                                if truth["metrics"][a]}
        rows = report["regions"] = {}
        for a, b in ((0, 40), (40, 176), (176, 260), (260, 352)):
            g = gains[:, a:b]
            pivot = float(np.median(g))
            item = rows[f"{a}-{b-1}"] = dict(median_real_gain_code=pivot)
            for label, cells in (("body", valid), ("background", bg)):
                keep = cells[:, a//4:b//4].repeat(4, 1).repeat(4, 2)
                for sub, filt in (("all", True), ("weak", weak[:, None, None]), ("strong", ~weak[:, None, None]),
                                  ("low_gain", (g <= pivot)[:, :, None]), ("high_gain", (g > pivot)[:, :, None])):
                    item[label+"_"+sub] = region(x[:, a:b], keep & filt, ids)
    out["guard"] = guard(real, sim, valid)
    return out


def iq_shoulders(display, iq):
    # Pressure power at simulated isolated display peaks. No real IQ is available.
    z, t, y, b = isolated(display)
    rows = {}
    for strong in (False, True):
        for lo, hi in ((0, 176), (176, 260), (260, 352)):
            ok = ((z[t, y, b] >= 120) == strong) & (b >= 16) & (b < 240) & (y >= lo) & (y < hi)
            offsets = np.arange(-16, 17)
            p = iq[t[ok, None], y[ok, None], b[ok, None]+offsets]**2
            row = rows[f"{'strong' if strong else 'weak'}_{lo}_{hi-1}"] = dict(n=len(p))
            if len(p):
                norm = p/np.maximum(p[:, 16:17], 1.e-30)
                width = sum(np.cumprod(norm[:, 16::step] >= .5, axis=1).sum(1) for step in (1, -1))-1
                row["half_power_beams"] = float(width.mean())
                for a, end in ((3, 6), (7, 16)):
                    band = (abs(offsets) >= a) & (abs(offsets) <= end)
                    row[f"{a}-{end}"] = dict(power=float(p[:, band].mean()), ratio=float(norm[:, band].mean()))
    return rows


PREVIEW = (143, 340, 572)


def preview(directory, ids, real, clean, noisy):
    """Original byte values, range increasing upwards. No rescaling."""
    from PIL import Image, ImageDraw
    out = Image.new("L", (3*264, 3*382), 24)
    draw = ImageDraw.Draw(out)
    for j, raw in enumerate(PREVIEW):
        i = ids.index(raw)
        y = j*382
        for col, (label, x) in enumerate((("R", real[i]), ("Sim Clean (free)", clean[raw]),
                                          ("Sim Noisy", noisy[i]))):
            left = col*264 + 4
            draw.text((left, y+5), f"pair_{raw:06d}   {label}", fill=255)
            out.paste(Image.fromarray(x[::-1]), (left, y+24))
    with (directory/"preview_play2_fit.png").open("xb") as stream:
        out.save(stream, format="PNG")


def pressure_threshold(display, dn):
    """Pre-limiter pressure at the half-DN boundary, in source units."""
    if not 1 <= dn <= 255:
        raise ValueError("Expected a positive byte threshold")
    floor, top = display["floor_db"], display["ceiling_db"]
    limited = floor + (top-floor)*((dn-.5)/255)**(1/display["gamma"])
    width = 5/np.log(10)
    raw = limited - width*np.log(-np.expm1((limited-top)/width))
    return 10**(raw/20)


def layer_counts(ping, region, display, dn):
    """Count crossings without changing IQ, display bytes or receiver history."""
    pressure = np.abs(ping["clean_iq"][region].astype(np.complex128))
    r2 = pressure * np.broadcast_to(ping["response"][:, None], region.shape)[region]
    gain = np.broadcast_to(ping["receiver_state"].noisy_gain[:, None], region.shape)[region]
    threshold = pressure_threshold(display, dn)
    fixed = ping["clean_fixed"][region] >= dn
    return dict(pixels=int(region.sum()), iq=int((pressure >= threshold).sum()),
                r2=int((r2 >= threshold).sum()), fixed=int(fixed.sum()),
                raised=int((fixed & (r2 < threshold)).sum()),
                lowered=int((~fixed & (r2 >= threshold)).sum()),
                rounding_mismatches=int(((r2*gain >= threshold) != fixed).sum()),
                free=int((ping["clean_free"][region] >= dn).sum()),
                noisy=int((ping["noisy_display"][region] >= dn).sum()))


def fit_layers(directory, data):
    """Replay fit only. Confirm the complete paired stream before reporting."""
    from sim2real.tu160_sim2real.replay import calibrate as calibration
    replay.check_lock(directory, data)
    source = json.loads((directory/"fit.json").read_text())
    ids = replay.fixture.FIT_IDS
    real = calibration.fit_truth()
    mask = ref.checked_path(replay.MAIN/"environments/sim2real/tu160_sim2real/play2-sem.npy")
    display = calibration.fitted(data)["hf"]["display"]
    if (source["raw_ids"] != list(ids) or source["split"] != "fit"
            or source["lock_sha256"] != replay.fixture._sha(directory/"lock.json")
            or source["mask_sha256"] != replay.fixture._sha(mask)
            or source["score"]["display_sha256"]["real"] != hashlib.sha256(real).hexdigest()):
        raise ValueError("Fit reference changed")
    mask = np.load(mask, mmap_mode="r", allow_pickle=False)
    hashes = {key: hashlib.sha256() for key in (*source["pair_sha256"], "noisy_display")}
    rows, column = [], {}
    agc = gain_trace(data)
    for raw, x, p in zip(ids, real, replay.stream("fit", data), strict=True):
        agc.append(raw, p["receiver_state"])
        for key, digest in hashes.items():
            digest.update(p[key])
        valid = (mask[raw] == 160).reshape(88, 4, 64, 4).sum((1, 3)) >= 2
        valid[:65] = False
        far = valid.repeat(4, 0).repeat(4, 1)
        row = layer_counts(p, far, display, 150)
        rows.append(dict(raw=raw, weak=bool((x >= 150).sum() < 64), real=int((x[far] >= 150).sum()), **row))
        if raw == 340:
            for start in range(276, 352, 16):
                region = np.zeros_like(far)
                region[start:start+16, 60:91] = True
                column[start] = dict(real=int((x[region] >= 100).sum()), **layer_counts(p, region, display, 100))
    expected = source["pair_sha256"] | {"noisy_display": source["score"]["display_sha256"]["sim"]}
    if {key: h.hexdigest() for key, h in hashes.items()} != expected:
        raise ValueError("Layer replay differs from the locked fit stream")
    replay.check_lock(directory, data)
    if agc.report() != source["diagnostics"]["agc"]:
        raise ValueError("Layer replay AGC differs from the locked fit stream")
    write(directory/"fit-layers.json", dict(sha256=expected, far_body_ge150=rows, column340_ge100=column))


def gain_trace(data):
    from acoustic_sim.agc import GainTrace
    return GainTrace(replay.profiles.receiver_values(data, "hf")["max_gain_db"])


def evaluate(directory, split, data):
    replay.check_lock(directory, data)
    tag, ids = replay.SPLITS[split]
    if len(ids) != {"fit": 541, "test": 175, "transfer": 2098}[split]:
        raise ValueError("Wrong split size")
    start = time.monotonic()
    sim = np.empty((len(ids), *ref.SHAPE), np.uint8)
    iq = np.empty(sim.shape, np.float32)
    digests = {k: hashlib.sha256() for k in ("clean_iq", "beam_iq", "clean_free", "clean_fixed")}
    clean = {}
    changed = 0
    agc = gain_trace(data)
    stream = replay.stream(split, data, directory)
    for j, (raw, ping) in enumerate(zip(ids, stream, strict=True)):
        agc.append(raw, ping["receiver_state"])
        for k, h in digests.items():
            if not np.isfinite(ping[k]).all():
                raise ValueError(f"Non-finite {k} at {raw}")
            h.update(ping[k])
        changed += int(np.count_nonzero(ping["clean_free"] != ping["clean_fixed"]))
        if split == "fit" and raw in PREVIEW:
            clean[raw] = ping["clean_free"].copy()
        sim[j] = ping["noisy_display"]
        iq[j] = abs(ping["beam_iq"])
        if j % 200 == 0:
            print(split, j, round(time.monotonic()-start, 1), flush=True)
    replay.check_lock(directory, data)
    records = [ref.read_play(ref.checked_path(replay.MAIN/f"真实数据/hit_server_{tag}/sonar/pair_{i:06d}.png"))
               for i in ids]
    real, gains = map(np.stack, zip(*records))
    del records
    if ref._fingerprints(real) & ref._fingerprints(sim):
        raise ValueError("Copied recording frame")
    if split == "fit" and hashlib.sha256(real).hexdigest() != json.loads(
            (directory/"fit-final.json").read_text())["display_sha256"]:
        raise ValueError("Fit recording changed")
    if split == "fit":
        preview(directory, ids, real, clean, sim)
    print(split, "scoring", flush=True)
    score = ref.score_split(real, sim, "cuda")
    print(split, "score", score["loss"], flush=True)
    if split == "fit" and (directory/"fit-search.json").exists():
        best = json.loads((directory/"fit-search.json").read_text())[0]["fit"]
        if score["display_sha256"] != best["sha256"]:
            raise ValueError("Locked fit replay differs from search winner")
    mask_path = ref.checked_path(replay.MAIN/f"environments/sim2real/tu160_sim2real/{tag}-sem.npy")
    mask = np.load(mask_path, mmap_mode="r", allow_pickle=False)
    indices = np.array(ids) - replay.IDS[tag].start
    # Evaluation only. The frozen target footprint is never passed to the renderer.
    valid = (mask[indices] == 160).reshape(len(ids), 88, 4, 64, 4).sum((2, 4)) >= 2
    result = dict(split=split, tag=tag, raw_ids=ids, score=score, differing_clean_dn=changed,
                  mask_sha256=replay.fixture._sha(mask_path), pair_sha256={k: h.hexdigest() for k, h in digests.items()},
                  iq=iq_shoulders(sim, iq))
    del iq
    if split != "fit":
        result["trajectory_sha256"] = replay.fixture._sha(
            replay.MAIN / f"environments/sim2real/tu160_sim2real/{tag}/trajectory.npz")
    result["fixture_sha256"] = replay.fixture._sha(replay.ROOT/f"configs/sim2real/{tag}_fixture.json")
    result["diagnostics"] = diagnostics(real, sim, gains, valid, ids)
    result["diagnostics"]["agc"] = agc.report()
    replay.check_lock(directory, data)
    result["lock_sha256"] = replay.fixture._sha(directory/"lock.json")
    write(directory/f"{split}.json", result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("lock", "layers", *replay.SPLITS))
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    run = ref.checked_path(args.directory)
    profiles, _ = replay.profiles.load()
    if args.action == "lock":
        lock(run, profiles)
    elif args.action == "layers":
        fit_layers(run, profiles)
    else:
        evaluate(run, args.action, profiles)
