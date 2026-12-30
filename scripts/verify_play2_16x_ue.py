#!/usr/bin/env python3
"""Compare real UE native outputs with the source fixture at measured UE poses."""
import argparse
from contextlib import closing
import ctypes
import hashlib
import json
import os
from pathlib import Path
import sys

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT/'python')]
from marissim.sonar.paths import CORE
sys.path.insert(0, str(CORE/'bindings/python'))
os.environ['ACOUSTIC_CORE_LIB'] = str(CORE/'build/libacoustic_core.so')
os.environ['ACOUSTIC_PTX_PATH'] = str(CORE/'build/optix_acoustic_trace.ptx')
import acoustic_sim as ac
from acoustic_sim.wrapper import _AcousticRenderOutputs
from sim2real.tu160_sim2real.replay import subdelay as replay
from sim2real.tu160_sim2real.release.native_bundle import digest, source_inputs, verify
from sim2real.tu160_sim2real.replay import base


class NativeIQ:
    """Observe the per-sensor C output before NumPy's re + 1j * im changes signed zeros."""
    def __init__(self, library, shape):
        self.library = library
        self.shape = shape
        self.channels = {}

    def __getattr__(self, name):
        return getattr(self.library, name)

    def acoustic_render_ping(self, handle, pose, outputs):
        self.channels.clear()
        status = self.library.acoustic_render_ping(handle, pose, outputs)
        if status == 0:
            out = ctypes.cast(outputs, ctypes.POINTER(_AcousticRenderOutputs)).contents
            for key, buffers in [('clean_iq', out.noise_fork.contents), ('beam_iq', out)]:
                iq = np.empty(self.shape, dtype=np.complex64)
                iq.real[:] = np.ctypeslib.as_array(getattr(buffers, key+'_re'), shape=self.shape)
                iq.imag[:] = np.ctypeslib.as_array(getattr(buffers, key+'_im'), shape=self.shape)
                self.channels[key] = iq
        return status


GT = ("gt_range_normal", "gt_surface", "gt_semantic_instance")


def check_camera_and_display(capture, raw, saved, recorded, item):
    rgb = saved["rgb"]
    if (saved["time_s"].item() != item["timestamp_sec"] or saved["reset"].item() != item["reset"]
            or rgb.shape != (272, 512, 3) or rgb.dtype != np.uint8
            or hashlib.sha256(rgb.tobytes()).hexdigest() != recorded["rgb_sha256"]):
        raise ValueError(f"Changed camera or ping state at {raw}")
    for name, expected in (("rgb", rgb), ("sonar", saved["noisy_display"][::-1])):
        with Image.open(capture / f"{name}-{raw:04d}.png") as image:
            if not np.array_equal(np.asarray(image), expected):
                raise ValueError(f"Changed {name} image at {raw}")


