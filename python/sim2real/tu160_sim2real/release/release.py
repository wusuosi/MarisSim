"""Validate the Frozen Tu-160 replay against immutable inputs, raw IDs and native bytes."""
import hashlib
import json
from pathlib import Path

import numpy as np
from PIL import Image

from sim2real.tu160_sim2real.release import frozen

from sim2real.tu160_sim2real.replay import subdelay as replay
from sim2real.tu160_sim2real.tracks.domain import sha
from sim2real.tu160_sim2real.tracks.trajectory import resets, track


CONFIG = frozen.ROOT / "configs/sim2real/tu160.json"
GRID = (352, 256)
LAYOUT = {
    "noisy_display": ("u1", GRID),
    "clean_fixed": ("u1", GRID),
    "clean_free": ("u1", GRID),
    "clean_iq": ("<c8", GRID),
    "beam_iq": ("<c8", GRID),
    "noisy_gain": ("<f4", (352,)),
    "free_gain": ("<f4", (352,)),
    "response": ("<f4", (352,)),
    "channel_iq": ("<c8", (160, 352)),
    "gt_range_normal": ("<f4", (*GRID, 4)),
    "gt_semantic_instance": ("<u4", (*GRID, 2)),
    "gt_surface": ("<f4", (*GRID, 4)),
}


def descriptor():
    data = json.loads(CONFIG.read_text())
    if (data["schema"] != "marissim.sonar.freeze.v1" or data["version"] != "v15"
            or data["status"] != "FROZEN_USER_DESIGNATED" or data["profile_sha256"] != frozen.PROFILE
            or data["profile"] != str(frozen.granular.PLAN.relative_to(frozen.ROOT))
            or set(data["splits"]) != set(frozen.SPLITS)):
        raise ValueError("Unexpected Tu-160 release descriptor")
    return data


def digest(obj):
    return hashlib.sha256(json.dumps(obj, sort_keys=True, allow_nan=False).encode()).hexdigest()


def verify_inputs(split, expected):
    actual = frozen.inputs(split)
    if digest(actual) != expected["input_lock"]:
        raise ValueError(f"{split}: changed source, calibration, geometry, track or acoustic build")
    return actual


def verify_inventory(folder, expected):
    """Read the complete inventory, including UE data and review receipts, without following links."""
    index = folder / "SHA256SUMS"
    if folder.resolve() != folder or index.is_symlink() or sha(index) != expected:
        raise ValueError("Changed package or inventory")
    entries = {}
    for line in index.read_text().splitlines():
        checksum, name = line.split("  ", 1)
        if name in entries or not name:
            raise ValueError("Invalid inventory")
        entries[name] = checksum
    actual = set()
    for path in folder.rglob("*"):
        if path.is_symlink():
            raise ValueError(f"Redirected package entry: {path}")
        if path == index or path.is_dir():
            continue
        name = path.relative_to(folder).as_posix()
        if (not path.is_file() or path.stat().st_nlink != 1 or name not in entries
                or sha(path) != entries[name]):
            raise ValueError(f"Unexpected or modified package file: {name}")
        actual.add(name)
    if not actual or actual != entries.keys():
        raise ValueError("Incomplete inventory")
    return len(entries)


def verify_packet(folder, row, pose, meta):
    raw = meta["raw_id"]
    path = folder / f"frames/{raw:04d}.npz"
    keys = (*replay.CHANNELS, *frozen.EXTRA)
    if any(row[k] != v for k, v in meta.items()) or sha(path) != row["file_hash"]:
        raise ValueError(f"Incorrect ping record or packet at {raw}")
    with np.load(path, allow_pickle=False) as obj:
        if (set(obj.files) != {*keys, *meta, "pose"} or not np.array_equal(obj["pose"], pose)
                or any(obj[k].shape or obj[k].item() != v for k, v in meta.items())):
            raise ValueError(f"Wrong history, fields or pose at {raw}")
        arrays = {k: obj[k] for k in keys}
    if any(arrays[k].shape != shape or arrays[k].dtype != np.dtype(dtype)
           for k, (dtype, shape) in LAYOUT.items()):
        raise ValueError(f"Wrong native array layout at {raw}")
    if not all(np.isfinite(v).all() for v in arrays.values()) or frozen.hashes(arrays) != row["sha256"]:
        raise ValueError(f"Changed native arrays at {raw}")
    with Image.open(folder / f"{raw:04d}.png") as image:
        if image.mode != "L" or not np.array_equal(np.asarray(image)[::-1], arrays["noisy_display"]):
            raise ValueError(f"Display and native data differ at {raw}")
    return arrays["noisy_display"]


def verify_capture(folder, split, inputs, expected):
    """A re-render may use another ZIP writer. Compare the arrays, not its container bytes."""
    folder = Path(folder)
    manifest = folder / "input-manifest.json"
    record = json.loads((folder / "capture.json").read_text())
    _, ids, poses, times = track(split)
    if (json.loads(manifest.read_text()) != inputs or record["inputs_sha256"] != sha(manifest)
            or record["split"] != split or record["frames"] != len(ids)
            or len(ids) != expected["frames"] or len(record["rows"]) != len(ids)):
        raise ValueError(f"{split}: incomplete capture or changed manifest")
    native, display, extra = hashlib.sha256(), hashlib.sha256(), hashlib.sha256()
    count = 0
    starts = []
    frame_names = {f"{i:04d}" for i in ids}
    if ({p.stem for p in (folder / "frames").glob("*.npz")} != frame_names
            or {p.stem for p in folder.glob("*.png")} != frame_names):
        raise ValueError(f"{split}: missing or unexpected frame files")
    for raw, pose, t, reset, row in zip(ids, poses, times, resets(ids), record["rows"], strict=True):
        count = 1 if reset else count + 1
        if reset:
            starts.append(raw)
        meta = dict(raw_id=raw, time_s=float(t), seed=inputs["plan"]["reference"]["seed"],
                    next_ping=count, reset=reset)
        display.update(verify_packet(folder, row, pose, meta).tobytes())
        for name in replay.CHANNELS:
            native.update(bytes.fromhex(row["sha256"][name]))
        for name in frozen.EXTRA:
            extra.update(bytes.fromhex(row["sha256"][name]))
    actual = dict(channels_sha256=native.hexdigest(), display_sha256=display.hexdigest(),
                  extra_sha256=extra.hexdigest(), reset_ids=starts)
    if (any(v != expected[k] for k, v in actual.items())
            or any(actual[k] != record[k] for k in ("channels_sha256", "display_sha256"))):
        raise ValueError(f"{split}: frozen channels, ground truth, display or history changed")
    return actual


def verify_control(control, expected):
    if control["controlled_raw_ids"] != [i + 1 for i in expected["reset_ids"]] or control["controls"] != [
        "restore", "noise_off", "forced_gain"
    ]:
        raise ValueError("Incomplete receiver controls")
