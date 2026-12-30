"""Frozen split-specific tracks; frame selection retains each clip's AGC history."""
import json
import numpy as np
from sim2real.tu160_sim2real.replay import base
from sim2real.tu160_sim2real.tracks import inputs as fixture


def timeline(frames=None, split='fit'):
    if split not in base.SPLITS:
        raise ValueError('Expected fit, test or transfer')
    allowed = base.SPLITS[split][1]
    requested = allowed if frames is None else tuple(frames)
    if not requested or any(isinstance(i, (bool, np.bool_)) or not isinstance(i, (int, np.integer))
                            or i not in allowed for i in requested):
        raise ValueError(f'Only {split} frames are allowed')
    wanted = set(map(int, requested))
    active, result = False, []
    allowed_set = set(allowed)
    for i in reversed(allowed):
        if i + 1 not in allowed_set:
            active = False
        active |= i in wanted
        if active:
            result.append(i)
    return tuple(reversed(result)), wanted


def sources(split):
    if split not in base.SPLITS:
        raise ValueError('Unknown split')
    tag = base.SPLITS[split][0]
    if split == 'fit':
        return [fixture.CAMERA, fixture.CLOCK, fixture.RIG, fixture.SCENE]
    return [base.ROOT / f'configs/sim2real/{tag}_fixture.json',
            base.MAIN / f'environments/sim2real/tu160_sim2real/{tag}/trajectory.npz']


def track(split='fit', frames=None):
    ids, _ = timeline(frames, split)
    if split == 'fit':
        desc, poses, times = fixture.trajectory(fixture.assert_fit_only_frames('play2', ids))
    else:
        tag, all_ids = base.SPLITS[split]
        scene_path, path = sources(split)
        desc = json.loads(scene_path.read_text())
        with np.load(path, allow_pickle=False) as z:
            if not np.array_equal(z['raw_id'], base.IDS[tag]) or not np.array_equal(z['raw_id'][z['test']], all_ids):
                raise ValueError('Frozen split mismatch')
            if str(z['recording']) != tag or desc['recording'] != tag:
                raise ValueError('Recording mismatch')
            select = np.isin(z['raw_id'], ids)
            poses = np.asarray(desc['T_pool_from_body']) @ z['T_body_from_sensor'][select]
            times = z['sonar_s'][select].copy()
    rot = poses[:, :3, :3]
    if not (np.isfinite(poses).all() and np.isfinite(times).all() and (np.diff(times) > 0).all()
            and np.allclose(poses[:, 3], [0, 0, 0, 1])
            and np.allclose(rot @ rot.transpose(0, 2, 1), np.eye(3), atol=1e-5)
            and np.allclose(np.linalg.det(rot), 1, atol=1e-5)):
        raise ValueError('Invalid rigid trajectory or ping clock')
    return desc, ids, poses, times


def resets(ids):
    return [j == 0 or ids[j - 1] + 1 != i for j, i in enumerate(ids)]
