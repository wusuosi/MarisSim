"""Copy native SceneGT, IQ, display and receiver state before buffer reuse."""
from copy import deepcopy
from dataclasses import asdict

import numpy as np


def capture(sensor, pose, *, noise_seed=None, reset=False, restore=None, scene_id=None, advanced=None):
    """Use the native fork and explicit state. No Python receiver or preview layers."""
    if noise_seed is not None and (type(noise_seed) is not int or not 0 <= noise_seed < 2**32):
        raise ValueError("Expected uint32 noise seed")
    if not scene_id or advanced is None:
        raise ValueError("Provide a scene ID and the active advanced physics descriptor")
    from acoustic_sim import AcousticOutputFlags as Flags
    mask = Flags.POLAR_INTENSITY | Flags.BEAM_IQ | Flags.GT_RANGE_NORMAL | Flags.GT_SEMANTIC_INSTANCE
    before = restore if restore is not None else getattr(sensor, "_pair_previous", None)
    ping = sensor.render_ping(pose, output_mask=mask, clean=True, noise_seed=noise_seed,
                              reset=reset, restore=restore)
    if ping.get("preview_only") or ping.get("water_layers"):
        raise ValueError("preview-only water layers cannot supply denoising truth")
    if "receiver_state" not in ping:
        raise ValueError("display pairs require receiver_calibration")
    mapping = {"clean_iq": "clean_iq", "noisy_iq": "beam_iq",
               "clean_polar": "clean_polar", "noisy_polar": "polar_intensity",
               "clean_display_fixed": "clean_fixed", "clean_display_free": "clean_free",
               "noisy_display": "noisy_display"}
    gt, labels = ping["gt_range_normal"], ping["gt_semantic_instance"]
    surface = ping["gt_surface"]
    shape = gt.shape[:2]
    state = ping["receiver_state"]
    if state.next_ping == 1:
        before = None
    elif before is None or before.next_ping+1 != state.next_ping:
        raise ValueError("Discontinuous native pairs. Reset or restore a snapshot")
    sensor._pair_previous = deepcopy(state)
    if (gt.shape != (*shape, 4) or labels.shape != (*shape, 2) or surface.shape != gt.shape
            or any(ping[k].shape != shape for k in mapping.values())
            or not all(np.isfinite(a).all() for a in [gt, surface, state.noisy_gain, state.free_gain,
                                                       *(ping[k] for k in mapping.values())])):
        raise ValueError("Invalid native pair")
    result = {key: ping[value].copy() for key, value in mapping.items()}
    result.update(range_m=gt[..., 0].copy(), normal_world=gt[..., 1:].copy(),
                  visible=gt[..., 0] > 0, semantic_instance=labels.copy(),
                  material_id=surface[..., 0].astype(np.uint32), roughness_m=surface[..., 1].copy(),
                  impedance_rayl=surface[..., 2].copy(), peak_pressure=surface[..., 3].copy(),
                  noisy_gain=state.noisy_gain.copy(), clean_gain_fixed=state.noisy_gain.copy(),
                  clean_gain_free=state.free_gain.copy(), state_after=state, state_before=deepcopy(before),
                  scene_id=scene_id, pose_flu_m=np.asarray(pose.transform_4x4).copy(),
                  linear_vel_mps=list(pose.linear_vel_mps), angular_vel_radps=list(pose.angular_vel_radps),
                  advanced_physics=advanced.as_dict(),
                  sensor_config=asdict(sensor._cfg), noise_seed=state.seed, noise_ping=state.next_ping-1,
                  timestamp_s=pose.timestamp_sec, units=dict(iq="relative complex pressure",
                  display="uint8 DN", gain="pressure ratio", polar="DN / 255"))
    return result
