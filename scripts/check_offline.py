"""Audit split receipts and probe a sub-beam reflector through the calibrated ABI."""
import argparse
from contextlib import closing
from copy import deepcopy
from dataclasses import replace
import json
from pathlib import Path
import subprocess
import sys

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from marissim.sonar.paths import CORE
sys.path[:0] = [str(ROOT/"python"), str(CORE/"bindings/python")]
from sim2real.tu160_sim2real.replay import base as replay
from marissim.eval import referee as ref


def profile(x):
    peak = int(x.argmax())
    if peak < 16 or peak >= len(x)-16 or x[peak] <= 0:
        raise ValueError("Missing isolated maximum")
    line = x[peak-16:peak+17].astype(float)
    width = sum(np.cumprod(line[16::step] >= line[16]/2).sum() for step in (1, -1))-1
    result = dict(beam=peak, peak=float(line[16]), fwhm_cells=int(width))
    for lo, hi in ((3, 6), (7, 16)):
        offsets = np.arange(lo, hi+1)
        wing = np.stack([line[16-offsets], line[16+offsets]])
        result[f"{lo}-{hi}"] = dict(mean_square=float((wing**2).mean()), ratio=float(wing.mean()/line[16]),
                                   side_ratios=(wing.mean(axis=1)/line[16]).tolist())
    return result


def reflector(data):
    import acoustic_sim as ac
    from acoustic_sim.scenes import make_box_mesh
    cfg, adv = replay.sensor(data)
    cfg = replace(cfg, receiver=replace(cfg.receiver, noise_rms=0), max_bounces=1)
    results = []
    with closing(ac.AcousticScene()) as scene:
        mats = replay.profiles.register_materials(scene, data)
        scene.set_environment(ac.AcousticSSPProfile([0], [1500], turbidity_backscatter=0, sea_state=0))
        with closing(ac.AcousticSensor(scene, cfg)) as device:
            device.set_advanced_physics(adv)
            for r in (.35, .62, .9):
                w = r*np.radians(cfg.azimuth_fov_deg)/cfg.num_beams
                scene.upsert_mesh(make_box_mesh((r, .5*w, 0), (.0002, .7*w, .006), 1,
                                                mats["steel"], 5, 1))
                ping = device.render_ping(ac.AcousticPoseMotion(np.eye(4)), output_mask=29, clean=True, reset=True)
                x = abs(ping["clean_iq"])
                row = int(x.max(1).argmax())
                assert abs((row+.5)*replay.fixture.DR_M-r) < .005
                results.append(dict(distance_m=r, width_m=.7*w, row=row,
                                    visible_cells=int((ping["gt_range_normal"][..., 0] > 0).sum()),
                                    pressure=profile(x[row]), display=profile(ping["clean_free"][row])))
    return results


def audit(directory, *, archive_agc=False):
    data, _ = replay.profiles.load()
    replay.check_lock(directory, data)
    bridge = ROOT/"unreal/Plugins/UEAcousticBridge/Source/UEAcousticBridge/ThirdParty/include/acoustic_c_api.h"
    assert bridge.read_bytes() == (CORE/"core/include/acoustic_c_api.h").read_bytes()
    symbols = subprocess.check_output(["nm", "-D", "--defined-only", CORE/"build/libacoustic_core.so"], text=True)
    exports = [line.split()[-1] for line in symbols.splitlines() if " T " in line]
    assert len(exports) == 16 and all(name+"(" in bridge.read_text() for name in exports)
    reports = {}
    traces = {}
    for group, (tag, ids) in replay.SPLITS.items():
        d = json.loads((directory/f"{group}.json").read_text())
        assert d["lock_sha256"] == replay.fixture._sha(directory/"lock.json")
        assert d["tag"] == tag and d["split"] == group and d["raw_ids"] == list(ids)
        assert all(ref.frame_group(tag, i) == group for i in ids)
        score, diag = d["score"], d["diagnostics"]
        assert [i for a, b in diag["blocks"] for i in range(a, b+1)] == list(ids)
        assert score["n"] == len(ids) == diag["guard"]["n"]
        trace = diag["agc"]
        traces[group] = trace
        assert [row["raw_id"] for row in trace["pings"]] == list(ids)
        adjacent = sum(b == a+1 for a, b in zip(ids, ids[1:]))
        for stats in (trace["summary"]["noisy"], trace["summary"]["free"]):
            assert stats["n"] == len(ids)*ref.SHAPE[0]
            assert stats["delta_n"] == adjacent*ref.SHAPE[0]
            assert stats["max_abs_delta_db"] >= stats["mean_abs_delta_db"] > 0
        assert score["display_sha256"]["real"] != score["display_sha256"]["sim"]
        loss = 0.
        for tier, weight in ref.TIER_WEIGHTS.items():
            terms = score[tier]["metrics"]
            assert set(terms) == set(ref.SCALES[tier])
            costs = [v["error"]/(v["error"]+ref.SCALES[tier][k]) for k, v in terms.items()]
            loss += weight*sum(costs)/len(costs)
        assert abs(loss-score["loss"]) < 1e-12
        counts = {}
        for key in ("real", "sim"):
            fields = ("n", "covered", "strong_blocks", "cells", "peaks")
            counts[key] = {k: sum(x[k] for x in diag[key]["parts"]) for k in fields}
            assert counts[key]["n"] == len(ids)
            if "glints" in diag[key]:
                partition = diag[key]["glints"]
                assert partition["inside"]["n"] + partition["outside"]["n"] == counts[key]["peaks"]
        assert counts["sim"]["cells"] == counts["real"]["cells"] == diag["guard"]["cells"]
        errors = diag["sim"]["errors"]
        for metric, field in (("coverage", "covered"), ("strong", "strong_blocks")):
            assert abs(counts["sim"][field]/counts["real"][field]-1-errors[metric]) < 1e-12
        for metric in ("near_wing", "far_wing"):
            # Pool the sums over peaks, since the sections have unequal counts.
            means = {k: sum(p[metric] for p in diag[k]["parts"])/counts[k]["peaks"]
                     for k in ("sim", "real")}
            assert abs(means["sim"]/means["real"]-1-errors[metric]) < 1e-12
        reports[group] = dict(n=len(ids), loss=loss, counts=counts, relative_errors=errors,
                              agc=trace["summary"],
                              file_sha256=replay.fixture._sha(directory/f"{group}.json"))
    overall = (reports["test"]["loss"]+reports["transfer"]["loss"])/2
    if archive_agc:
        from sim2real.tu160_sim2real.replay.offline import write
        write(directory/"agc.json", dict(source="native R3, HF replay, per ping and range gate statistics",
                                        lock_sha256=replay.fixture._sha(directory/"lock.json"), splits=traces))
    # Paired synthetic control only. Keep the aperture, R2, spread and
    # mismatch fixed. Compare pressure before the nonlinear receiver.
    flat = deepcopy(data)
    flat["sonar_physics"]["modes"]["hf"]["phase_aberration_rad"] = 0.
    return dict(loss=overall, splits=reports, symbols=exports, header_sha256=replay.fixture._sha(bridge),
                sub_beam_steel_target=reflector(data), zero_curvature_steel_target=reflector(flat))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--archive-agc", action="store_true", help="write native split traces to a new agc.json")
    args = parser.parse_args()
    print(json.dumps(audit(args.directory, archive_agc=args.archive_agc), indent=2, allow_nan=False))
