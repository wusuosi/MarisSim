"""High-level Python environment wrapper for MarisSim (UE 5.9 + Rust runtime + OptiX FLS)."""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
from typing import Any
import uuid

import numpy as np

from .ipc_client import (
    MSG_CONFIGURE_SENSOR,
    MSG_HELLO,
    MSG_INJECT_FAULT,
    MSG_LIST_LEVELS,
    MSG_LOAD_LEVEL,
    MSG_RESET,
    MSG_SET_LIGHTS,
    MSG_SET_OCEAN_CURRENT,
    MSG_SET_POSE,
    MSG_SET_THRUSTERS,
    MSG_SET_WATER_CLARITY,
    MSG_SHUTDOWN,
    MSG_SPAWN_VEHICLE,
    MSG_STEP,
    MarisIpcClient,
)

MARISSIM_ROOT = Path(__file__).resolve().parents[2]


def _resolve_ue_editor() -> Path:
    if "UE59_EDITOR_BIN" in os.environ:
        return Path(os.environ["UE59_EDITOR_BIN"])
    if "UE59_ROOT" in os.environ:
        return Path(os.environ["UE59_ROOT"]) / "Engine" / "Binaries" / "Linux" / "UnrealEditor"
    home_cand = Path.home() / "UE" / "5.9.0-preview2" / "Engine" / "Binaries" / "Linux" / "UnrealEditor"
    if home_cand.is_file():
        return home_cand
    which_ed = shutil.which("UnrealEditor")
    return Path(which_ed) if which_ed else home_cand


DEFAULT_UE_EDITOR = _resolve_ue_editor()
DEFAULT_UPROJECT = MARISSIM_ROOT / "unreal" / "MarisSim.uproject"


