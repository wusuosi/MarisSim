"""Offline strict comparison of two legacy fixture capture.py runs.

B1/B2 and A1/A2 are before/after repeats. Compare both within-version
pairs and all four cross-version pairs. No per-frame shifts or tolerances.
Exit 0 PASS, 1 FAIL (repeatable change), 2 INCONCLUSIVE (including jitter).
"""

import argparse
import csv
import json
import re
from contextlib import ExitStack
from pathlib import Path
from zipfile import BadZipFile

import numpy as np

IDS = {"play2": np.arange(716), "play5": np.arange(4, 2102)}
GRID = (352, 256)
RUNS = ("B1", "B2", "A1", "A2")
PAIRS = ((0, 1), (2, 3), (0, 2), (0, 3), (1, 2), (1, 3))
METRICS = ("echo_iou", "foreground_cosine", "echo_real_p50_mm", "echo_sim_p50_mm")
BINARY = (
    "acoustic_core/build/libacoustic_core.so",
    "acoustic_core/build/optix_acoustic_trace.ptx",
    "runtime/target/release/libmaris_runtime.so",
    "unreal/Plugins/MarisSimCore/Binaries/Linux/libUnrealEditor-MarisSimCore.so",
    "unreal/Plugins/UEAcousticBridge/Binaries/Linux/libUnrealEditor-UEAcousticBridge.so",
)
REPLAY_CODE = (
    "python/marissim/sonar/replay_base.py",
    "python/marissim/sonar/recording.py",
    "python/marissim/env.py",
)
LAB = "unreal/Plugins/MarisAssets_Common/Content/"
MAPS = "unreal/Plugins/MarisEnv_Tu160Sim2Real/Content/Maps/"


def require(ok, what):
    if not ok:
        raise ValueError(what)


def read(path):
    return json.loads(path.read_text())


def inventory(root):
    inv = read(root / "inputs.json")
    hashes = inv["sha256"]
    require(inv["frames"] == {k: len(v) for k, v in IDS.items()}, f"{root}: coverage")
    required = [
        *BINARY,
        *REPLAY_CODE,
        "configs/sim2real/play_rig.json",
        "configs/sim2real/lab_bindings.json",
        LAB + "Materials/LabPool6x3/M_Dark.uasset",
        *(
            f"unreal/Plugins/UEAcousticBridge/Content/PhysicalMaterials/PM_{m}.uasset"
            for m in ("Concrete", "Steel", "Rubber")
        ),
    ]
    for tag in IDS:
        required.extend(
            [
                MAPS + f"L_{tag.capitalize()}OpticalFixture.umap",
                f"configs/sim2real/{tag}_fixture.json",
                f"configs/sim2real/{tag}_camera.csv",
                f"真实数据/hit_server_{tag}/synchronization_matches.csv",
            ]
        )
    for key in required:
        require(key in hashes, f"{root}: missing {key}")
    for key, value in hashes.items():
        require(re.fullmatch("[0-9a-f]{64}", value), f"{root}: invalid hash {key}")
    sessions = read(root / "complete.json")
    require(set(sessions) == {f"{tag}/{i}" for tag in IDS for i in (1, 2)}, f"{root}: sessions")
    for subdir, session in sessions.items():
        tag = subdir.split("/")[0]
        log = (root / subdir / "runtime.log").read_text(errors="replace")
        _, marker, tail = log.rpartition("MarisSim IPC server ready in ")
        require(
            session
            and marker
            and tail.splitlines()[0].strip()
            == f"L_{tag.capitalize()}OpticalFixture (session={session}).",
            f"{root}/{subdir}: wrong session or map",
        )
        require(
            "RenderPing failed" not in tail
            and "Failed to compile Material " not in log
            and "Applied acoustic profile to sonar, frequency 2100000 Hz, elevation parameter 36.000 deg, sidelobe strength 1.0000"
            in tail,
            f"{root}/{subdir}: failed ping, material or missing profile",
        )
    return inv, sessions


def visual(key):
    return (
        key in ("configs/sim2real/lab_bindings.json", "unreal/Config/DefaultEngine.ini")
        or key.startswith(MAPS)
        or (
            key.startswith((LAB + "Materials/LabPool6x3/", LAB + "Textures/LabPool6x3/"))
            and not key.endswith("/M_Dark.uasset")
        )
    )


