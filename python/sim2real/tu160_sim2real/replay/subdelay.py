"""Reproduce the selected Play 2 development view with native AGC and noise."""

import argparse
import hashlib
import json
from contextlib import closing
from dataclasses import replace

import numpy as np
import yaml
from PIL import Image

from sim2real.tu160_sim2real.tracks import inputs as fixture
from sim2real.tu160_sim2real.replay import base
from marissim.sonar import config as profiles

PLAN = base.ROOT / "configs/sim2real/play2_16x.yaml"


def settings(domain="legacy"):
    if domain not in ("legacy", "extended"):
        raise ValueError("Unknown particle domain")
    plan = yaml.safe_load(PLAN.read_text())
    data, _ = profiles.load()
    divisor = plan["delay_divisor"]
    if type(divisor) is not int or not 1 <= divisor <= 16:
        raise ValueError("Invalid steering clock subdivision")
    data["tank"]["acquisition"]["delay_step_s"] /= divisor
    data["materials"]["materials"]["painted_plastic"]["beta"] = plan["paint_beta"]
    packets = []
    samples = set()
    for group in plan["particles"]:
        params = group.copy()
        count = params.pop("count")
        if type(count) is not int or not 1 <= count <= 8:
            raise ValueError("Invalid Play 2 packet count")
        data["tank"]["suspension"] = params
        profiles.validate(data)
        samples.add(profiles.samples(params))
        packets.extend([params] * count)
    if len(samples) != 1 or not packets:
        raise ValueError("Expected equal nonempty particle budgets")
    if domain == "extended":
        extension = yaml.safe_load((PLAN.parent / "play2_16x_extended.yaml").read_text())
        fast, *slow = packets
        count = extension["fast_subgroups"]
        if (extension["base"] != PLAN.name or extension["kind"] != "sediment"
                or fast["kind"] != "sediment" or count != 16):
            raise ValueError("Extension is defined only for the frozen sediment profile")
        expanded = fast | {"support_m": extension["support_m"], "number_m3": extension["number_m3"]}
        if not (np.isclose(expanded["support_m"]**3, fast["support_m"]**3*count)
                and expanded["number_m3"]*count == fast["number_m3"]):
            raise ValueError("Extension changed volume or density budget")
        packets = [expanded.copy() for _ in range(count)] + [q.copy() for q in slow]
        for q in packets:
            profiles.validate(data | {"tank": data["tank"] | {"suspension": q}})
        if {profiles.samples(q) for q in packets} != samples:
            raise ValueError("Extension changed per-packet sample budget")
    data["tank"]["suspension"] = packets[0]
    return data, plan["fixture"] | {"optical": plan["optical"]}, packets


from sim2real.tu160_sim2real.tracks.trajectory import timeline, track


def packet_keys(domain="legacy"):
    if domain == "legacy":
        return list(range(1, 10))
    if domain != "extended":
        raise ValueError("Unknown particle domain")
    extension = yaml.safe_load((PLAN.parent / "play2_16x_extended.yaml").read_text())
    keys = extension["packet_keys"] + list(range(2, 10))
    if len(keys) != 24 or len(set(keys)) != 24 or any(type(k) is not int or not 1 <= k < 2**32 for k in keys):
        raise ValueError("Expected 24 unique positive packet keys")
    return keys


def medium_snapshot(time_s, *, domain="legacy"):
    """Shared native medium for replay and UE input export, without loading a GPU."""
    import acoustic_sim as ac
    data, _, packets = settings(domain)
    return ac.AcousticMediumSnapshot(float(time_s), medium_cells(data, packets, time_s, domain=domain))


def medium_cells(data, packets, time_s, *, domain="legacy"):
    """Create advected packet cells with stable keys for UE and offline replay."""
    return [replace(profiles.suspension(data | {"tank": data["tank"] | {"suspension": q}}),
                    packet_key=key,
                    xyz_m=(0, 0, q["center_z_m"] + (float(time_s)-q["epoch_s"])*q["speed_z_mps"]))
            for key, q in zip(packet_keys(domain), packets, strict=True)]


def render(frames=None, *, split="fit", domain="legacy"):
    import acoustic_sim as ac
    from sim2real.tu160_sim2real.geometry.surfaces import Fixture
    ids, wanted = timeline(frames, split)
    desc, ids, poses, times = track(split, frames)
    data, params, packets = settings(domain)
    cfg, adv = base.sensor(data)
    flags = ac.AcousticOutputFlags
    cfg = replace(cfg, output_mask=cfg.output_mask | flags.CHANNEL_IQ
                  | flags.GT_RANGE_NORMAL | flags.GT_SEMANTIC_INSTANCE)
    solid = Fixture(data, params, cfg.random_seed)
    env = data["environment"]
    ssp = ac.AcousticSSPProfile(
        [p["depth_m"] for p in env["ssp"]],
        [p["speed_mps"] for p in env["ssp"]],
        env["temperature_c"],
        env["salinity_psu"],
        0,
        env["sea_state"],
    )
    with closing(ac.AcousticScene()) as scene:
        slots = base.fixture_materials(scene, data, desc)
        solid.register(scene, slots, desc)
        scene.set_environment(ssp)
        base.geometry(scene, desc, slots, prepare_mesh=solid.assign)
        with closing(ac.AcousticSensor(scene, cfg)) as dev:
            dev.set_advanced_physics(adv)
            for j, (i, pose, t) in enumerate(zip(ids, poses, times, strict=True)):
                t = float(t)
                snapshot = ac.AcousticMediumSnapshot(t, medium_cells(data, packets, t, domain=domain))
                for q in packets:
                    z = q["center_z_m"] + (t-q["epoch_s"])*q["speed_z_mps"]
                    if np.linalg.norm(pose[:3, 3]-(0, 0, z)) + cfg.range_max_m > q["support_m"]:
                        raise ValueError("Incomplete suspension coverage")
                ssp.medium = snapshot
                scene.set_environment(ssp)
                row = dev.render_ping(
                    ac.AcousticPoseMotion(pose, timestamp_sec=t),
                    clean=True,
                    reset=j == 0 or ids[j - 1] + 1 != i,
                )
                if i in wanted:
                    yield i, row


