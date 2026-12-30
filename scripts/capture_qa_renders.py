#!/usr/bin/env python3
"""Capture IndustrialTestPool QA renders + M1200d FLS frames for optical/acoustic acceptance.

Outputs PNGs into MarisSim/environments/staging/qa_renders/<level_id>/ plus two
comparison plates (5-water-type RGB strip, FLS polar plate). Uses the generic
MarisEnv IPC API; no per-map logic.
"""
from __future__ import annotations

import json
import os
from pathlib import Path
import sys

os.environ.setdefault("MPLBACKEND", "Agg")
os.environ.setdefault("DISPLAY", ":1")

import matplotlib.pyplot as plt
import numpy as np
from PIL import Image

MARIS_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MARIS_ROOT / "python"))
from marissim import MarisEnv  # noqa: E402
from marissim.polar import PolarFanProjector  # noqa: E402

LEVEL_ID = "IndustrialTestPool"
UE_MAP = "/MarisEnv_IndustrialTestPool/Maps/L_IndustrialTestPool"
SPEC = MARIS_ROOT / "environments" / "staging" / "scenes" / LEVEL_ID / "scene_spec.json"
OUT = MARIS_ROOT / "environments" / "staging" / "qa_renders" / LEVEL_ID

CLARITIES = ["PoolClear", "OpenOcean", "CoastalHarbor", "TurbidEstuary", "SiltStorm"]


def ue_pose_to_rhs(loc: list[float], look: list[float]) -> list[float]:
    """scene_spec UE metric (LHS Z-up) -> MarisSim RHS pose [x,y,z,roll,pitch,yaw] deg."""
    dx, dy, dz = look[0] - loc[0], look[1] - loc[1], look[2] - loc[2]
    yaw_ue = np.degrees(np.arctan2(dy, dx))
    pitch_ue = np.degrees(np.arctan2(dz, np.hypot(dx, dy)))
    return [loc[0], -loc[1], loc[2], 0.0, -pitch_ue, -yaw_ue]


def save_rgb(arr: np.ndarray, name: str) -> Path:
    p = OUT / name
    Image.fromarray(arr).save(p)
    return p