def compare(manifest, capture, output):
    bundle = verify(manifest)
    capture = Path(capture)
    receipt = json.loads((capture/'capture.json').read_text())
    if receipt['status'] != 'COMPLETE' or receipt['bundle_id'] != bundle['bundle_id']:
        raise ValueError('Capture belongs to another bundle')
    timeline = bundle['timeline']
    if not timeline or [r['raw_id'] for r in receipt['rows']] != [r['raw_id'] for r in timeline]:
        raise ValueError('Incomplete capture or wrong frame order')
    requested = [r['raw_id'] for r in timeline if r['selected']]
    (data, packets, cfg, adv, solid), inputs = source_inputs(
        bundle['split'], bundle['domain'], requested, bundle.get('profile'))
    if inputs != bundle['input_manifest']:
        raise ValueError('Source fixture changed since export')
    desc, _, _, _ = replay.track(bundle['split'], requested)
    fields = (*replay.CHANNELS, *GT) if bundle.get('profile') == 'granular' else replay.CHANNELS
    env = data['environment']
    ssp = ac.AcousticSSPProfile([p['depth_m'] for p in env['ssp']], [p['speed_mps'] for p in env['ssp']],
                              env['temperature_c'], env['salinity_psu'], 0, env['sea_state'])
    rows = []
    with closing(ac.AcousticScene()) as scene:
        slots = base.fixture_materials(scene, data, desc)
        solid.register(scene, slots, desc)
        scene.set_environment(ssp)
        base.geometry(scene, desc, slots, prepare_mesh=solid.assign)
        with closing(ac.AcousticSensor(scene, cfg)) as sensor:
            sensor.set_advanced_physics(adv)
            native = NativeIQ(sensor._lib, (cfg.num_range_bins, cfg.num_beams))
            sensor._lib = native
            for item, recorded in zip(timeline, receipt['rows'], strict=True):
                raw = item['raw_id']
                metadata = json.loads((capture/recorded['native_metadata']).read_text())
                sequence = recorded['seq_id']
                if (metadata['bundle_id'] != bundle['bundle_id'] or metadata['raw_id'] != str(raw)
                        or int(metadata['sequence']) != sequence or recorded['camera_seq_id'] != sequence
                        or recorded['sonar_seq_id'] != sequence or metadata['reset'] != item['reset']
                        or metadata['timestamp_sec'] != item['timestamp_sec']):
                    raise ValueError(f'Mismatched UE capture metadata at {raw}')
                with np.load(capture/f'pair-{raw:04d}.npz', allow_pickle=False) as saved:
                    pose = saved['pose'].copy()
                    if (not np.array_equal(pose.ravel(), metadata['pose_acoustic_row_major'])
                            or not np.allclose(pose, item['pose_flu_m'], rtol=0, atol=2e-6)):
                        raise ValueError(f'Mismatched UE pose at {raw}')
                    t = item['timestamp_sec']
                    ssp.medium = ac.AcousticMediumSnapshot(t, replay.medium_cells(data, packets, t, domain=bundle['domain']))
                    scene.set_environment(ssp)
                    result = sensor.render_ping(ac.AcousticPoseMotion(pose, timestamp_sec=t), clean=True, reset=item['reset'])
                    channels = {}
                    state = result['receiver_state']
                    if bundle.get('profile') == 'granular':
                        check_camera_and_display(capture, raw, saved, recorded, item)
                        if (metadata['state_seed'] != cfg.random_seed or metadata['state_next_ping'] != state.next_ping
                                or metadata['state_timestamp_sec'] != state.timestamp_sec):
                            raise ValueError(f'Unexpected UE receiver history at {raw}')
                    for key in fields:
                        wrapped = np.asarray(getattr(state, key) if key.endswith('_gain') else result[key])
                        expected = native.channels.get(key, wrapped)
                        if not np.array_equal(wrapped, expected):
                            raise ValueError(f'Python binding changed numeric content at {raw}: {key}')
                        measured = saved[key]
                        if (measured.shape != expected.shape or measured.dtype != expected.dtype or
                                hashlib.sha256(measured.tobytes()).hexdigest() != recorded['sha256'][key]):
                            raise ValueError(f'Invalid captured array at {raw}: {key}')
                        if bundle.get('profile') == 'granular':
                            desc_file = metadata['files'][key]
                            path = (capture / recorded['native_metadata']).parent / desc_file['file']
                            if (list(measured.shape) != desc_file['shape'] or measured.dtype.str != desc_file['dtype']
                                    or digest(path) != recorded['sha256'][key]):
                                raise ValueError(f'Changed UE binary at {raw}: {key}')
                        difference = np.abs(measured.astype(np.complex128)-expected.astype(np.complex128))
                        reference_hash = hashlib.sha256(expected.tobytes()).hexdigest()
                        channels[key] = dict(exact=reference_hash == recorded['sha256'][key],
                            reference_sha256=reference_hash,
                            python_array_sha256=hashlib.sha256(wrapped.tobytes()).hexdigest(),
                            python_signed_zero_changes=int(np.count_nonzero(
                                wrapped.view(np.uint32) != expected.view(np.uint32))) if key in native.channels else 0,
                            max_abs=float(difference.max()), mean_abs=float(difference.mean()),
                            changed=int(np.count_nonzero(difference)))
                    rows.append(dict(raw_id=raw, channels=channels))
                    print(raw, {k:v['max_abs'] for k,v in channels.items()}, flush=True)
    report = dict(all_eight_exact=all(r['channels'][k]['exact'] for r in rows for k in replay.CHANNELS),
                  basis='source fixture at measured UE poses, native IQ bytes before Python complex arithmetic', rows=rows)
    if bundle.get('profile') == 'granular':
        report.update(scene_gt_exact=all(r['channels'][k]['exact'] for r in rows for k in GT),
                      synchronized_frames=len(rows), bundle_id=bundle['bundle_id'])
    Path(output).write_text(json.dumps(report, indent=2)+'\n')
    return report


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--bundle', required=True, type=Path)
    p.add_argument('--capture', required=True, type=Path)
    p.add_argument('--out', required=True, type=Path)
    args = p.parse_args()
    report = compare(args.bundle, args.capture, args.out)
    raise SystemExit(0 if report['all_eight_exact'] and report.get('scene_gt_exact', True) else 1)