def metadata(folder, z, tag, arm, shared):
    params = read(folder / "parameters.json")
    ids = IDS[tag]
    mask = ids // 35 % 4 == 3 if tag == "play2" else np.ones(len(ids), bool)
    require(
        params["scene"]["recording"] == tag
        and params["scene"]["map"]
        == f"/MarisEnv_Tu160Sim2Real/Maps/L_{tag.capitalize()}OpticalFixture",
        f"{folder}: wrong scene",
    )
    sensor = params.pop("sensor")
    require(
        sensor["id"] == arm
        and (sensor["range_bins"], sensor["azimuth_bins"]) == GRID
        and sensor["output_gt"]
        and sensor["output_decomp"],
        f"{folder}: wrong sensor",
    )
    require(
        params["step"] == 1 and params["selection"] == list(range(len(ids))),
        f"{folder}: subsampling",
    )
    for key, value in (("shared", params), (arm, sensor)):
        require(shared.setdefault(key, value) == value, f"{folder}: {key} parameters changed")
    require(
        np.array_equal(z["raw_id"], ids) and np.array_equal(z["test"], mask),
        f"{folder}: raw IDs or split changed",
    )
    for key, shape in (
        ("camera_s", ()),
        ("sonar_s", ()),
        ("seq", ()),
        ("telemetry", (7,)),
        ("T_pool_from_sensor", (4, 4)),
    ):
        data = z[key]
        require(
            data.shape == (len(ids), *shape)
            and np.isfinite(data).all()
            and (shape or (np.diff(data) > 0).all())
            and np.array_equal(shared.setdefault(key, data), data),
            f"{folder}: {key} mismatch",
        )
    with (folder / "frames.csv").open(newline="") as f:
        rows = list(csv.DictReader(f))
    require([int(r["raw_id"]) for r in rows] == ids.tolist(), f"{folder}: score IDs")
    scores = np.array([[float(r[k]) for k in METRICS] for r in rows])
    require(np.isfinite(scores).all(), f"{folder}: invalid scores")
    return scores


def differences(planes, labels=False):
    """Per-frame changed count, mean absolute error and maximum. Never subtract uint IDs."""
    shape = planes[0].shape
    require(
        all(
            v.shape == shape
            and v.dtype == (np.uint16 if labels else np.float16)
            and np.isfinite(v).all()
            for v in planes
        ),
        "bad capture plane",
    )
    out = np.empty((len(PAIRS), shape[0], 3))
    stable_changed = 0
    for start in range(0, shape[0], 32):
        s = slice(start, start + 32)
        # Convert half precision only once per block. Check equality at the saved precision.
        block = [v[s] if labels else v[s].astype(np.float32) for v in planes]
        b1, b2, a1, a2 = block
        stable_changed += np.count_nonzero((b1 == b2) & (a1 == a2) & (b1 != a1))
        for n, (i, j) in enumerate(PAIRS):
            a, b = block[i], block[j]
            if labels:
                delta = a != b
            else:
                delta = np.subtract(a, b, dtype=np.float32)
                np.abs(delta, out=delta)
            out[n, s, 0] = np.count_nonzero(delta, axis=(1, 2))
            out[n, s, 1] = delta.mean(axis=(1, 2), dtype=np.float64)
            out[n, s, 2] = delta.max(axis=(1, 2))
    return out, int(stable_changed)


def verdict(values):
    """Raw equality is separate from any attribution to the visual change."""
    if not np.any(values):
        return "PASS"
    if not np.any(values[:2]):
        return "FAIL"
    return "INCONCLUSIVE"


def combine(results):
    if "FAIL" in results:
        return "FAIL"
    return "PASS" if set(results) == {"PASS"} else "INCONCLUSIVE"


