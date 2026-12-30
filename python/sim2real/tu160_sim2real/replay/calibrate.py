"""Fit-only hierarchical identification. All scored displays come from native GPU pings."""
import argparse
from contextlib import closing
import hashlib
import json
import sys

import numpy as np

from sim2real.tu160_sim2real.replay import base as replay
from marissim.eval import metrics
from marissim.sonar.config import PLAN, configure, plan


def fit_truth():
    f = replay.fixture
    frames = f.assert_fit_only_frames(*replay.SPLITS["fit"])
    if tuple(i for _, i in frames) != f.FIT_IDS or len(frames) != 541:
        raise ValueError("Expected all 541 Play 2 fit pings")
    return np.rint(f.load_truth(frames)*255).astype(np.uint8)


def noise_reference(data):
    """Absolute pressure gauge for the same array, bandwidth, R1 and range grid.

    Place the only mesh outside the listening interval. Never estimate a floor
    from the late gates of a tank containing real returns.
    """
    import acoustic_sim as ac
    from acoustic_sim.scenes import make_box_mesh
    cfg, adv = replay.sensor(data)
    with closing(ac.AcousticScene()) as scene:
        scene.set_environment(ac.AcousticSSPProfile([0], [1500], turbidity_backscatter=0, sea_state=0))
        slot = replay.profiles.register_materials(scene, data)["concrete"]
        scene.upsert_mesh(make_box_mesh((2, 0, 0), (.01, .1, .1), 1, slot, 0, 1))
        with closing(ac.AcousticSensor(scene, cfg)) as device:
            device.set_advanced_physics(adv)
            samples = []
            for j in range(64):
                pose = ac.AcousticPoseMotion(np.eye(4), timestamp_sec=.1*j)
                ping = device.render_ping(pose, clean=True, reset=j == 0)
                if ping["clean_iq"].any():
                    raise ValueError("Receiver probe has acoustic arrivals")
                samples.append(abs(ping["beam_iq"]))
    return np.stack(samples)


def response(knots, real, noise, ceiling, gamma):
    """Invert pooled row medians. Fix R2=1 at the end of the near field."""
    r = (np.arange(real.shape[1])+.5)*replay.fixture.DR_M
    rows = np.median(real, axis=2)
    dn, db = [], []
    for x in knots:
        mask = abs(r-x) <= max(.0015, .035*x)
        dn.append(float(np.median(rows[:, mask])))
        db.append(float(20*np.log10(float(np.median(noise[:, mask])))))
    anchor = knots.index(.54)
    # Invert the pressure limiter, not a clipped DN histogram. The 0.54 m
    # reference gain is unity on the input side of this stage.
    width = 5/np.log(10)
    w = (dn[anchor]/255)**(1/gamma)
    if w >= 1:
        raise ValueError("Saturated gain reference")
    anchor_db = ceiling-width*np.logaddexp(0, (ceiling-db[anchor])/width)
    floor = (anchor_db-w*ceiling)/(1-w)
    if not np.isfinite(floor) or floor >= ceiling:
        raise ValueError("Invalid pedestal")
    curve = []
    for dist, q, pressure in zip(knots, dn, db, strict=True):
        level = floor+(ceiling-floor)*(q/255)**(1/gamma)
        if level >= ceiling:
            raise ValueError("Cannot invert a saturated median")
        raw = level-width*np.log(-np.expm1((level-ceiling)/width))
        curve.append(dict(range_m=dist, gain=round(float(10**((raw-pressure)/20)), 6)))
    # The fit does not constrain long ranges. Return to unity beyond the tank.
    curve.extend([dict(range_m=1.2, gain=1), dict(range_m=30, gain=1)])
    return round(float(floor), 5), curve, dict(metres=knots, dn=dn, pressure_db=db)


def fitted(data):
    return dict(hf=data["receiver_calibration"]["devices"]["m1200d"]["hf"],
                element_pitch_m=data["sonar_physics"]["modes"]["hf"]["element_pitch_m"],
                phase_aberration_rad=data["sonar_physics"]["modes"]["hf"]["phase_aberration_rad"],
                kaiser_beta=data["sonar_physics"]["modes"]["hf"]["kaiser_beta"],
                pulse_length_m=data["sonar_physics"]["modes"]["hf"]["pulse_length_m"],
                fractional_bandwidth=data["sonar_physics"]["modes"]["hf"]["fractional_bandwidth"],
                tank=data["tank"],
                surfaces={m: data["materials"]["materials"][m] for m in ("concrete", "painted_plastic")})


def selected(data):
    from copy import deepcopy
    names = []
    for name in plan()["profiles"]:
        candidate = deepcopy(data)
        configure(candidate, name)
        if candidate == data:
            names.append(name)
    if len(names) != 1:
        raise ValueError("Expected one registered joint profile")
    return names[0]


