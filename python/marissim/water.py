"""Step-locked water_layers are preview-only, excluded from S5 and denoising truth. Positions in SDK metres (+Y left), RGB in [0,1]."""

from __future__ import annotations

from copy import deepcopy
import json
from pathlib import Path

import numpy as np
import yaml

from .ipc_client import MSG_CONFIGURE_SENSOR, MSG_STEP

ROOT = Path(__file__).resolve().parents[2]


def preset(level: int, path=ROOT / "configs/water/realtime.yaml", **changes) -> dict:
    if level not in (1, 2, 3, 4):
        raise ValueError("Use water levels 1 through 4")
    profile = yaml.safe_load(Path(path).read_text(encoding="utf-8"))
    result = {**profile["defaults"], **profile["presets"][level-1]}
    for i, mode in enumerate(("lf", "hf")):
        result[mode] = {}
        for name, values in profile["receiver"].items():
            if not values[2] <= values[i] <= values[3]:
                raise ValueError(f"Receiver parameter out of bounds: {mode}.{name}")
            result[mode][name] = values[i]
    # Profiles saved before spatial variation was introduced keep their old look.
    result.setdefault("patchiness", 0.)
    result.setdefault("patch_m", 1.6)
    # Older preset files predate the independent gas populations.
    for key, default in (("microbubble_share", .02), ("microbubble_decay_per_s", .58),
                         ("bubble_decay_per_s", .58)):
        result.setdefault(key, default)
    unknown = changes.keys() - result.keys()
    if unknown:
        raise ValueError(f"Unknown water parameters {unknown}")
    result.update(changes)
    if not 0 <= result["patchiness"] <= 1 or not .5 <= result["patch_m"] <= 6:
        raise ValueError("Expected patchiness 0..1 and patch_m 0.5..6 metres")
    for key, lo, hi in (("gas_size", .1, 5), ("microbubble_share", 0, 1),
                        ("microbubble_decay_per_s", 0, 10), ("bubble_decay_per_s", 0, 10)):
        value = result[key]
        if type(value) not in (int, float) or not lo <= value <= hi:
            raise ValueError(f"Expected {key} in [{lo}, {hi}]")
    return result


def source(start_m, end_m=None, *, strength=0.6, radius_m=0.15, gas=True):
    """One point, or a line between two world-space endpoints."""
    return dict(start_m=list(start_m), end_m=list(start_m if end_m is None else end_m),
                strength=strength, radius_m=radius_m, gas=gas)


def sensors(width=1280, height=720, mode="LF", range_m=10.0, *, preview=False):
    """Native sensors by default. Set preview=True only for WaterSession."""
    if type(preview) is not bool:
        raise ValueError("Expected an explicit boolean preview flag")
    if mode not in ("LF", "HF") or not 1 <= range_m <= (30 if mode=="HF" else 40):
        raise ValueError("Expected LF (1–40 m) or HF (1–30 m)")
    if not (64 <= width <= 2048 and 64 <= height <= 2048
            and 9*width*height*4+5*512*512*4 < 63*1024**2):
        raise ValueError("Sensor set exceeds supported shape or the 64 MiB IPC segment")
    return [
        dict(type="UnderwaterCamera", id="water_rgb", width=width, height=height,
             fov_deg=90, fixed_ev100=0.6, water_layers=preview, offset_m=[.27, 0, .04]),
        dict(type="OptiXFLSSonar", id="water_fls", mode=mode, range_min_m=.1,
             range_max_m=range_m, range_bins=512, azimuth_bins=512, water_layers=preview,
             offset_m=[.27, 0, -.06]),
    ]


def _stamps(client, agent, names):
    client.refresh_slots()
    return [(client._slots[agent, name].seq_id, client._slots[agent, name].sim_time_ns)
            for name in names]


def s5_sensors(width=1280, height=720, range_m=10.0):
    """Native lab camera and two independent FLS sensors on one STEP clock."""
    camera, lf = sensors(width, height, "LF", range_m)
    _, hf = sensors(width, height, "HF", range_m)
    return [dict(camera, maris_water_view=True, fixed_ev100=4.5),
            dict(lf, id="water_lf"), dict(hf, id="water_hf")]


