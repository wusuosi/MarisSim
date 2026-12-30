#!/usr/bin/env python3
"""Phase 1 E2E Verification for MarisSim (0% HoloOcean, UE5.9 + Rust IPC/Fossen + OptiX M1200d)."""

from __future__ import annotations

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


def main() -> int:
    sensors = [
        {"type": "UnderwaterCamera", "id": "rgb_left", "offset_m": [0.24, 0.06, 0.04], "width": 512, "height": 512, "fov_deg": 90.0},
        {"type": "UnderwaterCamera", "id": "rgb_right", "offset_m": [0.24, -0.06, 0.04], "width": 512, "height": 512, "fov_deg": 90.0},
        {
            "type": "OptiXFLSSonar",
            "id": "fls_lf",
            "offset_m": [0.25, 0.0, -0.02],
            "mode": "LF",
            "backend": "ELEMENT_HQ",
            "num_elements": 64,
            "range_bins": 512,
            "azimuth_bins": 512,
            "range_max_m": 15.0,
            "gain_db": 3.0,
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
            "range_bins": 512,
            "azimuth_bins": 512,
            "range_max_m": 10.0,
            "gain_db": 4.0,
        },
    ]

    with MarisEnv(ue_map="/UEAcousticBridge/Maps/CalibrationPool") as env:
        print(f"Connected to {env.hello_info}")
        spawn_ack = env.spawn_vehicle(
            agent_id="rov0",
            vehicle_config="vehicles/bluerov2_heavy_8t.json",
            pose=[-4.2, 0.0, -2.5, 0.0, 0.0, 0.0],
            sensors=sensors,
        )
        print(f"Spawned vehicle: {spawn_ack}")

        # Warmup ticks so optical post-process and shader caches settle
        for _ in range(14):
            state = env.step()

        # 1) Verify optical + acoustic water clarity progression & stereo disparity & LED lights
        snapshots = {}
        reverb_means = {}
        for clarity in ("PoolClear", "TurbidEstuary", "SiltStorm"):
            env.set_water_clarity(clarity)
            env.set_pose("rov0", [-4.2, 0.0, -2.5, 0.0, 0.0, 0.0])
            for _ in range(3):
                state = env.step()
            st = state["agents"]["rov0"]
            rgb_l = st["rgb_left"].copy()
            rgb_r = st["rgb_right"].copy()
            fls_lf = st["fls_lf"].copy()
            assert fls_lf.shape == (6, 512, 512), f"Unexpected LF shape: {fls_lf.shape}"
            assert rgb_l.shape == (512, 512, 3), f"Unexpected RGB shape: {rgb_l.shape}"
            reverb_means[clarity] = float(np.mean(fls_lf[4]))  # decomp_reverb channel
            snapshots[clarity] = (rgb_l, rgb_r, fls_lf[0], fls_lf[1], st["fls_hf"][0].copy())
            rgb_mean = np.mean(rgb_l.reshape(-1, 3), axis=0)
            print(f"[{clarity}] RGB mean={np.round(rgb_mean, 2).tolist()}, FLS reverb_mean={reverb_means[clarity]:.5f}, LF max={fls_lf[0].max():.3f}")

        # Assert optical clarity shift + acoustic backscatter monotonicity
        l2_clear_silt = float(np.linalg.norm(
            np.mean(snapshots["PoolClear"][0].reshape(-1, 3), axis=0)
            - np.mean(snapshots["SiltStorm"][0].reshape(-1, 3), axis=0)
        ))
        assert l2_clear_silt > 20.0, f"Optical clarity shift too small: {l2_clear_silt}"
        assert reverb_means["PoolClear"] < reverb_means["TurbidEstuary"] < reverb_means["SiltStorm"], (
            f"Expected monotonic reverb backscatter: {reverb_means}"
        )

        # Stereo baseline difference (mean L1 + 99th-percentile edge disparity)
        stereo_abs = np.abs(
            snapshots["PoolClear"][0].astype(np.float32) - snapshots["PoolClear"][1].astype(np.float32)
        )
        stereo_diff = float(np.mean(stereo_abs))
        stereo_p99 = float(np.percentile(stereo_abs, 99.0))
        assert stereo_diff > 0.5 and stereo_p99 > 8.0, (
            f"Stereo left/right images appear identical: diff={stereo_diff:.2f}, p99={stereo_p99:.2f}"
        )
        print(f"[Stereo] Left-Right L1 mean={stereo_diff:.2f}, p99={stereo_p99:.2f}")

        # LED Spotlight test in dark turbid water
        env.set_water_clarity("TurbidEstuary")
        env.set_lights("rov0", enabled=False)
        for _ in range(2):
            off_rgb = env.step()["agents"]["rov0"]["rgb_left"].copy()
        env.set_lights("rov0", enabled=True, intensity=80000.0, cone_deg=38.0)
        for _ in range(2):
            on_rgb = env.step()["agents"]["rov0"]["rgb_left"].copy()
        led_delta = float(np.mean(on_rgb.astype(np.float32) - off_rgb.astype(np.float32)))
        assert led_delta > 0.2, f"Expected LED spotlight illumination delta > 0.2, got {led_delta}"
        print(f"[LED Spotlight] Mean brightness delta={led_delta:.2f}")
        env.set_lights("rov0", enabled=False)

        # 2) Hot-reconfig LF -> HF 10m range clamp & fault injection/recovery
        env.set_water_clarity("PoolClear")
        env.configure_sensor("rov0", "fls_lf", mode="HF", range_max_m=10.0)
        reconf = env.step()["agents"]["rov0"]["fls_lf"].copy()
        valid_r = reconf[5][reconf[5] > 0.0]
        assert valid_r.size > 0 and float(valid_r.max()) <= 10.05, f"Expected HF range<=10m, got {valid_r.max()}"
        print(f"[Hot-Reconfig] HF range_max={float(valid_r.max()):.2f}m")

        env.configure_sensor("rov0", "fls_lf", mode="LF", range_max_m=15.0)
        env.inject_fault("rov0", "fls_lf", dead_beam_start=200, dead_beam_count=40)
        fault_polar = env.step()["agents"]["rov0"]["fls_lf"][0].copy()
        dead_max = float(fault_polar[:, 200:240].max())
        live_max = float(fault_polar[:, 240:280].max())
        assert dead_max == 0.0 and live_max > 0.2, f"Fault injection failed: dead={dead_max}, live={live_max}"
        env.inject_fault("rov0", "fls_lf", dead_beam_start=0, dead_beam_count=0)
        rec_polar = env.step()["agents"]["rov0"]["fls_lf"][0].copy()
        assert float(rec_polar[:, 200:240].max()) > 0.2, "Fault recovery failed"
        print(f"[Fault Injection] dead_max={dead_max:.4f}, live_max={live_max:.4f}, recovered_max={float(rec_polar[:, 200:240].max()):.4f}")

        # 3) Fossen 6-DoF thrusters drive + IMU/DVL/Depth/USBL telemetry + IPC throughput benchmark
        env.set_pose("rov0", [-4.2, 0.0, -2.5, 0.0, 0.0, 0.0])
        env.step()
        t0 = time.perf_counter()
        p_start = None
        usbl_seen = False
        for k in range(15):
            st = env.step(thrusters={"rov0": [0.8, 0.8, 0.8, 0.8, 0.0, 0.0, 0.0, 0.0]}, dt=0.02)
            tel = st["agents"]["rov0"]
            if p_start is None:
                p_start = np.array(tel["gt_pos_m"], dtype=np.float64)
            p_end = np.array(tel["gt_pos_m"], dtype=np.float64)
            if "usbl" in tel:
                usbl_seen = True
        elapsed_ms = (time.perf_counter() - t0) * 1000.0 / 15.0
        surge_dx = float(p_end[0] - p_start[0])
        assert surge_dx > 0.05, f"Expected BlueROV2 forward surge > 0.05 m, got {surge_dx:.4f} m"
        assert "imu" in tel and "dvl" in tel and "depth" in tel and usbl_seen
        print(f"[Fossen 6-DoF + Telemetry] surge_dx={surge_dx:.3f}m, depth={tel['depth']['depth_m']:.3f}m, dvl_alt={tel['dvl']['altitude_m']:.3f}m, step_avg={elapsed_ms:.2f}ms/tick")

        # Save visual verification plate
        fig, axes = plt.subplots(3, 3, figsize=(13, 11), facecolor="#0d1117")
        rows = ["PoolClear", "TurbidEstuary", "SiltStorm"]
        for r, clarity in enumerate(rows):
            rgb_l, _, lf_pol, gt_sem, hf_pol = snapshots[clarity]
            axes[r, 0].imshow(rgb_l)
            axes[r, 0].set_title(f"{clarity} — RGBCamera (Left)", color="#e6edf3", fontsize=10)
            axes[r, 1].imshow(lf_pol, cmap="inferno", aspect="auto", origin="lower")
            axes[r, 1].set_title(f"{clarity} — M1200d LF Polar", color="#e6edf3", fontsize=10)
            if r < 2:
                axes[r, 2].imshow(hf_pol, cmap="inferno", aspect="auto", origin="lower")
                axes[r, 2].set_title(f"{clarity} — M1200d HF Polar", color="#e6edf3", fontsize=10)
            else:
                axes[r, 2].imshow(gt_sem, cmap="tab20", aspect="auto", origin="lower")
                axes[r, 2].set_title("Semantic GT (6 Classes)", color="#e6edf3", fontsize=10)
            for c in range(3):
                axes[r, c].axis("off")

        fig.suptitle(
            "MarisSim Phase 1 E2E (UE 5.9 + Rust Fossen/IPC + OptiX M1200d) — Zero HoloOcean",
            color="#f0f6fc",
            fontsize=12,
        )
        fig.tight_layout()
        out_png = MARIS_ROOT / "outputs/runs" / f"phase1_{uuid.uuid4().hex[:12]}" / "phase1_marissim_verification.png"
        out_png.parent.mkdir(parents=True, exist_ok=True)
        fig.savefig(out_png, dpi=140, facecolor=fig.get_facecolor())
        plt.close(fig)
        print(f"Saved visual plate: {out_png}")
        print("MarisSim Phase 1 E2E Verification PASSED!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
