"""Gymnasium-compatible MarisSim RL Environment & Opto-Acoustic Domain Randomizer."""

from __future__ import annotations

import math
from typing import Any

import numpy as np

from .env import MarisEnv

try:
    import gymnasium as gym
    from gymnasium import spaces

    HAS_GYMNASIUM = True
except ImportError:  # pragma: no cover - lightweight fallback when gymnasium is not installed
    HAS_GYMNASIUM = False

    class _FallbackEnv:
        def reset(self, *, seed: int | None = None, options: dict[str, Any] | None = None):
            return None, {}

    class _FallbackBox:
        def __init__(self, low, high, shape, dtype=np.float32):
            self.low = np.broadcast_to(np.asarray(low, dtype=dtype), shape)
            self.high = np.broadcast_to(np.asarray(high, dtype=dtype), shape)
            self.shape = tuple(shape)
            self.dtype = np.dtype(dtype)

    class _FallbackSpaces:
        Box = _FallbackBox

    class _GymShim:
        Env = _FallbackEnv

    gym = _GymShim()  # type: ignore[assignment]
    spaces = _FallbackSpaces()  # type: ignore[assignment]


CLARITY_PRESETS = ("PoolClear", "OpenOcean", "CoastalHarbor", "TurbidEstuary", "SiltStorm")


class MarisDomainRandomizer:
    """Randomizes optical water clarity, LED illumination, 3D currents, and sonar faults."""

    def __init__(self, seed: int = 42, enable_faults: bool = False) -> None:
        self.rng = np.random.default_rng(seed)
        self.enable_faults = enable_faults

    def sample(self) -> dict[str, Any]:
        clarity = str(self.rng.choice(CLARITY_PRESETS))
        lights_enabled = bool(self.rng.integers(0, 2))
        current_mps = self.rng.uniform(-0.25, 0.25, size=3).tolist()
        current_mps[2] *= 0.25
        dead_start, dead_count, extra_noise = 0, 0, 0.0
        if self.enable_faults and self.rng.random() < 0.35:
            dead_start = int(self.rng.integers(100, 380))
            dead_count = int(self.rng.integers(12, 32))
            extra_noise = float(self.rng.uniform(0.0, 0.06))
        return {
            "clarity": clarity,
            "lights_enabled": lights_enabled,
            "current_mps": [round(float(x), 3) for x in current_mps],
            "dead_beam_start": dead_start,
            "dead_beam_count": dead_count,
            "extra_noise": extra_noise,
        }


def _quat_to_yaw_rad(q_xyzw: list[float] | np.ndarray) -> float:
    x, y, z, w = float(q_xyzw[0]), float(q_xyzw[1]), float(q_xyzw[2]), float(q_xyzw[3])
    return math.atan2(2.0 * (w * z + x * y), 1.0 - 2.0 * (y * y + z * z))


