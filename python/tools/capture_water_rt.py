"""Primary-checkout benchmark with real RGB-D, native FLS and paired water data.

Only run after UE integration, with exclusive permission to run a game session.
By default retain three full frames. --record-all writes about 11.6 GB/300 frames.
"""
from __future__ import annotations

import argparse
from collections import deque
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import shutil
import sys
import time

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "python"))
from marissim import MarisEnv
from marissim.water import WaterSession, preset, sensors, source, save_frame


def benchmark(session, folder, frames, hz, record_all):
    timings, saved, pending = [], [], deque()
    for _ in range(3*hz):
        session.step(thrust=[.75]*4+[0]*4)
    start = time.perf_counter()
    with ThreadPoolExecutor(max_workers=1) as pool:
        for i in range(frames):
            t = time.perf_counter()
            if len(pending) >= 3:
                saved.append(pending.popleft().result().name)
            frame = session.step(thrust=[.75]*4+[0]*4)
            if record_all or i in (0, frames//2, frames-1):
                if not all(np.isfinite(v).all() for v in frame.values() if isinstance(v, np.ndarray)):
                    raise RuntimeError(f"Nonfinite samples at {i}")
                pending.append(pool.submit(save_frame, folder / "frames", frame))
            timings.append((time.perf_counter()-t)*1000)
        saved.extend(task.result().name for task in pending)
    elapsed = time.perf_counter()-start
    result = dict(frames=frames, hz=hz, wall_s=elapsed, throughput_fps=frames/elapsed,
                  p50_ms=float(np.median(timings)), p95_ms=float(np.percentile(timings, 95)),
                  p99_ms=float(np.percentile(timings, 99)), peak_ms=max(timings),
                  over_budget=int(np.count_nonzero(np.array(timings)>1000/hz)),
                  saved=saved, record_all=record_all, step_ms=timings)
    (folder / "timing.json").write_text(json.dumps(result, indent=2))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--hz", type=int, choices=(30,50), default=30)
    parser.add_argument("--frames", type=int, default=300)
    parser.add_argument("--record-all", action="store_true")
    parser.add_argument("--mode", choices=("LF", "HF"), default="LF")
    args = parser.parse_args()
    if (ROOT / ".git").is_file() or args.frames < 1:
        parser.error("Requires primary checkout and a positive frame count")
    if shutil.disk_usage(ROOT).free < (args.frames if args.record_all else 3)*39_000_000:
        parser.error("Insufficient disk space")
    folder = ROOT / "outputs/runs" / f"water-capture-{time.time_ns()}"
    folder.mkdir(parents=True)
    rig = sensors(mode=args.mode, preview=True)
    config = preset(3, snow=1., wake=1., bed=1., caustics=.75, flow_mps=[0, -.1, 0],
                    sources=[source([-1.93,1,-2.96], [-1.93,-1,-2.96], radius_m=.16, strength=.85)])
    with MarisEnv(fixed_fps=args.hz) as env:
        env.spawn_vehicle(sensors=rig, kinematic_replay=True)
        env.set_lights(enabled=True)
        session = WaterSession(env, rig, config)
        benchmark(session, folder, args.frames, args.hz, args.record_all)
    print(folder / "timing.json")


if __name__ == "__main__":
    main()