def input_manifest(split="fit", domain="legacy", frames=None):
    from sim2real.tu160_sim2real.tracks.domain import input_manifest as build
    return build(split, domain, frames)


CHANNELS = ("clean_free", "noisy_display", "clean_iq", "beam_iq", "free_gain",
            "noisy_gain", "response", "clean_fixed")


def main():
    from sim2real.tu160_sim2real.tracks.domain import coverage
    from sim2real.tu160_sim2real.tracks.trajectory import resets
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name", help="New directory name under outputs/runs")
    parser.add_argument("--frames", type=int, nargs="+")
    parser.add_argument("--split", choices=("fit", "test", "transfer"), default="fit")
    parser.add_argument("--domain", choices=("legacy", "extended"), default="legacy")
    parser.add_argument("--representatives", type=int, nargs="+", help="Full NPZ raw IDs; default first/middle/last output")
    parser.add_argument("--coverage-only", action="store_true", help="CPU check; no native scene or sensor")
    args = parser.parse_args()
    if not args.name.isascii() or not args.name.replace("-", "").replace("_", "").isalnum():
        parser.error("Use letters, numbers, underscores and hyphens")
    ids, wanted = timeline(args.frames, args.split)
    selected = sorted(wanted)
    representatives = set(args.representatives if args.representatives is not None
                          else [selected[0], selected[len(selected)//2], selected[-1]])
    if not representatives.issubset(wanted):
        parser.error("Representatives must be requested output IDs")
    report = coverage(args.split, args.domain, args.frames)
    out = base.ROOT / "outputs/runs" / args.name
    out.mkdir(parents=True, exist_ok=False)
    (out / "coverage.json").write_text(json.dumps(report, indent=2))
    if args.coverage_only:
        print(json.dumps(report, indent=2))
        return
    if report["missing"]:
        raise ValueError("Incomplete domain; see coverage.json")
    manifest = input_manifest(args.split, args.domain, args.frames)
    (out / "input-manifest.json").write_text(json.dumps(manifest, indent=2, allow_nan=False))
    _, _, poses, times = track(args.split, args.frames)
    meta = {i: (pose, float(t), reset) for i, pose, t, reset in zip(ids, poses, times, resets(ids), strict=True)}
    hashes, rows, states = {}, [], []
    # Render all warm-up IDs too, retaining the real previous gain state for NPZ replay.
    previous = None
    for i, row in render(ids, split=args.split, domain=args.domain):
        pose, t, reset = meta[i]
        if reset:
            previous = None
        state = row["receiver_state"]
        if int(state.next_ping) != (1 if reset else previous["next_ping"]+1):
            raise ValueError("Receiver history diverged from frozen contiguous track")
        current = {key: np.array(getattr(state, key), copy=True) for key in ("free_gain", "noisy_gain")}
        current.update(next_ping=int(state.next_ping), seed=int(state.seed))
        states.append(dict(raw_id=i, time_s=t, reset=reset, **current))
        if i in wanted:
            Image.fromarray(row["noisy_display"][::-1]).save(out / f"{i:04d}.png")
            hashes[i] = {}
            for key in CHANNELS:
                value = getattr(state, key) if key.endswith("_gain") else row[key]
                if not np.isfinite(value).all():
                    raise ValueError(f"Nonfinite output: {i} {key}")
                hashes[i][key] = hashlib.sha256(value.tobytes()).hexdigest()
            rows.append(dict(raw_id=i, time_s=t, reset=reset, pose=pose.tolist(),
                             next_ping=current["next_ping"], seed=current["seed"], sha256=hashes[i]))
            if i in representatives:
                save = {k: v for k, v in row.items() if isinstance(v, np.ndarray)}
                save.update(pose=pose, time_s=t, reset=reset, **current)
                if previous is not None:
                    save.update({"previous_"+k: v for k, v in previous.items()})
                np.savez_compressed(out / f"pair-{i:04d}.npz", **save)
            if len(hashes) % 25 == 0:
                print(args.split, len(hashes), len(wanted), i, flush=True)
        previous = current
    if set(hashes) != wanted:
        raise ValueError("Incomplete render")
    if manifest != input_manifest(args.split, args.domain, args.frames):
        raise ValueError("Inputs changed during rendering")
    np.savez_compressed(out / "receiver-states.npz",
                        **{k: np.asarray([state[k] for state in states]) for k in states[0]})
    (out / "hashes.json").write_text(json.dumps(hashes, indent=2))
    (out / "capture.json").write_text(json.dumps(dict(status="COMPLETE", rows=rows, advanced_ids=list(ids),
                                                     representatives=sorted(representatives)), indent=2, allow_nan=False))
    print(out)


if __name__ == "__main__":
    main()