def compare_arm(paths, tag, arm, shared, writer):
    ids = IDS[tag]
    with ExitStack() as stack:
        archives = [
            stack.enter_context(np.load(p / "replay.npz", allow_pickle=False)) for p in paths
        ]
        scores = [metadata(p, z, tag, arm, shared) for p, z in zip(paths, archives, strict=True)]
        fields, stable = {}, {}
        for key in ("semantic", "polar", "direct"):
            planes = [z[key] for z in archives]
            require(planes[0].shape == (len(ids), *GRID), f"{tag}/{arm}: {key} shape")
            if key == "polar":
                require(all(p.any() for p in planes), f"{tag}/{arm}: empty polar")
            fields[key], stable[key] = differences(planes, key == "semantic")
            del planes
    signed = np.array([scores[j] - scores[i] for i, j in PAIRS])
    checks = {k: verdict(v[:, :, 0]) for k, v in fields.items()}
    checks.update({k: verdict(signed[:, :, i]) for i, k in enumerate(METRICS)})
    pairs = {}
    for n, (i, j) in enumerate(PAIRS):
        name = f"{RUNS[i]}-{RUNS[j]}"
        row = {}
        for key, all_diffs in fields.items():
            counts, means, maxima = all_diffs[n].T
            row[key] = {
                "changed_cells": int(counts.sum()),
                "changed_frames": int(np.count_nonzero(counts)),
                "fraction": float(counts.sum() / (len(ids) * np.prod(GRID))),
            }
            if key != "semantic":
                row[key].update(
                    mae=float(means.mean()),
                    max_abs=float(maxima.max()),
                    worst_raw_id=int(ids[maxima.argmax()]) if maxima.any() else None,
                )
        for k, metric in enumerate(METRICS):
            delta = signed[n, :, k]
            row[metric] = {
                "mean_delta": float(delta.mean()),
                "max_abs": float(abs(delta).max()),
                "changed_frames": int(np.count_nonzero(delta)),
            }
        pairs[name] = row
        for m, frame in enumerate(ids):
            writer.writerow(
                [
                    tag,
                    arm,
                    name,
                    frame,
                    int(fields["semantic"][n, m, 0]),
                    *fields["polar"][n, m],
                    *fields["direct"][n, m],
                    *signed[n, m],
                ]
            )
    # With only two repeats, a locally stable difference is diagnostic, not a variance bound.
    return {
        "verdict": combine(checks.values()),
        "fields": checks,
        "cells_equal_within_each_version_but_different_across": stable,
        "pairs": pairs,
    }


def run(before, after, out):
    out.mkdir(parents=True, exist_ok=False)
    report = {
        "verdict": "INCONCLUSIVE",
        "strict_equal": None,
        "before": str(before.resolve()),
        "after": str(after.resolve()),
        "policy": "B=before, A=after. All pairs identical: PASS. Deterministic change in a field: FAIL. Other nonzero or invalid input: INCONCLUSIVE.",
        "channels": {},
    }
    try:
        first, s1 = inventory(before)
        last, s2 = inventory(after)
        require(len(set(s1.values()) | set(s2.values())) == 8, "sessions reused")
        a, b = first["sha256"], last["sha256"]
        changes = sorted(k for k in a.keys() | b.keys() if a.get(k) != b.get(k))
        report.update(
            changed_inputs=changes,
            binaries={k: a[k] for k in BINARY},
            sessions=[s1, s2],
            heads=[first["head"], last["head"]],
        )
        protected = [k for k in changes if not visual(k)]
        require(not protected, f"nonvisual inputs changed: {protected}")
        require(changes, "no visual change recorded")
        with (out / "frames.csv").open("x", newline="") as f:
            writer = csv.writer(f)
            writer.writerow(
                [
                    "tag",
                    "arm",
                    "pair",
                    "raw_id",
                    "semantic_changed",
                    "polar_changed",
                    "polar_mae",
                    "polar_max",
                    "direct_changed",
                    "direct_mae",
                    "direct_max",
                    *["delta_" + key for key in METRICS],
                ]
            )
            for tag in IDS:
                shared = {}
                for arm in ("sonar", "reference"):
                    paths = [
                        p / tag / str(i) / ("reference" if arm == "reference" else "")
                        for p in (before, after)
                        for i in (1, 2)
                    ]
                    report["channels"][f"{tag}/{arm}"] = compare_arm(
                        paths, tag, arm, shared, writer
                    )
        report["verdict"] = combine([v["verdict"] for v in report["channels"].values()])
        report["strict_equal"] = report["verdict"] == "PASS"
    except (OSError, ValueError, TypeError, KeyError, IndexError, EOFError, BadZipFile) as e:
        report["error"] = str(e)
    (out / "report.json").write_text(
        json.dumps(report, ensure_ascii=False, indent=2, allow_nan=False) + "\n"
    )
    return report


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for key in ("before_run", "after_run", "new_outdir"):
        cli.add_argument(key, type=Path)
    args = cli.parse_args()
    result = run(args.before_run, args.after_run, args.new_outdir)
    print(result["verdict"], result.get("error", ""), args.new_outdir / "report.json")
    raise SystemExit({"PASS": 0, "FAIL": 1, "INCONCLUSIVE": 2}[result["verdict"]])
