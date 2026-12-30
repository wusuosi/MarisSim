"""CPU coverage and reproducible shared inputs for the explicit 16x domains."""
import hashlib
import json
from pathlib import Path
import numpy as np
from sim2real.tu160_sim2real.replay import subdelay as replay
from sim2real.tu160_sim2real.tracks.trajectory import track, sources, resets, timeline


def coverage(split='fit', domain='extended', frames=None):
    _, ids, poses, times = track(split, frames)
    data, _, packets = replay.settings(domain)
    cfg, _ = replay.base.sensor(data)
    required = []
    for q in packets:
        centers = np.zeros((len(ids), 3))
        centers[:, 2] = q['center_z_m'] + (times-q['epoch_s'])*q['speed_z_mps']
        required.append(np.linalg.norm(poses[:, :3, 3]-centers, axis=1)+cfg.range_max_m)
    required = np.stack(required)
    margin = np.array([q['support_m'] for q in packets])[:, None]-required
    valid = np.all(margin >= 0, axis=0)
    return dict(split=split, domain=domain, expected=len(ids), valid=int(valid.sum()),
                missing=int((~valid).sum()), missing_ids=[i for i, ok in zip(ids, valid) if not ok],
                min_margin_m=float(margin.min()), max_required_m=required.max(axis=1).tolist(),
                packet_keys=replay.packet_keys(domain),
                samples_per_packet=[replay.profiles.samples(q) for q in packets])


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def input_manifest(split='fit', domain='legacy', frames=None):
    desc, ids, poses, times = track(split, frames)
    _, wanted = timeline(frames, split)
    data, params, packets = replay.settings(domain)
    root = replay.base.ROOT
    core = replay.base.CORE
    lib = core / 'build/libacoustic_core.so'
    pair = json.loads(lib.with_name('acoustic_pair.json').read_text())
    binaries = {p.name: sha(p) for p in (lib, lib.with_name('optix_acoustic_trace.ptx'))}
    if binaries != pair:
        raise ValueError('Mismatched core/PTX pair')
    files = [*sources(split), replay.PLAN, replay.profiles.PLAN, replay.fixture.FIXTURE,
             replay.fixture.RIG, replay.fixture.MESH, replay.base.DECODER,
             Path(replay.base.__file__), Path(replay.fixture.__file__), Path(replay.profiles.__file__),
             Path(replay.profiles.shared.__file__),
             *(Path(__file__).parents[1] / rel for rel in
               ('replay/subdelay.py', 'tracks/trajectory.py', 'tracks/domain.py',
                'geometry/surfaces.py', 'geometry/form.py', 'geometry/fixture_detail.py')),
             *sorted((core / 'bindings/python/acoustic_sim').glob('*.py'))]
    if domain == 'extended':
        files.append(replay.PLAN.parent / 'play2_16x_extended.yaml')
    _, profile_hashes = replay.profiles.load()
    return dict(schema='marissim.16x.inputs.v1', split=split, domain=domain,
                recording=desc['recording'], settings=data, fixture=params, scene=desc,
                packets=[dict(packet_key=k, **q) for k, q in zip(replay.packet_keys(domain), packets, strict=True)],
                profile_hashes=profile_hashes, binaries=binaries,
                files={str(p): sha(p) for p in files},
                frames=[dict(raw_id=i, time_s=float(t), pose=pose.tolist(), reset=reset, requested=i in wanted)
                        for i, pose, t, reset in zip(ids, poses, times, resets(ids), strict=True)],
                realization_note=('Fast sediment support and independent random streams changed; slow keys 2..9 retained. '
                                  'Finite recording reservoir, not infinite steady state.' if domain == 'extended' else 'Original nine packets.'))
