#!/usr/bin/env python3
"""Replay the approved 16x granular development reference on Play 2 fit."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import sys

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from marissim.sonar.paths import CORE

sys.path.insert(0, str(CORE / "bindings/python"))
os.environ["ACOUSTIC_CORE_LIB"] = str(CORE / "build/libacoustic_core.so")
os.environ["ACOUSTIC_PTX_PATH"] = str(CORE / "build/optix_acoustic_trace.ptx")
from sim2real.tu160_sim2real.replay import granular
from sim2real.tu160_sim2real.replay import subdelay as replay
from sim2real.tu160_sim2real.tracks.domain import sha
from sim2real.tu160_sim2real.tracks.trajectory import resets


def manifest(plan, frames):
    original = replay.input_manifest("fit", plan["domain"], frames)
    return dict(schema="marissim.16x.granular.v1", baseline=plan, base_inputs=original,
                files={str(p.relative_to(ROOT)): sha(p) for p in
                       (granular.PLAN, Path(granular.__file__), Path(__file__).resolve())})


def compare_original(source, record, expected, pose, row):
    raw = record["raw_id"]
    if record != {k: expected[k] for k in record}:
        raise ValueError(f"Original capture mismatch at {raw}")
    packet = source / f"frames/{raw:04d}.npz"
    if sha(packet) != expected["file_hash"]:
        raise ValueError(f"Changed reference packet at {raw}")
    with np.load(packet, allow_pickle=False) as data:
        for key in ("channel_iq", "gt_surface", "gt_range_normal", "gt_semantic_instance"):
            if not np.array_equal(data[key], row[key]):
                raise ValueError(f"Original {key} mismatch at {raw}")
        if not np.array_equal(data["pose"], pose):
            raise ValueError(f"Original pose mismatch at {raw}")
    with Image.open(source / f"{raw:04d}.png") as image:
        if not np.array_equal(np.asarray(image)[::-1], row["noisy_display"]):
            raise ValueError(f"Original PNG mismatch at {raw}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name", help="New run name in outputs/runs")
    parser.add_argument("--frames", type=int, nargs="+", help="Play 2 fit raw IDs, with automatic warm-up")
    parser.add_argument("--compare-original", action="store_true",
                        help="Also compare each ping to the original local NPZ, PNG and receipt")
    args = parser.parse_args()
    if not args.name.isascii() or not args.name.replace("-", "").replace("_", "").isalnum():
        parser.error("Use letters, numbers, underscores and hyphens")
    plan = granular.load()
    ref = plan["reference"]
    full, _ = replay.timeline()
    if len(full) != ref["frames"] or [i for i, reset in zip(full, resets(full)) if reset] != ref["reset_ids"]:
        raise ValueError("Play 2 fit partition changed")
    ids, wanted = replay.timeline(args.frames)
    _, _, poses, times = replay.track("fit", args.frames)
    inputs = manifest(plan, args.frames)
    source = ROOT / "outputs/runs" / ref["run"] / plan["name"]
    if args.compare_original:
        if sha(source / "capture.json") != ref["capture_sha256"] or sha(source / "locked.yaml") != ref["lock_sha256"]:
            raise ValueError("Original capture or calibration lock changed")
        reference = json.loads((source / "capture.json").read_text())["rows"]
        if [r["raw_id"] for r in reference] != list(full):
            raise ValueError("Reference frame order changed")
        expected = {r["raw_id"]: r for r in reference}

    out = ROOT / "outputs/runs" / args.name
    out.mkdir(parents=True, exist_ok=False)
    (out / "input-manifest.json").write_text(json.dumps(inputs, indent=2, allow_nan=False))
    rows = []
    display = hashlib.sha256()
    channels = hashlib.sha256()
    # Include warm-up pings in state and digest checks, save only the requested PNGs.
    stream = granular.render(ids, plan=plan)
    for (i, row), raw, pose, t, reset in zip(stream, ids, poses, times, resets(ids), strict=True):
        state = row["receiver_state"]
        count = 1 if reset else rows[-1]["next_ping"] + 1
        if (i != raw or state.seed != ref["seed"] or state.next_ping != count
                or abs(state.timestamp_sec - t) > 1e-7):
            raise ValueError(f"Wrong frame or receiver history at {raw}")
        hashes = {}
        for key in replay.CHANNELS:
            array = getattr(state, key) if key.endswith("_gain") else row[key]
            if not np.isfinite(array).all():
                raise ValueError(f"Nonfinite {key} at {raw}")
            digest = hashlib.sha256(array.tobytes())
            hashes[key] = digest.hexdigest()
            channels.update(digest.digest())
        display.update(row["noisy_display"].tobytes())
        record = dict(raw_id=i, sha256=hashes, seed=int(state.seed), next_ping=count, time_s=float(t), reset=reset)
        if args.compare_original:
            compare_original(source, record, expected[i], pose, row)
        rows.append(record)
        if i in wanted:
            Image.fromarray(row["noisy_display"][::-1]).save(out / f"{i:04d}.png")
        if len(rows) % 50 == 0:
            print(f"granular {len(rows)}/{len(ids)}", flush=True)

    if inputs != manifest(granular.load(), args.frames):
        raise ValueError("Inputs changed during replay")
    digests = dict(channels_sha256=channels.hexdigest(), display_sha256=display.hexdigest())
    if ids == full and any(ref[k] != v for k, v in digests.items()):
        raise ValueError("Full native replay differs from the approved capture")
    summary = dict(profile=plan["name"], split="fit", rendered=len(rows), saved=len(wanted),
                   full_match=True if ids == full else None, compared_original=args.compare_original, **digests)
    (out / "capture.json").write_text(json.dumps(dict(**summary, rows=rows, saved_ids=sorted(wanted)),
                                                  indent=2, allow_nan=False))
    print(json.dumps(summary), out)


if __name__ == "__main__":
    main()
