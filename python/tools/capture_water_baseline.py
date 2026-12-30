#!/usr/bin/env python3
"""Capture fixed-pose RGB baseline images in a fresh, explicitly named directory.

This launches a separate Unreal process and uses a GPU. It does not modify water
materials or existing output directories. Inspect resource use before running.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from datetime import datetime, timezone
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
CLARITIES = ('PoolClear', 'OpenOcean', 'CoastalHarbor', 'TurbidEstuary', 'SiltStorm')


def build_cases(clarities, lights, pose):
    if not clarities or any(c not in CLARITIES for c in clarities):
        raise ValueError('Unknown or empty water clarity selection')
    if len(pose) != 6:
        raise ValueError('Pose requires six values')
    return [{'clarity': c, 'lights_on': bool(light), 'pose': list(pose)}
            for c in clarities for light in lights]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--out-dir', required=True, type=Path, help='New directory; must not already exist')
    p.add_argument('--map', default='/UEAcousticBridge/Maps/CalibrationPool')
    p.add_argument('--pose', type=float, nargs=6, default=[-4.2, 0, -2.5, 0, 0, 0])
    p.add_argument('--warmup', type=int, default=10)
    p.add_argument('--disable-water-postprocess', action='store_true', help='Diagnostic only: bypass this camera’s underwater material')
    p.add_argument('--startup-timeout', type=float, default=120.0)
    p.add_argument('--clarities', nargs='+', choices=CLARITIES, default=list(CLARITIES))
    args = p.parse_args()
    if args.warmup < 1 or args.startup_timeout <= 0:
        p.error('--warmup and --startup-timeout must be positive')
    cases = build_cases(args.clarities, [False, True], args.pose)
    args.out_dir.mkdir(parents=True, exist_ok=False)
    sys.path.insert(0, str(ROOT / 'python'))
    from marissim import MarisEnv
    from PIL import Image
    import numpy as np
    sensor = {'type': 'UnderwaterCamera', 'id': 'rgb_left', 'offset_m': [0.24, 0.06, 0.04], 'width': 512, 'height': 512, 'fov_deg': 90.0}
    sensor['enable_water_postprocess'] = not args.disable_water_postprocess
    git = subprocess.run(['git', 'rev-parse', 'HEAD'], cwd=ROOT, capture_output=True, text=True, check=True).stdout.strip()
    result = {'created_utc': datetime.now(timezone.utc).isoformat(), 'git_head': git,
              'working_tree_may_be_dirty': bool(subprocess.run(['git', 'status', '--porcelain'], cwd=ROOT, capture_output=True, text=True, check=True).stdout),
              'map': args.map, 'sensor': sensor, 'warmup_steps': args.warmup,
              'light_intensity_lux': 12000.0, 'light_cone_deg': 42.0, 'cases': []}
    (args.out_dir / 'manifest.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    with MarisEnv(ue_map=args.map, startup_timeout_s=args.startup_timeout) as env:
        env.spawn_vehicle('rov0', 'vehicles/bluerov2_heavy_8t.json', pose=args.pose, sensors=[sensor])
        for idx, case in enumerate(cases):
            env.reset('rov0', pose=case['pose'], clarity=case['clarity'], lights_enabled=case['lights_on'], current_mps=[0, 0, 0])
            env.set_lights('rov0', enabled=case['lights_on'], intensity=12000.0, cone_deg=42.0)
            for _ in range(args.warmup):
                state = env.step(dt=0.02)
            rgb = np.asarray(state['agents']['rov0']['rgb_left']).copy()
            if rgb.shape != (512, 512, 3) or rgb.dtype != np.uint8:
                raise ValueError(f'Unexpected RGB data: {rgb.shape} {rgb.dtype}')
            name = f'{idx:02d}_{case["clarity"]}_led_{"on" if case["lights_on"] else "off"}.png'
            Image.fromarray(rgb).save(args.out_dir / name)
            case.update(image=name, sha256=hashlib.sha256((args.out_dir / name).read_bytes()).hexdigest())
            result['cases'].append(case)
            (args.out_dir / 'manifest.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(f'Captured {len(result["cases"])} cases to {args.out_dir}')

if __name__ == '__main__':
    main()