def save_fan(polar: np.ndarray, name: str, range_max: float, fov: float) -> Path:
    proj = PolarFanProjector(
        num_bins=polar.shape[0], num_beams=polar.shape[1],
        fov_deg=fov, range_min=0.1, range_max=range_max,
        out_h=420, out_w=720, palette="copper",
    )
    p = OUT / name
    Image.fromarray(proj.project_rgb(polar)).save(p)
    return p


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    spec = json.loads(SPEC.read_text(encoding="utf-8"))
    cams = {c["camera_id"]: c for c in spec["qa_cameras"]}

    def pose_of(cam_id: str) -> list[float]:
        c = cams[cam_id]
        return ue_pose_to_rhs(c["location_m"], c["look_at_m"])

    sensors = [
        {"type": "UnderwaterCamera", "id": "rgb", "offset_m": [0.24, 0.0, 0.04],
         "width": 960, "height": 540, "fov_deg": 90.0},
        {"type": "OptiXFLSSonar", "id": "fls_lf", "offset_m": [0.25, 0.0, -0.02],
         "mode": "LF", "backend": "ELEMENT_HQ", "range_bins": 512, "azimuth_bins": 512,
         "range_max_m": 15.0, "gain_db": 3.0, "output_decomp": True},
        {"type": "OptiXFLSSonar", "id": "fls_hf", "offset_m": [0.25, 0.0, -0.02],
         "mode": "HF", "backend": "ELEMENT_HQ", "range_bins": 512, "azimuth_bins": 512,
         "range_max_m": 10.0, "gain_db": 4.0},
    ]

    rgb_strip: dict[str, np.ndarray] = {}
    fls_plate: dict[str, tuple[np.ndarray, float, float]] = {}

    with MarisEnv(ue_map=UE_MAP) as env:
        env.spawn_vehicle(agent_id="rov0", pose=pose_of("QA01_overview"), sensors=sensors)
        for _ in range(16):
            env.step()

        # 1) Five-water-type RGB strip at QA01 overview pose
        for clarity in CLARITIES:
            env.set_water_clarity(clarity)
            env.set_pose("rov0", pose_of("QA01_overview"))
            for _ in range(4):
                st = env.step()
            rgb = st["agents"]["rov0"]["rgb"].copy()
            rgb_strip[clarity] = rgb
            save_rgb(rgb, f"rgb_QA01_{clarity}.png")
            mean = np.mean(rgb.reshape(-1, 3), axis=0)
            print(f"[{clarity}] RGB mean = {np.round(mean, 2).tolist()}")

        # 2) QA01 panorama + LF (PoolClear)
        env.set_water_clarity("PoolClear")
        env.set_pose("rov0", pose_of("QA01_overview"))
        for _ in range(4):
            st = env.step()
        lf = st["agents"]["rov0"]["fls_lf"][0].copy()
        save_fan(lf, "fls_LF_QA01_copper.png", 15.0, 130.0)
        fls_plate["LF QA01 overview"] = (lf, 15.0, 130.0)

        # 3) QA02 manifold close + HF
        env.set_pose("rov0", pose_of("QA02_manifold_close"))
        for _ in range(4):
            st = env.step()
        save_rgb(st["agents"]["rov0"]["rgb"].copy(), "rgb_QA02_PoolClear.png")
        hf = st["agents"]["rov0"]["fls_hf"][0].copy()
        save_fan(hf, "fls_HF_QA02_copper.png", 10.0, 60.0)
        fls_plate["HF QA02 manifold"] = (hf, 10.0, 60.0)

        # 4) QA03/QA04 calibration target HF + LF (same pose)
        env.set_pose("rov0", pose_of("QA03_calibration"))
        for _ in range(4):
            st = env.step()
        hf3 = st["agents"]["rov0"]["fls_hf"][0].copy()
        lf4 = st["agents"]["rov0"]["fls_lf"][0].copy()
        save_fan(hf3, "fls_HF_QA03_copper.png", 10.0, 60.0)
        save_fan(lf4, "fls_LF_QA04_copper.png", 15.0, 130.0)
        fls_plate["HF QA03 calib target"] = (hf3, 10.0, 60.0)
        fls_plate["LF QA04 calib target"] = (lf4, 15.0, 130.0)

        # 5) QA07 wall/surface up-look + LF
        env.set_pose("rov0", pose_of("QA07_wall_surface"))
        for _ in range(4):
            st = env.step()
        save_rgb(st["agents"]["rov0"]["rgb"].copy(), "rgb_QA07_PoolClear.png")
        lf7 = st["agents"]["rov0"]["fls_lf"][0].copy()
        save_fan(lf7, "fls_LF_QA07_copper.png", 15.0, 130.0)
        fls_plate["LF QA07 surface up-look"] = (lf7, 15.0, 130.0)

        # 6) QA10: CoastalHarbor + twin LED at manifold pose (art-direction 1500 lm & bright variant)
        env.set_water_clarity("CoastalHarbor")
        env.set_pose("rov0", pose_of("QA02_manifold_close"))
        env.set_lights("rov0", enabled=False)
        for _ in range(4):
            st = env.step()
        save_rgb(st["agents"]["rov0"]["rgb"].copy(), "rgb_QA10_CoastalHarbor_LEDoff.png")
        for lm, tag in ((1500.0, "1500lm"), (80000.0, "80000lm")):
            env.set_lights("rov0", enabled=True, intensity=lm, cone_deg=28.0)
            for _ in range(4):
                st = env.step()
            save_rgb(st["agents"]["rov0"]["rgb"].copy(), f"rgb_QA10_CoastalHarbor_LED_{tag}.png")
        hf10 = st["agents"]["rov0"]["fls_hf"][0].copy()
        save_fan(hf10, "fls_HF_QA10_copper.png", 10.0, 60.0)
        fls_plate["HF QA10 CoastalHarbor"] = (hf10, 10.0, 60.0)
        env.set_lights("rov0", enabled=False)

    # Comparison plates
    fig, axes = plt.subplots(1, 5, figsize=(20, 4), facecolor="#0d1117")
    for ax, clarity in zip(axes, CLARITIES):
        ax.imshow(rgb_strip[clarity])
        ax.set_title(clarity, color="#e6edf3", fontsize=11)
        ax.axis("off")
    fig.suptitle("IndustrialTestPool QA01 - Jerlov 5-type water comparison (linear HDR pipeline)",
                 color="#f0f6fc", fontsize=13)
    fig.tight_layout()
    fig.savefig(OUT / "plate_water_5types.png", dpi=120, facecolor=fig.get_facecolor())
    plt.close(fig)

    items = list(fls_plate.items())
    fig, axes = plt.subplots(2, 3, figsize=(16, 9), facecolor="#0d1117")
    for ax, (title, (pol, rmax, fov)) in zip(axes.flat, items):
        proj = PolarFanProjector(num_bins=pol.shape[0], num_beams=pol.shape[1],
                                 fov_deg=fov, range_min=0.1, range_max=rmax,
                                 out_h=420, out_w=720, palette="copper")
        ax.imshow(proj.project_rgb(pol))
        ax.set_title(title, color="#e6edf3", fontsize=11)
        ax.axis("off")
    fig.suptitle("M1200d FLS acceptance - Oculus copper LUT (256-element Hann aperture)",
                 color="#f0f6fc", fontsize=13)
    fig.tight_layout()
    fig.savefig(OUT / "plate_fls_acceptance.png", dpi=120, facecolor=fig.get_facecolor())
    plt.close(fig)

    print(f"Saved QA renders and plates to {OUT}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())