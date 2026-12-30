#!/usr/bin/env python3
"""E2E verification for Frontend/Environment Collaboration Req 2: LIST_LEVELS & runtime OpenLevel."""

from __future__ import annotations

import os
from pathlib import Path
import sys

os.environ.setdefault("DISPLAY", ":1")

import numpy as np

MARIS_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MARIS_ROOT / "python"))

from marissim import MarisEnv  # noqa: E402


def main() -> int:
    sensors = [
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
        }
    ]

    with MarisEnv(ue_map="/UEAcousticBridge/Maps/CalibrationPool") as env:
        levels = env.list_levels()
        print(f"Discovered levels ({len(levels)}): {levels}")
        assert any("/UEAcousticBridge/Maps/CalibrationPool" in lvl.get("ue_map_path", "") for lvl in levels), (
            f"Expected CalibrationPool in levels, got: {levels}"
        )
        for lvl in levels:
            for key in ("level_id", "display_name", "ue_map_path", "default_water_clarity"):
                assert key in lvl, f"Level entry missing '{key}': {lvl}"

        env.spawn_vehicle(
            agent_id="rov0",
            vehicle_config="vehicles/bluerov2_heavy_8t.json",
            pose=[-4.2, 0.0, -2.5, 0.0, 0.0, 0.0],
            sensors=sensors,
        )
        step1 = env.step(dt=0.02)
        fls1 = step1["agents"]["rov0"]["fls_lf"]
        assert fls1.shape == (1, 512, 512), f"Unexpected pre-switch shape: {fls1.shape}"
        assert float(np.max(fls1)) > 0.0, "Expected non-zero FLS echoes before OpenLevel"
        print(f"Pre-switch step OK: max={float(np.max(fls1)):.4f}")

        # Runtime level switch via OpenLevel without restarting UE or disconnecting UDS IPC
        ack2 = env.load_level(
            ue_map_path="/UEAcousticBridge/Maps/CalibrationPool",
            water_clarity="TurbidEstuary",
            spawn={
                "agent_id": "rov0",
                "vehicle_config": "vehicles/bluerov2_heavy_8t.json",
                "pose": [-4.5, 0.5, -2.5, 0.0, 0.0, 10.0],
                "sensors": sensors,
            },
        )
        print(f"Post-switch ack #1: {ack2}")
        assert ack2.get("water_clarity") == "TurbidEstuary", ack2
        assert ack2.get("turbidity_backscatter", 0.0) > 0.005, ack2

        step2 = env.step(thrusters={"rov0": [0.3, 0.3, 0.3, 0.3, 0.0, 0.0, 0.0, 0.0]}, dt=0.02)
        fls2 = step2["agents"]["rov0"]["fls_lf"]
        assert fls2.shape == (1, 512, 512), f"Unexpected post-switch shape: {fls2.shape}"
        assert float(np.max(fls2)) > 0.0, "Expected non-zero FLS echoes after OpenLevel"
        assert step2["agents"]["rov0"]["depth"]["depth_m"] > 1.5
        print(f"Post-switch step #1 OK: max={float(np.max(fls2)):.4f}, depth={step2['agents']['rov0']['depth']['depth_m']:.3f}m")

        # Second live switch to verify repeated OpenLevel stability & SiltStorm turbidity
        ack3 = env.load_level(
            ue_map_path="/UEAcousticBridge/Maps/CalibrationPool",
            water_clarity="SiltStorm",
            spawn={
                "agent_id": "rov0",
                "vehicle_config": "vehicles/bluerov2_heavy_8t.json",
                "pose": [-4.0, -0.5, -2.0, 0.0, 0.0, 0.0],
                "sensors": sensors,
            },
        )
        print(f"Post-switch ack #2: {ack3}")
        assert ack3.get("water_clarity") == "SiltStorm", ack3
        assert ack3.get("turbidity_backscatter", 0.0) > 0.015, ack3

        step3 = env.step(dt=0.02)
        fls3 = step3["agents"]["rov0"]["fls_lf"]
        assert float(np.max(fls3)) > 0.0, "Expected non-zero FLS echoes after second OpenLevel"
        print(f"Post-switch step #2 OK: max={float(np.max(fls3)):.4f}")

    print("ALL FRONTEND BRIDGE E2E CHECKS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