class MarisGymEnv(gym.Env):
    """Gymnasium RL wrapper for BlueROV2 (6T or Heavy 8T) in MarisSim UE 5.9."""

    metadata = {"render_modes": []}

    def __init__(
        self,
        ue_map: str = "/UEAcousticBridge/Maps/CalibrationPool",
        vehicle: str = "heavy_8t",
        domain_randomize: bool = True,
        enable_fault_rand: bool = False,
        max_steps: int = 120,
        target_pos_m: tuple[float, float, float] = (4.5, 0.0, -2.5),
        seed: int = 42,
    ) -> None:
        super().__init__()
        self.ue_map = ue_map
        self.vehicle_mode = vehicle
        self.vehicle_cfg = (
            "vehicles/bluerov2_standard_6t.json"
            if vehicle == "standard_6t"
            else "vehicles/bluerov2_heavy_8t.json"
        )
        self.num_thrusters = 6 if vehicle == "standard_6t" else 8
        self.domain_randomize = domain_randomize
        self.randomizer = MarisDomainRandomizer(seed=seed, enable_faults=enable_fault_rand)
        self.max_steps = max_steps
        self.target_pos = np.array(target_pos_m, dtype=np.float32)
        self.range_max_m = 15.0

        self.action_space = spaces.Box(
            low=-1.0, high=1.0, shape=(self.num_thrusters,), dtype=np.float32
        )
        # 16 FLS sectors + min_front + depth + dvl(3) + gyro(3) + accel(3) + pos(3) + yaw(1) = 31
        self.observation_space = spaces.Box(
            low=-np.inf, high=np.inf, shape=(31,), dtype=np.float32
        )

        self._env: MarisEnv | None = None
        self._step_idx = 0
        self._last_domain: dict[str, Any] = {}
        self._prev_dist = 0.0

    def _ensure_started(self) -> None:
        if self._env is not None:
            return
        self._env = MarisEnv(ue_map=self.ue_map)
        sensors = [
            {
                "type": "UnderwaterCamera",
                "id": "rgb_left",
                "offset_m": [0.24, 0.06, 0.04],
                "width": 256,
                "height": 256,
            },
            {
                "type": "OptiXFLSSonar",
                "id": "fls_lf",
                "offset_m": [0.25, 0.0, -0.02],
                "mode": "LF",
                "backend": "ELEMENT_HQ",
                "range_bins": 512,
                "azimuth_bins": 512,
                "range_max_m": self.range_max_m,
                "output_gt": True,
                "output_decomp": True,
                "output_range_normal": True,
            },
        ]
        self._env.spawn_vehicle(
            agent_id="rov0",
            vehicle_config=self.vehicle_cfg,
            pose=[-4.2, 0.0, -2.5, 0.0, 0.0, 0.0],
            sensors=sensors,
        )
        for _ in range(8):
            self._env.step()

    def _extract_obs(self, st: dict[str, Any]) -> tuple[np.ndarray, float, np.ndarray]:
        tel = st["agents"]["rov0"]
        fls = tel["fls_lf"]
        polar = fls[0]
        gt_range = fls[5]

        sectors = polar.reshape(512, 16, 32).mean(axis=(0, 2)).astype(np.float32)
        valid_r = gt_range[(gt_range > 0.25) & (gt_range <= self.range_max_m)]
        min_front_m = float(np.percentile(valid_r, 2.0)) if valid_r.size > 0 else self.range_max_m
        min_front_norm = np.float32(np.clip(min_front_m / self.range_max_m, 0.0, 1.0))

        depth_m = np.float32(tel["depth"]["depth_m"])
        dvl_v = np.array(tel["dvl"]["vel_body_mps"], dtype=np.float32)
        gyro = np.array(tel["imu"]["gyro_rps"], dtype=np.float32)
        accel = np.array(tel["imu"]["accel_mps2"], dtype=np.float32)
        pos = np.array(tel["gt_pos_m"], dtype=np.float32)
        yaw = np.float32(_quat_to_yaw_rad(tel["gt_quat_xyzw"]))

        obs = np.concatenate([
            sectors,
            np.array([min_front_norm, depth_m], dtype=np.float32),
            dvl_v,
            gyro,
            accel,
            pos,
            np.array([yaw], dtype=np.float32),
        ]).astype(np.float32)
        return obs, min_front_m, pos

    def reset(
        self,
        *,
        seed: int | None = None,
        options: dict[str, Any] | None = None,
    ) -> tuple[np.ndarray, dict[str, Any]]:
        super().reset(seed=seed)
        if seed is not None:
            self.randomizer = MarisDomainRandomizer(seed=seed, enable_faults=self.randomizer.enable_faults)
        self._ensure_started()
        assert self._env is not None

        self._step_idx = 0
        pose = (options or {}).get("pose", [-4.2, 0.0, -2.5, 0.0, 0.0, 0.0])
        if self.domain_randomize:
            dom = self.randomizer.sample()
        else:
            dom = {
                "clarity": "PoolClear",
                "lights_enabled": False,
                "current_mps": [0.0, 0.0, 0.0],
                "dead_beam_start": 0,
                "dead_beam_count": 0,
                "extra_noise": 0.0,
            }
        self._last_domain = dom

        self._env.reset(
            agent_id="rov0",
            pose=pose,
            clarity=dom["clarity"],
            current_mps=dom["current_mps"],
            lights_enabled=dom["lights_enabled"],
        )
        self._env.inject_fault(
            "rov0",
            "fls_lf",
            dead_beam_start=dom["dead_beam_start"],
            dead_beam_count=dom["dead_beam_count"],
            extra_noise=dom["extra_noise"],
        )
        st = self._env.step()
        obs, min_front_m, pos = self._extract_obs(st)
        self._prev_dist = float(np.linalg.norm(pos - self.target_pos))
        info = {"domain": dom, "min_front_m": min_front_m, "pos_m": pos.tolist()}
        return obs, info

    def step(self, action: np.ndarray) -> tuple[np.ndarray, float, bool, bool, dict[str, Any]]:
        assert self._env is not None
        act = np.clip(np.asarray(action, dtype=np.float32), -1.0, 1.0)
        st = self._env.step(thrusters={"rov0": act.tolist()}, dt=0.02)
        self._step_idx += 1

        obs, min_front_m, pos = self._extract_obs(st)
        cur_dist = float(np.linalg.norm(pos - self.target_pos))
        progress = self._prev_dist - cur_dist
        self._prev_dist = cur_dist

        collision_pen = -5.0 if min_front_m < 0.7 else 0.0
        effort_pen = -0.02 * float(np.mean(act * act))
        reward = 2.0 * progress + collision_pen + effort_pen - 0.01 * abs(float(pos[2]) + 2.5)

        terminated = bool(min_front_m < 0.45 or abs(float(pos[2])) < 0.15)
        truncated = bool(self._step_idx >= self.max_steps)
        info = {
            "domain": self._last_domain,
            "min_front_m": min_front_m,
            "pos_m": pos.tolist(),
            "dist_to_target_m": cur_dist,
        }
        return obs, float(reward), terminated, truncated, info

    def close(self) -> None:
        if self._env is not None:
            self._env.close()
            self._env = None