class MarisEnv:
    """Deterministic step-locked MarisSim simulation session over zero-copy UDS+SHM IPC."""

    def __init__(
        self,
        ue_map: str = "/UEAcousticBridge/Maps/CalibrationPool",
        session_id: str | None = None,
        show_viewport: bool = False,
        res_x: int = 640,
        res_y: int = 480,
        fixed_fps: int = 50,
        startup_timeout_s: float = 45.0,
    ) -> None:
        self.session_id = session_id or f"ms_{uuid.uuid4().hex[:10]}"
        self.fixed_fps = fixed_fps
        self.ue_map = ue_map

        env = os.environ.copy()
        env.setdefault("DISPLAY", ":1")
        core_so = MARISSIM_ROOT / "acoustic_core" / "build" / "libacoustic_core.so"
        runtime_so = MARISSIM_ROOT / "runtime" / "target" / "release" / "libmaris_runtime.so"
        if core_so.is_file():
            env.setdefault("ACOUSTIC_CORE_LIB", str(core_so))
        if runtime_so.is_file():
            env.setdefault("MARIS_RUNTIME_LIB", str(runtime_so))

        cmd = [
            str(DEFAULT_UE_EDITOR),
            str(DEFAULT_UPROJECT),
            ue_map,
            "-game",
            "-unattended",
            "-nosplash",
            "-nosound",
            "-NoCrashDialog",
            "-UseFixedTimeStep",
            f"-FPS={fixed_fps}",
            f"-ResX={res_x}",
            f"-ResY={res_y}",
            f"-MarisSession={self.session_id}",
            "-LOG=MarisSimUE.log",
        ]

        if not show_viewport:
            cmd.extend(["-RenderOffscreen", "-MarisSensorsOnly", "-NoVSync"])
        self._proc = subprocess.Popen(
            cmd,
            env=env,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        try:
            self.client = MarisIpcClient(self.session_id, timeout_s=startup_timeout_s)
            self.hello_info = self.client.rpc(MSG_HELLO, {})
        except Exception:
            self.close()
            raise

    def spawn_vehicle(
        self,
        agent_id: str = "rov0",
        vehicle_config: str = "vehicles/bluerov2_heavy_8t.json",
        pose: list[float] | tuple[float, ...] = (-4.2, 0.0, -2.5, 0.0, 0.0, 0.0),
        sensors: list[dict[str, Any]] | None = None,
        *,
        kinematic_replay: bool = False,
    ) -> dict[str, Any]:
        """Opt in to a kinematic sensor carrier for replay of recorded poses."""
        cfg_path = Path(vehicle_config)
        if not cfg_path.is_absolute():
            cfg_path = MARISSIM_ROOT / "configs" / vehicle_config
        vehicle_json = cfg_path.read_text(encoding="utf-8")
        payload = {
            "agent_id": agent_id,
            "vehicle_json": vehicle_json,
            "pose": [float(v) for v in pose],
            "sensors": sensors or [],
            "kinematic_replay": kinematic_replay,
        }
        reply = self.client.rpc(MSG_SPAWN_VEHICLE, payload)
        self.client.refresh_slots()
        return reply

    def set_water_clarity(self, clarity: str) -> dict[str, Any]:
        return self.client.rpc(MSG_SET_WATER_CLARITY, {"clarity": clarity})

    def list_levels(self) -> list[dict[str, Any]]:
        """Discover available UE levels in the project and enabled environment plugins."""
        ack = self.client.rpc(MSG_LIST_LEVELS, {})
        levels = ack.get("levels", [])
        return list(levels) if isinstance(levels, list) else []

    def load_level(
        self,
        ue_map_path: str,
        water_clarity: str | None = None,
        spawn: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        """Switch UE map at runtime without tearing down the UDS IPC session."""
        payload: dict[str, Any] = {"ue_map_path": ue_map_path}
        if water_clarity is not None:
            payload["water_clarity"] = str(water_clarity)
        if spawn is not None:
            spawn_cfg = dict(spawn)
            if "vehicle_json" not in spawn_cfg:
                vcfg = spawn_cfg.get("vehicle_config", "vehicles/bluerov2_heavy_8t.json")
                cfg_path = MARISSIM_ROOT / "configs" / str(vcfg)
                if cfg_path.exists():
                    spawn_cfg["vehicle_json"] = cfg_path.read_text(encoding="utf-8")
            payload["spawn"] = spawn_cfg
        ack = self.client.rpc(MSG_LOAD_LEVEL, payload)
        self.client._slots.clear()
        self.client.refresh_slots()
        return ack

    def set_pose(self, agent_id: str, pose: list[float] | tuple[float, ...]) -> dict[str, Any]:
        return self.client.rpc(MSG_SET_POSE, {"agent_id": agent_id, "pose": [float(v) for v in pose]})

    def set_ocean_current(self, agent_id: str, current_mps: list[float] | tuple[float, ...]) -> dict[str, Any]:
        return self.client.rpc(
            MSG_SET_OCEAN_CURRENT,
            {"agent_id": agent_id, "current_mps": [float(v) for v in current_mps]},
        )

    def reset(
        self,
        agent_id: str = "*",
        pose: list[float] | tuple[float, ...] | None = None,
        clarity: str | None = None,
        current_mps: list[float] | tuple[float, ...] | None = None,
        lights_enabled: bool = False,
    ) -> dict[str, Any]:
        payload: dict[str, Any] = {"agent_id": agent_id, "lights_enabled": bool(lights_enabled)}
        if pose is not None:
            payload["pose"] = [float(v) for v in pose]
        if clarity is not None:
            payload["clarity"] = clarity
        if current_mps is not None:
            payload["current_mps"] = [float(v) for v in current_mps]
        return self.client.rpc(MSG_RESET, payload)

    def set_thrusters(self, agent_id: str, thrusters: list[float] | np.ndarray) -> dict[str, Any]:
        return self.client.rpc(
            MSG_SET_THRUSTERS,
            {"agent_id": agent_id, "thrusters": [float(v) for v in thrusters]},
        )

    def set_lights(
        self,
        agent_id: str = "rov0",
        enabled: bool = True,
        intensity: float = 12000.0,
        cone_deg: float = 42.0,
    ) -> dict[str, Any]:
        return self.client.rpc(
            MSG_SET_LIGHTS,
            {
                "agent_id": agent_id,
                "enabled": bool(enabled),
                "intensity": float(intensity),
                "cone_deg": float(cone_deg),
            },
        )

    def configure_sensor(self, agent_id: str, sensor_id: str, **kwargs: Any) -> dict[str, Any]:
        payload = {"agent_id": agent_id, "sensor_id": sensor_id, **kwargs}
        return self.client.rpc(MSG_CONFIGURE_SENSOR, payload)

    def inject_fault(
        self,
        agent_id: str,
        sensor_id: str,
        drop_frame_prob: float = 0.0,
        dead_beam_start: int = 0,
        dead_beam_count: int = 0,
        interference_amp: float = 0.0,
        extra_noise: float = 0.0,
    ) -> dict[str, Any]:
        return self.client.rpc(
            MSG_INJECT_FAULT,
            {
                "agent_id": agent_id,
                "sensor_id": sensor_id,
                "drop_frame_prob": float(drop_frame_prob),
                "dead_beam_start": int(dead_beam_start),
                "dead_beam_count": int(dead_beam_count),
                "interference_amp": float(interference_amp),
                "extra_noise": float(extra_noise),
            },
        )

    def step(
        self,
        thrusters: dict[str, list[float] | np.ndarray] | None = None,
        dt: float = 0.02,
        copy_shm: bool = False,
    ) -> dict[str, Any]:
        payload: dict[str, Any] = {"dt": float(dt)}
        if thrusters:
            payload["thrusters"] = {
                k: [float(v) for v in vals] for k, vals in thrusters.items()
            }
        ack = self.client.rpc(MSG_STEP, payload)
        out: dict[str, Any] = {
            "seq_id": int(ack.get("seq_id", 0)),
            "sim_time_s": float(ack.get("sim_time_s", 0.0)),
            "agents": ack.get("agents", {}),
        }
        for agent_id in out["agents"]:
            slots = self.client.read_all_agent_slots(agent_id, copy=copy_shm)
            for s_id, arr in slots.items():
                # Camera SHM buffer is uint8 BGRA -> expose zero-copy RGB view if 4-ch uint8
                if arr.ndim == 3 and arr.shape[2] == 4 and arr.dtype == np.uint8:
                    out["agents"][agent_id][s_id] = arr[:, :, 2::-1]
                else:
                    out["agents"][agent_id][s_id] = arr
        return out

    def close(self) -> None:
        if getattr(self, "client", None) is not None:
            try:
                self.client.rpc(MSG_SHUTDOWN, {})
            except Exception:
                pass
            self.client.close()
        if getattr(self, "_proc", None) is not None:
            try:
                self._proc.wait(timeout=4.0)
            except subprocess.TimeoutExpired:
                self._proc.terminate()
                try:
                    self._proc.wait(timeout=3.0)
                except subprocess.TimeoutExpired:
                    self._proc.kill()

    def __enter__(self) -> "MarisEnv":
        return self

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        self.close()
