#!/usr/bin/env python3
"""Multi-viewpoint, multi-turbidity stereo RGB + M1200d FLS perception dataset generator for MarisSim."""

from __future__ import annotations

import uuid
import argparse
from collections import deque
import json
import os
from pathlib import Path
import sys

os.environ.setdefault("MPLBACKEND", "Agg")
os.environ.setdefault("DISPLAY", ":1")

import numpy as np
from PIL import Image

MARIS_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(MARIS_ROOT / "python"))

from marissim import MarisEnv, PolarFanProjector  # noqa: E402


TARGET_CATEGORIES = [
    {"id": 1, "sem_id": 101, "name": "steel_target"},
    {"id": 2, "sem_id": 103, "name": "rock"},
    {"id": 3, "sem_id": 50, "name": "sand"},
    {"id": 4, "sem_id": 106, "name": "rubber"},
    {"id": 5, "sem_id": 107, "name": "wood"},
]
SEM_TO_CAT = {c["sem_id"]: c for c in TARGET_CATEGORIES}
SEM_TO_YOLO_IDX = {c["sem_id"]: idx for idx, c in enumerate(TARGET_CATEGORIES)}
CLARITIES = ["PoolClear", "CoastalHarbor", "TurbidEstuary", "SiltStorm"]


def extract_connected_bboxes(
    binary_mask: np.ndarray, min_area: int = 36, min_side: int = 6
) -> list[tuple[int, int, int, int, int]]:
    h, w = binary_mask.shape
    visited = np.zeros_like(binary_mask, dtype=bool)
    ys, xs = np.nonzero(binary_mask)
    boxes: list[tuple[int, int, int, int, int]] = []

    for y0, x0 in zip(ys.tolist(), xs.tolist()):
        if visited[y0, x0]:
            continue
        q: deque[tuple[int, int]] = deque([(y0, x0)])
        visited[y0, x0] = True
        min_y = max_y = y0
        min_x = max_x = x0
        area = 0
        while q:
            cy, cx = q.popleft()
            area += 1
            min_y = min(min_y, cy)
            max_y = max(max_y, cy)
            min_x = min(min_x, cx)
            max_x = max(max_x, cx)
            for dy in (-1, 0, 1):
                ny = cy + dy
                if ny < 0 or ny >= h:
                    continue
                for dx in (-1, 0, 1):
                    if dy == 0 and dx == 0:
                        continue
                    nx = cx + dx
                    if 0 <= nx < w and binary_mask[ny, nx] and not visited[ny, nx]:
                        visited[ny, nx] = True
                        q.append((ny, nx))
        bw = max_x - min_x + 1
        bh = max_y - min_y + 1
        if area >= min_area and bw >= min_side and bh >= min_side:
            boxes.append((min_x, min_y, bw, bh, area))
    return boxes


def parse_args() -> argparse.Namespace:
    p = argparse.ArgumentParser(description="MarisSim Stereo + FLS Perception Dataset Generator")
    p.add_argument("--ue-map", default="/UEAcousticBridge/Maps/CalibrationPool")
    p.add_argument("--num-frames", type=int, default=20)
    p.add_argument("--out-dir", default=str(MARIS_ROOT / "outputs/runs" / f"perception_dataset_{uuid.uuid4().hex[:12]}"))
    p.add_argument("--smoke-test", action="store_true")
    return p.parse_args()