def read_s5(client, ack, agent, rig):
    """Read the three native slots. No preview planes or denoising truth."""
    camera, lf, hf = rig
    names = [item["id"] for item in rig]
    layouts = ack["agents"][agent].get("water_sensors", {})
    tick = ack.get("water_tick")
    if not tick or len(set(names)) != 3 or not camera.get("maris_water_view"):
        raise ValueError("Expected a live native S5 rig")
    for item, mode in zip(rig, (None, "LF", "HF")):
        layout = layouts.get(item["id"], {})
        if (item.get("water_layers") or layout.get("preview_only")
                or layout.get("water_tick") != tick):
            raise ValueError("Missing native water step or preview-only output")
        if mode is None:
            expected = dict(layout="maris_water_view_bgra8_v1", height=item["height"], width=item["width"])
        else:
            if layout.get("faults_enabled") is not False:
                raise ValueError("S5 requires fault injection disabled")
            expected = dict(layout="native_medium_v2", channels=1, mode=mode, rows=item["range_bins"],
                            beams=item["azimuth_bins"], min_m=item["range_min_m"], max_m=item["range_max_m"])
        for key, value in expected.items():
            got = layout.get(key)
            if got != value and not (key in ("min_m", "max_m") and isinstance(got, (float, int))
                                     and np.isclose(got, value, rtol=1e-6, atol=0)):
                raise ValueError(f"Unexpected {item['id']} {key}")
    before = _stamps(client, agent, names)
    seq, ns = before[0]
    if (seq < 1 or seq != ack["seq_id"] or abs(ns-round(ack["sim_time_s"]*1e9)) > 1
            or any(stamp != (seq, ns) for stamp in before)):
        raise RuntimeError("Stale S5 slot")
    slots = [client.read_slot_view(agent, name, copy=True) for name in names]
    if _stamps(client, agent, names) != before or any(s != seq for _, s in slots):
        raise RuntimeError("S5 slots changed during copy")
    bgra, low, high = [slot[0] for slot in slots]
    if bgra.shape != (camera["height"], camera["width"], 4) or bgra.dtype != np.uint8:
        raise ValueError("Unexpected native BGRA shape or type")
    for image, item in ((low, lf), (high, hf)):
        if (image.shape != (1, item["range_bins"], item["azimuth_bins"])
                or image.dtype != np.float32 or not np.isfinite(image).all()):
            raise ValueError("Expected one finite native FLS plane")
    return dict(rgb=bgra[:, :, 2::-1].copy(), lf=low[0], hf=high[0],
                seq_id=seq, sim_time_ns=ns, water_tick=tick)


def read_pair(client, ack, agent, camera, sonar):
    """STEP's acknowledgement alone is not evidence that either sensor wrote."""
    layouts = ack.get("agents", {}).get(agent, {}).get("water_sensors", {})
    rgb_layout, fls_layout = layouts.get(camera, {}), layouts.get(sonar, {})
    if (rgb_layout.get("layout") != "rgb_reference_z_silt_gas_v1" or
            fls_layout.get("layout") != "raw_native_then_wet_silt_gas_shadow_v1"):
        raise ValueError("Missing water layer signatures for this step")
    names = [camera, sonar]
    before = _stamps(client, agent, names)
    seq, ns = before[0]
    if (before[1] != before[0] or seq != ack["seq_id"] or seq < 1
            or abs(ns - round(ack["sim_time_s"]*1e9)) > 1):
        raise RuntimeError(f"Stale sensor frame at step {ack['seq_id']}: {before}")
    (cam, a), (fls, b) = [client.read_slot_view(agent, name, copy=True) for name in names]
    if (a, b) != (seq, seq) or _stamps(client, agent, names) != before:
        raise RuntimeError("Sensor data changed during the copy")
    if (cam.shape != (9, rgb_layout["height"], rgb_layout["width"])
            or fls.shape != (fls_layout["channels"], fls_layout["rows"], fls_layout["beams"])
            or fls.shape[0] < 5
            or cam.dtype != np.float32 or fls.dtype != np.float32):
        raise ValueError("Missing paired water_layers on camera or FLS")
    return dict(preview_only=True, rgb=cam[:3].transpose(1, 2, 0), reference_rgb=cam[3:6].transpose(1, 2, 0),
                depth_m=cam[6], silt_tau=cam[7], bubble_tau=cam[8],
                reference_fls=fls[0], fls=fls[-4], silt_fls=fls[-3], bubble_fls=fls[-2],
                shadow=fls[-1], seq_id=seq, sim_time_ns=ns)


