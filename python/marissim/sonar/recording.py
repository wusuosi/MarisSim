"""Real recording loaders.

Every dataset is exposed as a :class:`Recording`: an ordered list of sonar pings
with absolute timestamps, plus whatever auxiliary streams exist (camera frames,
a measured trajectory). Nothing here estimates or corrects anything -- the
loaders only report what the files actually contain, and refuse to invent
metadata that is missing.
"""
from __future__ import annotations

import csv
import json
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[3]
DATA = ROOT / '真实数据'

# plane220261111.conf is the only file that states the native capture grid.
PLANE_GRID = {'num_range_bins': 377, 'num_beams': 512, 'range_min_m': 0.0,
                  'range_max_m': 1.4951902739909404, 'azimuth_min_deg': -65.0, 'azimuth_max_deg': 65.0,
                  'elevation_fov_deg': 20.0}

# The ROS ping_image export is 352 x (4 gain bytes + 256 samples).
# Only the array dimensions are known. This nominal grid is a fallback for
# the generic loader. The calibrated replay supplies its own grid explicitly.
PLAY_GRID_ASSUMED = {'num_range_bins': 352, 'num_beams': 256, 'range_min_m': 0.0,
                         'range_max_m': 1.4091138633098887, 'azimuth_min_deg': -65.0, 'azimuth_max_deg': 65.0,
                         'elevation_fov_deg': 20.0}


# Validated Play 2/5 fixture only, distinct from the generic loader fallback.
FIXTURE_SHAPE = (352, 256)
FIXTURE_DR_M = 1.02 / FIXTURE_SHAPE[0]