def main() -> int:
    args = parse_args()
    num_frames = 6 if args.smoke_test else max(1, args.num_frames)
    out_dir = Path(args.out_dir)
    for sub in ("rgb_left", "rgb_right", "fls_lf_fan", "fls_hf_fan", "fls_sem_fan", "labels_yolo"):
        (out_dir / sub).mkdir(parents=True, exist_ok=True)

    proj_lf = PolarFanProjector(512, 512, 130.0, 0.1, 15.0, out_h=360, out_w=620)
    proj_hf = PolarFanProjector(512, 512, 60.0, 0.1, 10.0, out_h=360, out_w=360)

    sensors = [
        {"type": "UnderwaterCamera", "id": "rgb_left", "offset_m": [0.24, 0.06, 0.04], "width": 512, "height": 512},
        {"type": "UnderwaterCamera", "id": "rgb_right", "offset_m": [0.24, -0.06, 0.04], "width": 512, "height": 512},
        {
            "type": "OptiXFLSSonar",
            "id": "fls_lf",
            "offset_m": [0.25, 0.0, -0.02],
            "mode": "LF",
            "backend": "ELEMENT_HQ",
            "range_bins": 512,
            "azimuth_bins": 512,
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
            "range_bins": 512,
            "azimuth_bins": 512,
            "range_max_m": 10.0,
        },
    ]

    coco = {
        "info": {"description": "MarisSim UE5.9 Stereo + M1200d Perception Dataset"},
        "categories": [{"id": c["id"], "name": c["name"]} for c in TARGET_CATEGORIES],
        "images": [],
        "annotations": [],
    }
    ann_id = 1
    manifest = []

    with MarisEnv(ue_map=args.ue_map) as env:
        env.spawn_vehicle(
            agent_id="rov0",
            vehicle_config="vehicles/bluerov2_heavy_8t.json",
            pose=[-4.2, 0.0, -2.5, 0.0, 0.0, 0.0],
            sensors=sensors,
        )
        for _ in range(10):
            env.step()

        for idx in range(num_frames):
            clarity = CLARITIES[idx % len(CLARITIES)]
            lights_on = (idx % 2) == 1
            x = -4.6 + 0.15 * (idx % 6)
            y = -0.8 + 0.35 * ((idx // 2) % 5)
            z = -2.2 - 0.18 * (idx % 3)
            yaw = -12.0 + 6.0 * (idx % 5)

            env.reset(
                agent_id="rov0",
                pose=[x, y, z, 0.0, -2.0, yaw],
                clarity=clarity,
                lights_enabled=lights_on,
            )
            st = env.step()
            tel = st["agents"]["rov0"]
            rgb_l = tel["rgb_left"].copy()
            rgb_r = tel["rgb_right"].copy()
            fls_lf = tel["fls_lf"].copy()
            fls_hf = tel["fls_hf"].copy()

            fan_lf = proj_lf.project_rgb(fls_lf[0])
            fan_hf = proj_hf.project_rgb(fls_hf[0])
            sem_fan = proj_lf.project_semantic(fls_lf[1])

            stem = f"frame_{idx:04d}"
            Image.fromarray(rgb_l).save(out_dir / "rgb_left" / f"{stem}.png")
            Image.fromarray(rgb_r).save(out_dir / "rgb_right" / f"{stem}.png")
            Image.fromarray(fan_lf).save(out_dir / "fls_lf_fan" / f"{stem}.png")
            Image.fromarray(fan_hf).save(out_dir / "fls_hf_fan" / f"{stem}.png")
            Image.fromarray(sem_fan).save(out_dir / "fls_sem_fan" / f"{stem}.png")

            coco["images"].append({
                "id": idx + 1,
                "file_name": f"fls_lf_fan/{stem}.png",
                "width": int(proj_lf.out_w),
                "height": int(proj_lf.out_h),
                "clarity": clarity,
                "lights_enabled": lights_on,
                "pose": [x, y, z, 0.0, -2.0, yaw],
            })

            yolo_lines = []
            for sem_id, cat in SEM_TO_CAT.items():
                mask = sem_fan == sem_id
                if int(np.count_nonzero(mask)) < 36:
                    continue
                for bx, by, bw, bh, area in extract_connected_bboxes(mask):
                    coco["annotations"].append({
                        "id": ann_id,
                        "image_id": idx + 1,
                        "category_id": cat["id"],
                        "bbox": [bx, by, bw, bh],
                        "area": area,
                        "iscrowd": 0,
                    })
                    ann_id += 1
                    xc = (bx + bw * 0.5) / proj_lf.out_w
                    yc = (by + bh * 0.5) / proj_lf.out_h
                    wn = bw / proj_lf.out_w
                    hn = bh / proj_lf.out_h
                    yolo_lines.append(f"{SEM_TO_YOLO_IDX[sem_id]} {xc:.6f} {yc:.6f} {wn:.6f} {hn:.6f}")

            (out_dir / "labels_yolo" / f"{stem}.txt").write_text("\n".join(yolo_lines) + ("\n" if yolo_lines else ""))
            manifest.append({"frame": stem, "clarity": clarity, "lights_on": lights_on, "num_boxes": len(yolo_lines)})

    coco_path = out_dir / "coco_annotations.json"
    coco_path.write_text(json.dumps(coco, indent=2), encoding="utf-8")
    (out_dir / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")

    print(f"[MarisSim Perception] Generated {len(coco['images'])} frames, {len(coco['annotations'])} COCO/YOLO annotations -> {out_dir}")
    if args.smoke_test:
        assert len(coco["images"]) == num_frames
        assert len(coco["annotations"]) > 0, "Expected >=1 bounding box annotation"
        assert coco_path.is_file()
        print("MarisSim Perception Dataset Smoke Test PASSED!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
