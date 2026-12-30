#!/usr/bin/env python3
"""Capture a verified fixture bundle using the actual UE sensor component."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import sys

import numpy as np
from PIL import Image
from scipy.spatial.transform import Rotation

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT/'python'), str(ROOT/'twin')]
from marissim.sonar.paths import CORE
sys.path.insert(0, str(CORE/'bindings/python'))
from sim2real.tu160_sim2real.release.native_bundle import verify, digest
from marissim.sonar.replay_base import optical_sensor
from marissim import MarisEnv


def pose_command(matrix):
    matrix = np.asarray(matrix)
    return [*matrix[:3, 3], *Rotation.from_matrix(matrix[:3, :3]).as_euler('xyz', degrees=True)]


def capture(manifest, directory, *, lab_camera=False):
    manifest = Path(manifest).resolve()
    bundle = verify(manifest)
    directory = Path(directory).resolve()
    directory.mkdir(parents=True, exist_ok=False)
    native = directory/'native'
    # These overrides belong only to this process and its own UE child.
    for key, name in [('ACOUSTIC_CORE_LIB', 'libacoustic_core.so'), ('ACOUSTIC_PTX_PATH', 'optix_acoustic_trace.ptx')]:
        path = CORE/'build'/name
        if not path.is_file():
            raise FileNotFoundError(path)
        os.environ[key] = str(path)
        if digest(path) != bundle['input_manifest']['binaries'][name]:
            raise ValueError('Core/PTX changed since bundle export')
    calibration = json.loads((ROOT/'configs/sim2real/play_rig.json').read_text())
    camera = json.loads((ROOT/'configs/sim2real/optical_camera.json').read_text())
    rgb_sensor = optical_sensor(calibration, camera)
    if lab_camera:
        if (not bundle['map'].startswith('/MarisEnv_Tu160Sim2Real/Maps/')
                or rgb_sensor['fixed_ev100'] != 4.5):
            raise ValueError('LabCamera requires the laboratory map and fixed EV100 4.5')
        rgb_sensor.update(lab_camera=True, water_layers=False, enable_water_postprocess=True)
    sensors = [rgb_sensor, dict(type='OptiXFLSSonar', id='sonar',
        offset_m=[0, 0, 0], rpy_deg=[0, 0, 0], cuda_device=0,
        native_fixture_bundle=str(manifest), native_fixture_output_dir=str(native))]
    rows = []
    count = 0
    try:
        with MarisEnv(ue_map=bundle['map'], startup_timeout_s=120) as env:
            # A cold OptiX pipeline can exceed the IPC client's ordinary 15 s RPC deadline.
            env.client._sock.settimeout(120)
            env.spawn_vehicle('rig', pose=pose_command(bundle['timeline'][0]['pose_flu_m']),
                              sensors=sensors, kinematic_replay=True)
            maps = Path(f'/proc/{env._proc.pid}/maps').read_text()
            loaded = str((CORE/'build/libacoustic_core.so').resolve())
            if loaded not in maps:
                raise ValueError('UE did not load the selected acoustic library')
            (directory/'loaded-modules.txt').write_text('\n'.join(
                line for line in maps.splitlines() if any(s in line for s in
                ('libacoustic_core', 'libUnrealEditor-MarisSimCore', 'libUnrealEditor-UEAcousticBridge')))+'\n')
            for _ in range(5):
                env.step(copy_shm=True)
            if list(native.glob('*/metadata.json')):
                raise ValueError('Unarmed warmup consumed native pings')
            for item in bundle['timeline']:
                raw = str(item['raw_id'])
                env.set_pose('rig', pose_command(item['pose_flu_m']))
                env.configure_sensor('rig', 'sonar', native_fixture_capture=dict(
                    raw_id=raw, timestamp_sec=item['timestamp_sec'], reset=item['reset']))
                frame = env.step(dt=.02, copy_shm=True)
                seq = frame['seq_id']
                path = native/f'{seq:020d}_{raw}'/'metadata.json'
                meta = json.loads(path.read_text())
                count = 1 if item['reset'] else count+1
                if (int(meta['sequence']) != seq or meta['raw_id'] != raw or
                    meta['bundle_id'] != bundle['bundle_id'] or meta['reset'] != item['reset'] or
                    meta['timestamp_sec'] != item['timestamp_sec'] or meta['state_next_ping'] != count or
                    meta['state_timestamp_sec'] != item['timestamp_sec'] or
                    meta['state_seed'] != bundle['config']['random_seed'] or
                    abs(int(meta['sim_time_ns'])/1e9-frame['sim_time_s']) > 1e-8):
                    raise ValueError('Native frame identity/history mismatch')
                actual = np.asarray(meta['pose_acoustic_row_major']).reshape(4, 4)
                pose_error = float(np.max(np.abs(actual-np.asarray(item['pose_flu_m']))))
                if pose_error > 2e-6:
                    raise ValueError(f'UE pose did not match commanded pose: {pose_error}')
                arrays = {}
                hashes = {}
                for key, desc in meta['files'].items():
                    file = path.parent/desc['file']
                    value = np.fromfile(file, dtype=desc['dtype']).reshape(desc['shape'])
                    if not np.isfinite(value).all():
                        raise ValueError(f'Nonfinite native {key}')
                    arrays[key] = value
                    hashes[key] = hashlib.sha256(file.read_bytes()).hexdigest()
                camera_raw, camera_seq = env.client.read_slot_view('rig', 'rgb', copy=True)
                _, sonar_seq = env.client.read_slot_view('rig', 'sonar', copy=True)
                if camera_seq != seq or sonar_seq != seq:
                    raise ValueError('Camera/sonar SHM sequence does not match native capture')
                rgb = np.ascontiguousarray(camera_raw[:, :, 2::-1])
                if rgb.shape != (272, 512, 3) or not np.ptp(rgb):
                    raise ValueError('Missing actual UE camera image')
                np.savez_compressed(directory/f'pair-{int(raw):04d}.npz', **arrays,
                                    rgb=rgb, pose=actual, time_s=item['timestamp_sec'], reset=item['reset'])
                Image.fromarray(rgb).save(directory/f'rgb-{int(raw):04d}.png')
                Image.fromarray(arrays['noisy_display'][::-1]).save(directory/f'sonar-{int(raw):04d}.png')
                rows.append(dict(raw_id=item['raw_id'], seq_id=seq, pose_max_abs_error=pose_error,
                    camera_seq_id=camera_seq, sonar_seq_id=sonar_seq,
                    native_metadata=str(path.relative_to(directory)), sha256=hashes,
                    rgb_sha256=hashlib.sha256(rgb.tobytes()).hexdigest(), selected=item['selected']))
                print(f"UE {raw}: sequence={seq}, history={count}, pose_error={pose_error:.3g}", flush=True)
        verify(manifest)
        for name, expected in bundle['input_manifest']['binaries'].items():
            if digest(CORE/'build'/name) != expected:
                raise ValueError('Core/PTX changed during UE execution')
        result = dict(status='COMPLETE', bundle_id=bundle['bundle_id'], manifest=str(manifest), rows=rows,
                      camera=rgb_sensor, binaries=bundle['input_manifest']['binaries'], verified_loaded_library=loaded,
                      bundle_verified_before_and_after=True,
                      optical_geometry='legacy_map_not_bundle_geometry', unarmed_warmup_pings=0)
        (directory/'capture.json').write_text(json.dumps(result, indent=2)+'\n')
        return result
    finally:
        log = ROOT/'unreal/Saved/Logs/MarisSimUE.log'
        if log.is_file():
            shutil.copy2(log, directory/'UE.log')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--bundle', required=True, type=Path)
    p.add_argument('--out', required=True, type=Path)
    p.add_argument('--lab-camera', action='store_true', help='Enable the calibrated underwater lab camera response')
    args = p.parse_args()
    capture(args.bundle, args.out, lab_camera=args.lab_camera)
