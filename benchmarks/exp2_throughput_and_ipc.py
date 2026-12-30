#!/usr/bin/env python3
"""Exp 2: Zero-Copy IPC Latency & Multi-Sensor / Element-Count Throughput Scaling Benchmark.

Measures:
  1. Pure UDS control RPC RTT latency (us: mean, p50, p95).
  2. POSIX SHM read overhead: zero-copy view (copy_shm=False) vs memcpy (copy_shm=True) across Stereo RGB + Dual FLS payloads.
  3. End-to-end deterministic step latency & Hz across 7 realistic configurations:
     - Hydro + Telemetry Only (BlueROV2 Heavy 8T + IMU/DVL/Depth/USBL)
     - + Mono RGB (512x512)
     - + Stereo RGB (2x512x512)
     - + FLS ELEMENT_HQ (M=32, 64, 128)
     - Full Opto-Acoustic Suite (Stereo 512x512 + Dual LF/HF ELEMENT_HQ M=64 + 6ch Truth + Telemetry)
Outputs:
  - outputs/runs/exp2_<id>/exp2_perf.json
  - outputs/runs/exp2_<id>/fig2_throughput_scaling.png
"""

from __future__ import annotations

import argparse
import json
import uuid
import os
from pathlib import Path
import sys
import time

os.environ.setdefault("MPLBACKEND", "Agg")
os.environ.setdefault("DISPLAY", ":1")

import matplotlib.pyplot as plt
import numpy as np

MARIS_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MARIS_ROOT / "python"))

from marissim import MarisEnv  # noqa: E402
from marissim.ipc_client import MSG_HELLO  # noqa: E402