class WaterSession:
    """Preview-only. Spawn with sensors(preview=True). One driver per IPC session."""
    def __init__(self, env, rig, config, agent="rov0"):
        if len(rig) != 2 or any(s.get("water_layers") is not True for s in rig):
            raise ValueError("WaterSession requires an explicit preview-only rig")
        self.env, self.agent, self.rig = env, agent, deepcopy(rig)
        self.last_seq = self.last_ns = self.last_tick = None
        self.configure(config, restart=True)

    def configure(self, config, restart=False):
        data = deepcopy(config)
        json.dumps(data, allow_nan=False)
        ack = self.env.client.rpc(MSG_CONFIGURE_SENSOR, {"water_field": dict(data, restart=restart)})
        if ack.get("water_enabled") is not data["enabled"]:
            raise RuntimeError("UE failed to confirm water configuration")
        if restart or not data["enabled"] or getattr(self, "config", {}).get("seed") != data.get("seed"):
            self.last_tick = None
        self.config = data

    def step(self, dt=None, thrust=None):
        step_s = 1/self.env.fixed_fps
        if dt is None:
            dt = step_s
        elif not np.isclose(dt, step_s):
            raise ValueError("Water dt must match UE fixed_fps")
        if not .001 <= dt <= .25:
            raise ValueError("dt must be between 1 and 250 ms")
        action = {} if thrust is None else {self.agent: [float(v) for v in thrust]}
        ack = self.env.client.rpc(MSG_STEP, {"dt": dt, "thrusters": action})
        if self.config["enabled"] and "water_tick" not in ack:
            raise RuntimeError("Water field did not advance")
        cam, sonar = self.rig
        if self.last_seq is not None and ack["seq_id"] != self.last_seq+1:
            raise RuntimeError("Repeated or skipped STEP sequence")
        if self.last_tick is not None and ack.get("water_tick") != self.last_tick+1:
            raise RuntimeError("Water tick discontinuity")
        frame = read_pair(self.env.client, ack, self.agent, cam["id"], sonar["id"])
        if self.last_ns is not None and abs(frame["sim_time_ns"]-self.last_ns-dt*1e9)>2:
            raise RuntimeError("Discontinuous sensor clock")
        if (frame["depth_m"].shape != (cam["height"], cam["width"])
                or frame["fls"].shape != (sonar["range_bins"], sonar["azimuth_bins"])):
            raise RuntimeError("Sensor shapes differ from requested rig")
        actual = ack["agents"][self.agent]["water_sensors"][sonar["id"]]
        if (actual["mode"] != sonar["mode"] or not np.isclose(actual["max_m"], sonar["range_max_m"])
                or not np.isclose(actual["min_m"], sonar["range_min_m"])):
            raise RuntimeError("FLS mode or range differs from requested rig")
        meta = dict(preview_only=True, config=self.config, rig=self.rig, agent=self.agent, telemetry=ack["agents"][self.agent],
                    dt=dt, commands=action, water_tick=ack.get("water_tick"),
                    clouds=ack.get("water_clouds", 0), recycled=ack.get("water_dropped", 0),
                    response="uncalibrated_receiver_approximation", coordinates="RHS metres +Y left")
        frame["metadata"] = json.dumps(meta, ensure_ascii=False, allow_nan=False)
        self.last_seq, self.last_ns, self.last_tick = frame["seq_id"], frame["sim_time_ns"], ack.get("water_tick")
        return frame


def save_frame(directory, frame):
    """Save a preview-only capture with its provenance."""
    if frame.get("preview_only") is not True:
        raise ValueError("Expected preview-only water frame")
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / f"{frame['seq_id']:09d}.npz"
    with path.open("xb") as f:
        np.savez(f, **frame)
    return path
