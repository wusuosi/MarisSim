#!/usr/bin/env python3
"""Phase 2 Verification: BlueROV2 Standard 6T & Heavy 8T, Ocean Currents, Reset & Gymnasium RL."""

from __future__ import annotations

import os
from pathlib import Path
import sys

os.environ.setdefault("MPLBACKEND", "Agg")
os.environ.setdefault("DISPLAY", ":1")

import numpy as np

MARIS_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MARIS_ROOT / "python"))

from marissim import MarisEnv, MarisGymEnv  # noqa: E402


def verify_standard_6t_vehicle() -> None:
    sensors = [
        {"type": "OptiXFLSSonar", "id": "fls_lf", "offset_m": [0.25, 0.0, -0.02], "mode": "LF", "range_max_m": 15.0}
    ]
    with MarisEnv(ue_map="/UEAcousticBridge/Maps/CalibrationPool") as env:
        ack = env.spawn_vehicle(
            agent_id="rov6",
            vehicle_config="vehicles/bluerov2_standard_6t.json",
            pose=[-4.2, 0.0, -2.5, 0.0, 0.0, 0.0],
            sensors=sensors,
        )
        assert ack["vehicle_name"] == "BlueROV2_Standard_6T"
        for _ in range(5):
            env.step()
        p0 = np.array(env.step()["agents"]["rov6"]["gt_pos_m"])
        for _ in range(15):
            st = env.step(thrusters={"rov6": [0.8, 0.8, 0.8, 0.8, 0.0, 0.0]}, dt=0.02)
        p1 = np.array(st["agents"]["rov6"]["gt_pos_m"])
        dx = float(p1[0] - p0[0])
        assert dx > 0.05, f"BlueROV2_Standard_6T surge failed: dx={dx:.4f}"
        print(f"[BlueROV2_Standard_6T] surge_dx={dx:.3f}m, fls_max={float(st['agents']['rov6']['fls_lf'][0].max()):.3f}")


def verify_heavy_8t_currents_and_rl() -> None:
    env = MarisGymEnv(vehicle="heavy_8t", domain_randomize=True, enable_fault_rand=True, max_steps=18)
    try:
        for ep in range(2):
            obs, info = env.reset(seed=100 + ep, options={"pose": [-4.2, 0.0, -2.5, 0.0, 0.0, 0.0]})
            assert obs.shape == (31,) and np.all(np.isfinite(obs)), f"Bad reset obs: {obs}"
            total_rew = 0.0
            for _ in range(15):
                # Closed-loop reactive policy using FLS sectors + depth feedback
                sectors = obs[:16]
                cur_depth = float(obs[17])
                left_e = float(np.mean(sectors[:6]))
                right_e = float(np.mean(sectors[10:]))
                yaw_bias = float(np.clip((left_e - right_e) * 4.0, -0.4, 0.4))
                vz = float(np.clip((cur_depth - 2.5) * 0.8, -0.5, 0.5))
                act = np.array([
                    0.7 - yaw_bias,
                    0.7 + yaw_bias,
                    0.7 + yaw_bias,
                    0.7 - yaw_bias,
                    vz,
                    vz,
                    vz,
                    vz,
                ], dtype=np.float32)
                obs, rew, term, trunc, step_info = env.step(act)
                assert np.all(np.isfinite(obs)) and np.isfinite(rew)
                total_rew += rew
                if term or trunc:
                    break
            end_x = float(step_info["pos_m"][0])
            assert end_x > -4.1, f"Expected forward displacement from -4.2m, ended at {end_x:.3f}"
            print(
                f"[RL Episode {ep + 1}] clarity={info['domain']['clarity']}, "
                f"current={info['domain']['current_mps']}, total_rew={total_rew:.3f}, "
                f"end_pos={np.round(step_info['pos_m'], 3).tolist()}, min_front={step_info['min_front_m']:.2f}m"
            )
    finally:
        env.close()


def main() -> int:
    verify_standard_6t_vehicle()
    verify_heavy_8t_currents_and_rl()
    print("Phase 2 Vehicles (6T/8T) & Gymnasium RL Verification PASSED!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