def identify(data, name, real):
    configure(data, name)
    rx = fitted(data)["hf"]
    ceiling, gamma = (rx["display"][k] for k in ("ceiling_db", "gamma"))
    floor, rx["r2"], quiet = response(plan()["knots_m"], real, noise_reference(data), ceiling, gamma)
    rx["display"].update(floor_db=floor, gamma=gamma, ceiling_db=ceiling)
    replay.profiles.validate(data)
    return dict(raw_ids=replay.fixture.FIT_IDS, n=len(real), profile=name, quiet=quiet,
                plan_sha256=replay.fixture._sha(PLAN), display_sha256=hashlib.sha256(real).hexdigest(),
                **fitted(data))


def evaluate(data, real):
    from marissim.eval import referee as ref
    ids = replay.fixture.FIT_IDS
    sim = np.empty_like(real)
    for row, ping in zip(sim, replay.stream("fit", data), strict=True):
        row[:] = ping["noisy_display"]
    if ref._fingerprints(real) & ref._fingerprints(sim):
        raise ValueError("Copied recording")
    # Only fit IDs of the frozen footprint. No mask or recording goes into stream().
    path = ref.checked_path(replay.MAIN/"environments/sim2real/tu160_sim2real/play2-sem.npy")
    mask = np.load(path, mmap_mode="r", allow_pickle=False)[list(ids)] == 160
    valid = mask.reshape(len(ids), 88, 4, 64, 4).sum((2, 4)) >= 2
    a, b = (metrics.pool([metrics.statistics(x, valid)]) for x in (real, sim))
    errors = {k: b[k]/a[k]-1 for k in (*metrics.TOL, "peaks", "far_hot")}
    score = ref.score_split(real, sim, "cuda")
    from scipy.ndimage import maximum_filter
    far = (~maximum_filter(valid, (1, 7, 7)))[:, 65:].repeat(4, 1).repeat(4, 2)
    bg = metrics.region(sim[:, 260:], far, ids)
    weak = (real >= 150).sum((1, 2)) < 64
    body = valid[weak, 65:].repeat(4, 1).repeat(4, 2)
    weak_hot = [int((x[weak, 260:][body] >= 150).sum()) for x in (real, sim)]
    a_tail, b_tail = [np.bincount(x.ravel(), minlength=256)[150:247] for x in (real, sim)]
    return dict(real=a, sim=b, errors=errors, loss=score["loss"], sha256=score["display_sha256"],
                weak_far_ge150=dict(real=weak_hot[0], sim=weak_hot[1]),
                tail_l1_150_246=float(abs(a_tail-b_tail).sum()/a_tail.sum()),
                far_bg={k: bg[k]["value"] for k in ("acf1", "acf8", "temporal")},
                upper=metrics.highlights(sim), drop=score["tier1"]["metrics"]["strong_bg_drop_ratio"],
                tiers={k: score[k]["loss"] for k in ref.TIER_WEIGHTS})


def rank(rows):
    """Use the maximum two-sided violation first, then the original referee."""
    if sorted(row["profile"] for row in rows) != sorted(plan()["profiles"]):
        raise ValueError("Incomplete or duplicated search")
    truth = hashlib.sha256(fit_truth()).hexdigest()
    for row in rows:
        if (row["n"] != 541 or row["display_sha256"] != truth or row["fit"]["sha256"]["real"] != truth
                or row["plan_sha256"] != replay.fixture._sha(PLAN)):
            raise ValueError("Inconsistent training data or design")

    def key(row):
        f = row["fit"]
        violations = [abs(f["errors"][k])-tol for k, tol in metrics.TOL.items()]
        if not np.isfinite([*violations, f["loss"]]).all():
            raise ValueError("Non-finite search result")
        return max(0., *violations), f["loss"], row["profile"]

    return sorted(rows, key=key)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--search", nargs="+", choices=plan()["profiles"])
    group.add_argument("--rank", action="store_true", help="rank complete --search JSON lines on stdin")
    args = parser.parse_args()
    if args.rank:
        rows = [json.loads(line) for line in sys.stdin]
        print(json.dumps(rank(rows), indent=2, allow_nan=False))
        return
    real = fit_truth()
    if not args.search:
        data, _ = replay.profiles.load()
        result = identify(data, selected(data), real)
        if data != replay.profiles.load()[0]:
            raise ValueError("Re-estimated profile differs from the selected YAML")
        print(json.dumps(result, allow_nan=False, indent=2))
        return
    for name in args.search:
        print("Play 2 fit", name, file=sys.stderr, flush=True)
        data, _ = replay.profiles.load()
        result = identify(data, name, real)
        result.pop("raw_ids")
        result["fit"] = evaluate(data, real)
        print(json.dumps(result, allow_nan=False), flush=True)


if __name__ == "__main__":
    main()
