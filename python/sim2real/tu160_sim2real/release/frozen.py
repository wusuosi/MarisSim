"""16x physical replay. The calibration always comes from Play 2 fit."""

from contextlib import closing, contextmanager
from dataclasses import replace
import hashlib
import json
from pathlib import Path

import acoustic_sim as ac
import numpy as np
from PIL import Image

from sim2real.tu160_sim2real.tracks import domain

from sim2real.tu160_sim2real.replay import granular

from sim2real.tu160_sim2real.replay import subdelay as replay
from sim2real.tu160_sim2real.tracks.trajectory import resets, track

ROOT = replay.base.ROOT
SPLITS = ("fit", "test", "transfer")
EXTRA = ("channel_iq", "gt_range_normal", "gt_semantic_instance", "gt_surface")
PROFILE = "e754c84aa649eab96a6af3dccf1bb2708f508549dba6cf26feb3efe8eaa2a9f0"


def setup():
    if domain.sha(granular.PLAN) != PROFILE:
        raise ValueError("The user-approved granular calibration has changed")
    return granular.setup(granular.load())


def inputs(split, frames=None):
    """Pin both the pre-existing extended fixture and its effective overrides."""
    if split not in SPLITS:
        raise ValueError("Unknown frozen split")
    base = replay.input_manifest(split, "extended", frames)
    files = {str(Path(k).relative_to(ROOT)): v for k, v in base.pop("files").items()}
    for path in (granular.PLAN, Path(granular.__file__), Path(__file__)):
        files[str(path.relative_to(ROOT))] = domain.sha(path)
    if files[str(granular.PLAN.relative_to(ROOT))] != PROFILE:
        raise ValueError("Unexpected calibration")
    coverage = domain.coverage(split, "extended", frames)
    if coverage["missing"]:
        raise ValueError("Incomplete particle coverage")
    # The plan uses numeric keys for wing sides. Normalize on the JSON boundary.
    return dict(schema="marissim.sonar.v15.granular.1", profile="granular", calibration="fit",
                split=split, domain="extended", binaries=base.pop("binaries"), files=files,
                coverage=coverage, extended_inputs=base, plan=json.loads(json.dumps(granular.load())))


@contextmanager
def sensor(desc):
    data, packets, cfg, adv, solid = setup()
    env = data["environment"]
    ssp = ac.AcousticSSPProfile([p["depth_m"] for p in env["ssp"]], [p["speed_mps"] for p in env["ssp"]],
                               env["temperature_c"], env["salinity_psu"], 0, env["sea_state"])
    with closing(ac.AcousticScene()) as scene:
        slots = replay.base.fixture_materials(scene, data, desc)
        solid.register(scene, slots, desc)
        scene.set_environment(ssp)
        replay.base.geometry(scene, desc, slots, prepare_mesh=solid.assign)
        with closing(ac.AcousticSensor(scene, cfg)) as device:
            device.set_advanced_physics(adv)

            def at(pose, t):
                cells = replay.medium_cells(data, packets, t, domain="extended")
                if any(np.linalg.norm(pose[:3, 3] - c.xyz_m) + cfg.range_max_m > c.radius_m for c in cells):
                    raise ValueError("Incomplete suspension coverage")
                ssp.medium = ac.AcousticMediumSnapshot(t, cells)
                scene.set_environment(ssp)
                return ac.AcousticPoseMotion(pose, timestamp_sec=t)

            yield device, at


def channels(row):
    state = row["receiver_state"]
    return {k: getattr(state, k) if k.endswith("_gain") else row[k] for k in replay.CHANNELS}


def hashes(arrays):
    return {k: hashlib.sha256(a.tobytes()).hexdigest() for k, a in arrays.items()}