def decode_play(raw: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Return beam bytes and little-endian row gain from play2/5/8, retaining the raw scale.

    The driver can publish different pixel formats. Use only for these 8-bit
    gain-prefixed recordings, never for the independently exported plane data.
    """
    raw = np.asarray(raw)
    if raw.dtype != np.uint8 or raw.shape[-2:] != (352, 260):
        raise ValueError(f'Expected play ping uint8[...,352,260], got {raw.dtype} {raw.shape}')
    gain = np.ascontiguousarray(raw[..., :4]).view('<u4')[..., 0]
    if np.any(gain == 0) or np.any(gain >= (1 << 24)):
        raise ValueError('Missing or invalid play row gain')
    return raw[..., 4:], gain


def read_play(path: Path) -> tuple[np.ndarray, np.ndarray]:
    with Image.open(path) as im:
        if im.mode != 'L':
            raise ValueError(f'Expected 8-bit mono ping in {path}')
        return decode_play(np.asarray(im))


@dataclass
class Recording:
    """An ordered sonar sequence with optional auxiliary streams."""

    name: str
    grid: dict
    grid_is_measured: bool
    frames: list
    timestamps: np.ndarray
    sonar_paths: list
    camera_paths: list = field(default_factory=list)
    trajectory: np.ndarray | None = None
    trajectory_source: str | None = None
    notes: list = field(default_factory=list)

    def __len__(self):
        return len(self.sonar_paths)

    def load(self, i: int) -> np.ndarray:
        """Sonar ping ``i`` as float32 in [0, 1]."""
        if self.name in ('hit_server_play2', 'hit_server_play5', 'hit_server_play8'):
            return read_play(self.sonar_paths[i])[0].astype(np.float32) / 255.0
        return load_gray(self.sonar_paths[i])

    def load_many(self, indices) -> np.ndarray:
        return np.stack([self.load(int(i)) for i in indices])

    def index_of(self, name: str) -> int:
        return next(i for i, p in enumerate(self.sonar_paths) if p.name == name)


def load_gray(path: Path) -> np.ndarray:
    with Image.open(path) as im:
        return np.asarray(im.convert('L'), np.float32) / 255.0


def _timestamp_from_stem(stem: str) -> float:
    seconds, nanos = stem.split('_')
    return int(seconds) + int(nanos) / 1e9


def load_plane() -> Recording:
    """plane220261111: 3617 continuous pings, grid stated in the .conf file."""
    folder = DATA / 'plane220261111'
    paths = sorted(folder.glob('*.png'))
    if not paths:
        raise FileNotFoundError(folder)
    timestamps = np.array([_timestamp_from_stem(p.stem) for p in paths])
    if not np.all(np.diff(timestamps) > 0):
        raise ValueError('plane timestamps are not strictly increasing')
    return Recording(name='plane220261111', grid=dict(PLANE_GRID), grid_is_measured=True,
                     frames=list(range(len(paths))), timestamps=timestamps, sonar_paths=paths,
                     notes=['Grid from plane220261111.conf (377x512, 0-1.4952 m, +-65 deg).',
                            'No sensor trajectory is supplied with this dataset.'])


def load_play(tag: str) -> Recording:
    """hit_server_play{2,5,8}: paired camera + sonar, grid not stated in any file."""
    folder = DATA / f'hit_server_{tag}'
    with (folder / 'synchronization_matches.csv').open() as handle:
        rows = list(csv.DictReader(handle))
    sonar_paths = [folder / 'sonar' / r['sonar_image'] for r in rows]
    camera_paths = [folder / 'camera_refracted' / r['camera_image'] for r in rows]
    missing = [p for p in sonar_paths + camera_paths if not p.is_file()]
    if missing:
        raise FileNotFoundError(missing[0])
    timestamps = np.array([int(r['sonar_utc_unix_ns']) / 1e9 for r in rows])
    notes = ['Each row starts with four gain bytes followed by 256 beams.',
             'Range and angles are nominal assumptions. See the replay configuration for the fitted grid.',
             'sonar_utc_unix_ns is a camera-anchored target time, not an independently measured acoustic time.']
    grid = dict(PLAY_GRID_ASSUMED)
    if tag in ('play2', 'play5'):
        fitted = json.loads((ROOT / 'configs/sim2real/play_rig.json').read_text())['grid']
        grid.update(range_min_m=fitted['range_min_m'], range_max_m=fitted['range_max_m'],
                    azimuth_min_deg=-fitted['azimuth_fov_deg']/2,
                    azimuth_max_deg=fitted['azimuth_fov_deg']/2,
                    elevation_fov_deg=fitted['elevation_fov_deg'])
        notes[1] = ('Play2 and play5 use the shared estimated range, azimuth and geometric '
                    'elevation envelope. The replay profile specifies the vertical response.')
    summary = json.loads((folder / 'alignment_summary.json').read_text())
    notes.append(f'Pairing offset {summary.get("sonar_offset_ms")} ms '
                 f'({summary.get("sonar_offset_status")}); cross-sensor timing accuracy is unverified.')

    trajectory = None
    trajectory_source = None
    tum = folder / 'trajectory.tum'
    if tum.is_file():
        raw = np.loadtxt(tum)
        if raw.ndim != 2 or raw.shape[1] != 8:
            raise ValueError('trajectory.tum must have 8 columns')
        if len(raw) != len(sonar_paths):
            raise ValueError(f'trajectory.tum has {len(raw)} rows for {len(sonar_paths)} pings')
        trajectory = raw
        trajectory_source = 'trajectory.tum'
        # The file carries no frame id, so pairing is by row order. Verify that the
        # relative timing agrees with the sonar timestamps before trusting the order.
        tum_span = raw[-1, 0] - raw[0, 0]
        sonar_span = timestamps[-1] - timestamps[0]
        if abs(tum_span - sonar_span) > 0.05:
            raise ValueError(f'trajectory span {tum_span:.3f}s does not match sonar span {sonar_span:.3f}s')
        notes.append(f'trajectory.tum: {len(raw)} rows, one per ping, paired by row order '
                     f'(span matches to {abs(tum_span - sonar_span) * 1000:.1f} ms). '
                     'Its frame, scale and origin are not documented in the dataset.')
    return Recording(name=f'hit_server_{tag}', grid=grid, grid_is_measured=False,
                     frames=list(range(len(sonar_paths))), timestamps=timestamps,
                     sonar_paths=sonar_paths, camera_paths=camera_paths,
                     trajectory=trajectory, trajectory_source=trajectory_source, notes=notes)


def load(name: str) -> Recording:
    if name in ('plane', 'plane220261111'):
        return load_plane()
    if name in ('play2', 'play5', 'play8'):
        return load_play(name)
    raise ValueError(f'unknown recording {name!r}')