def bench_config(label: str, sensors: list[dict], warmup: int = 12, iters: int = 25) -> dict:
    with MarisEnv(ue_map="/UEAcousticBridge/Maps/CalibrationPool") as env:
        env.spawn_vehicle(
            "rov0",
            "vehicles/bluerov2_heavy_8t.json",
            pose=[-4.2, 0.0, -2.5, 0.0, 0.0, 0.0],
            sensors=sensors,
        )
        thr = [0.4, 0.4, 0.4, 0.4, 0.0, 0.0, 0.0, 0.0]
        for _ in range(warmup):
            env.step(thrusters={"rov0": thr}, dt=0.02, copy_shm=False)

        times_ms = []
        for _ in range(iters):
            t0 = time.perf_counter()
            env.step(thrusters={"rov0": thr}, dt=0.02, copy_shm=False)
            times_ms.append((time.perf_counter() - t0) * 1000.0)

        arr = np.asarray(times_ms, dtype=np.float64)
        mean_ms = float(np.mean(arr))
        p50_ms = float(np.percentile(arr, 50))
        p95_ms = float(np.percentile(arr, 95))
        return {
            "label": label,
            "mean_ms": mean_ms,
            "p50_ms": p50_ms,
            "p95_ms": p95_ms,
            "mean_hz": float(1000.0 / max(1e-6, mean_ms)),
        }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", type=Path)
    args = parser.parse_args()
    out_dir = args.out_dir or MARIS_ROOT / "outputs/runs" / f"exp2_{uuid.uuid4().hex[:12]}"
    runs = MARIS_ROOT / "outputs/runs"
    if not out_dir.resolve().is_relative_to(runs) or out_dir.resolve() == runs:
        parser.error("choose a run directory under outputs/runs/")
    out_dir.mkdir(parents=True, exist_ok=True)

    # 1. Measure UDS RPC RTT and SHM zero-copy vs copy latency on Full Suite
    full_sensors = [
        {"type": "UnderwaterCamera", "id": "rgb_left", "offset_m": [0.24, 0.06, 0.04], "width": 512, "height": 512},
        {"type": "UnderwaterCamera", "id": "rgb_right", "offset_m": [0.24, -0.06, 0.04], "width": 512, "height": 512},
        {
            "type": "OptiXFLSSonar",
            "id": "fls_lf",
            "offset_m": [0.25, 0.0, -0.02],
            "mode": "LF",
            "backend": "ELEMENT_HQ",
            "num_elements": 64,
            "range_max_m": 15.0,
            "output_gt": True,
            "output_decomp": True,
            "output_range_normal": True,
        },
        {
            "type": "OptiXFLSSonar",
            "id": "fls_hf",
            "offset_m": [0.25, 0.0, -0.02],
            "mode": "HF",
            "backend": "ELEMENT_HQ",
            "num_elements": 64,
            "range_max_m": 10.0,
        },
    ]

    with MarisEnv(ue_map="/UEAcousticBridge/Maps/CalibrationPool") as env:
        env.spawn_vehicle("rov0", "vehicles/bluerov2_heavy_8t.json", sensors=full_sensors)
        for _ in range(5):
            env.step()

        # Pure UDS RPC micro-benchmark (MSG_HELLO)
        rpc_us = []
        for _ in range(200):
            t0 = time.perf_counter_ns()
            env.client.rpc(MSG_HELLO, {})
            rpc_us.append((time.perf_counter_ns() - t0) / 1000.0)

        # SHM zero-copy vs full memcpy micro-benchmark (~9.4 MB payload: 2*1MB RGB + 6MB FLS_LF + 1MB FLS_HF)
        shm_zc_us = []
        shm_cp_us = []
        for _ in range(200):
            t0 = time.perf_counter_ns()
            _ = env.client.read_all_agent_slots("rov0", copy=False)
            shm_zc_us.append((time.perf_counter_ns() - t0) / 1000.0)

            t1 = time.perf_counter_ns()
            _ = env.client.read_all_agent_slots("rov0", copy=True)
            shm_cp_us.append((time.perf_counter_ns() - t1) / 1000.0)

        payload_bytes = sum(s.byte_size for s in env.client._slots.values())

    ipc_stats = {
        "payload_bytes": int(payload_bytes),
        "payload_mb": float(payload_bytes / (1024.0 * 1024.0)),
        "uds_rpc_mean_us": float(np.mean(rpc_us)),
        "uds_rpc_p50_us": float(np.percentile(rpc_us, 50)),
        "uds_rpc_p95_us": float(np.percentile(rpc_us, 95)),
        "shm_zero_copy_mean_us": float(np.mean(shm_zc_us)),
        "shm_zero_copy_p95_us": float(np.percentile(shm_zc_us, 95)),
        "shm_memcpy_mean_us": float(np.mean(shm_cp_us)),
        "shm_memcpy_p95_us": float(np.percentile(shm_cp_us, 95)),
    }

    # 2. Sensor Suite & Element Scaling Throughput Benchmarks
    configs = [
        ("Hydro + Telemetry", []),
        ("+ Mono RGB 512", [{"type": "UnderwaterCamera", "id": "rgb_left", "offset_m": [0.24, 0.06, 0.04], "width": 512, "height": 512}]),
        (
            "+ Stereo RGB 512",
            [
                {"type": "UnderwaterCamera", "id": "rgb_left", "offset_m": [0.24, 0.06, 0.04], "width": 512, "height": 512},
                {"type": "UnderwaterCamera", "id": "rgb_right", "offset_m": [0.24, -0.06, 0.04], "width": 512, "height": 512},
            ],
        ),
        (
            "+ FLS ELEM M=32",
            [{"type": "OptiXFLSSonar", "id": "fls_lf", "offset_m": [0.25, 0.0, -0.02], "mode": "LF", "backend": "ELEMENT_HQ", "num_elements": 32, "range_max_m": 15.0}],
        ),
        (
            "+ FLS ELEM M=64",
            [{"type": "OptiXFLSSonar", "id": "fls_lf", "offset_m": [0.25, 0.0, -0.02], "mode": "LF", "backend": "ELEMENT_HQ", "num_elements": 64, "range_max_m": 15.0}],
        ),
        (
            "+ FLS ELEM M=128",
            [{"type": "OptiXFLSSonar", "id": "fls_lf", "offset_m": [0.25, 0.0, -0.02], "mode": "LF", "backend": "ELEMENT_HQ", "num_elements": 128, "range_max_m": 15.0}],
        ),
        ("Full Opto-Acoustic", full_sensors),
    ]
    scaling_results = [bench_config(name, sens) for name, sens in configs]

    report = {"ipc_microbenchmark": ipc_stats, "throughput_scaling": scaling_results}
    (out_dir / "exp2_perf.json").write_text(json.dumps(report, indent=2), encoding="utf-8")

    # Figure 2
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(14.5, 5.2), facecolor="#0d1117", gridspec_kw={"width_ratios": [1.8, 1.0]})

    labels = [r["label"] for r in scaling_results]
    hzs = [r["mean_hz"] for r in scaling_results]
    ms = [r["mean_ms"] for r in scaling_results]
    colors = ["#58a6ff", "#79c0ff", "#a5d6ff", "#f0883e", "#d29922", "#db6d28", "#bc8cff"]

    bars = ax1.barh(range(len(labels)), hzs, color=colors)
    ax1.set_yticks(range(len(labels)))
    ax1.set_yticklabels(labels, color="#e6edf3", fontsize=9.5)
    ax1.invert_yaxis()
    ax1.set_xlabel("Closed-Loop Step Rate (Hz)", color="#c9d1d9")
    ax1.set_title("MarisSim Step Throughput Across Sensor Suites (UE 5.9 + Rust + OptiX)", color="#f0f6fc", fontsize=10.5)
    ax1.set_facecolor("#161b22")
    ax1.tick_params(colors="#c9d1d9")
    ax1.grid(axis="x", alpha=0.2)
    for bar, h, m in zip(bars, hzs, ms):
        ax1.text(h + 2.5, bar.get_y() + bar.get_height() * 0.5, f"{h:.1f} Hz ({m:.1f} ms)", va="center", color="#e6edf3", fontsize=8.5)
    ax1.set_xlim(0, max(hzs) * 1.28)

    ipc_names = ["UDS RPC RTT\n(Control)", "POSIX SHM\nZero-Copy View", "POSIX SHM\nFull Memcpy"]
    ipc_vals = [ipc_stats["uds_rpc_mean_us"], ipc_stats["shm_zero_copy_mean_us"], ipc_stats["shm_memcpy_mean_us"]]
    ipc_cols = ["#58a6ff", "#3fb950", "#f0883e"]
    b2 = ax2.bar(ipc_names, ipc_vals, color=ipc_cols, width=0.52)
    ax2.set_ylabel("Latency (us)", color="#c9d1d9")
    ax2.set_title(f"IPC Latency ({ipc_stats['payload_mb']:.1f} MB Frame Payload)", color="#f0f6fc", fontsize=10.5)
    ax2.set_facecolor("#161b22")
    ax2.tick_params(colors="#c9d1d9")
    ax2.grid(axis="y", alpha=0.2)
    for b, v in zip(b2, ipc_vals):
        ax2.text(b.get_x() + b.get_width() * 0.5, v + max(ipc_vals) * 0.03, f"{v:.1f} us", ha="center", color="#e6edf3", fontsize=9)
    ax2.set_ylim(0, max(ipc_vals) * 1.18)

    fig.tight_layout()
    fig_path = out_dir / "fig2_throughput_scaling.png"
    fig.savefig(fig_path, dpi=150, bbox_inches="tight", facecolor=fig.get_facecolor())
    plt.close(fig)

    print("=== Exp 2 Throughput & IPC Metrics ===")
    print(json.dumps(report, indent=2))
    print(f"Saved {fig_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