def capture(directory, split):
    """One new directory, one full split. No real beam values or feedback."""
    directory = Path(directory)
    manifest = inputs(split)
    desc, ids, poses, times = track(split)
    if Path(ac.wrapper.get_lib()._name).resolve() != (replay.base.CORE / "build/libacoustic_core.so").resolve():
        raise ValueError("Wrong acoustic runtime")
    directory.mkdir(parents=True, exist_ok=False)
    (directory / "frames").mkdir()
    (directory / "input-manifest.json").write_text(json.dumps(manifest, indent=2, allow_nan=False))
    rows = []
    native, display = hashlib.sha256(), hashlib.sha256()
    with sensor(desc) as (dev, at):
        for i, pose, t, reset in zip(ids, poses, times, resets(ids), strict=True):
            row = dev.render_ping(at(pose, float(t)), clean=True, reset=reset)
            state = row["receiver_state"]
            count = 1 if reset else rows[-1]["next_ping"] + 1
            if (state.next_ping != count or state.seed != manifest["plan"]["reference"]["seed"]
                    or abs(state.timestamp_sec - t) > 1e-7):
                raise ValueError(f"Wrong ping state at {i}")
            arrays = channels(row) | {k: row[k] for k in EXTRA}
            if not all(np.isfinite(a).all() for a in arrays.values()):
                raise ValueError(f"Nonfinite native output at {i}")
            digests = hashes(arrays)
            for key in replay.CHANNELS:
                native.update(bytes.fromhex(digests[key]))
            display.update(row["noisy_display"].tobytes())
            frame = directory / "frames" / f"{i:04d}.npz"
            meta = dict(raw_id=i, time_s=float(t), seed=int(state.seed), next_ping=count, reset=reset)
            np.savez(frame, **arrays, **meta, pose=pose)
            Image.fromarray(row["noisy_display"][::-1]).save(directory / f"{i:04d}.png")
            rows.append(dict(**meta, sha256=digests, file_hash=domain.sha(frame)))
            if len(rows) % 100 == 0:
                print(split, len(rows), len(ids), i, flush=True)
    if manifest != inputs(split):
        raise ValueError("Inputs changed during frozen replay")
    result = dict(split=split, frames=len(rows), channels_sha256=native.hexdigest(),
                  display_sha256=display.hexdigest(), inputs_sha256=domain.sha(directory / "input-manifest.json"))
    if split == "fit":
        ref = manifest["plan"]["reference"]
        if any(result[k] != ref[k] for k in ("frames", "channels_sha256", "display_sha256")):
            raise ValueError("Calibration replay differs from the approved reference")
    (directory / "capture.json").write_text(json.dumps(dict(**result, rows=rows), indent=2, allow_nan=False))
    return result


def check_pair(directory, split):
    """Independently restore each clip's second ping and check the pre-noise fork."""
    desc, ids, poses, times = track(split)
    checked = []
    with sensor(desc) as (dev, at):
        for j, reset in enumerate(resets(ids)):
            if not reset:
                continue
            i = ids[j + 1]
            if i != ids[j] + 1:
                raise ValueError("Need two consecutive pings for a restore test")
            with np.load(Path(directory) / f"frames/{ids[j]:04d}.npz", allow_pickle=False) as prev:
                prior = ac.wrapper.AcousticReceiverState(int(prev["seed"]), int(prev["next_ping"]),
                                                        float(prev["time_s"]), prev["noisy_gain"], prev["free_gain"])
            pose = at(poses[j+1], float(times[j+1]))
            actual = dev.render_ping(pose, clean=True, restore=prior)
            with np.load(Path(directory) / f"frames/{i:04d}.npz", allow_pickle=False) as saved:
                fields = channels(actual) | {k: actual[k] for k in EXTRA}
                if hashes(fields) != hashes({k: saved[k] for k in fields}):
                    raise ValueError(f"Restore mismatch at {i}")
                cfg = dev._cfg
                dev.update_config(replace(cfg, receiver=replace(cfg.receiver, noise_rms=0)))
                silent = dev.render_ping(pose, clean=True, restore=prior)
                np.testing.assert_array_equal(silent["beam_iq"], saved["clean_iq"])
                np.testing.assert_array_equal(silent["clean_iq"], saved["clean_iq"])
                forced = dev.render_ping(pose, clean=True, restore=prior, forced_gain=saved["noisy_gain"])
                np.testing.assert_array_equal(forced["noisy_display"], saved["clean_fixed"])
                dev.update_config(cfg)
            checked.append(i)
    return checked
