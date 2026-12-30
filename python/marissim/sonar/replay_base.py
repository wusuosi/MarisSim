"""Shared sensor mounting utilities for synchronized optical-acoustic replay."""

from __future__ import annotations

import numpy as np
from scipy.spatial.transform import Rotation

OPT_TO_FLU = np.array([[0.0, 0.0, 1.0], [-1.0, 0.0, 0.0], [0.0, -1.0, 0.0]])


def optical_sensor(calibration, model):
    """Mount an RGB camera on the same rigid body whose origin is the sonar.

    Both ends of the optical-to-optical extrinsic change basis. The custom
    off-axis pinhole is configured at capture. No warp is applied afterwards.
    """
    lens = model["lens"]
    m = np.asarray(calibration["T_sonar_optical_from_camera"])
    r = OPT_TO_FLU @ m[:3, :3] @ OPT_TO_FLU.T
    return {
        "type": "UnderwaterCamera",
        "id": "rgb",
        "offset_m": (OPT_TO_FLU @ m[:3, 3]).tolist(),
        "rpy_deg": Rotation.from_matrix(r).as_euler("xyz", degrees=True).tolist(),
        "width": 512,
        "height": 272,
        "intrinsics_px": list(lens[:4]),
        "fixed_ev100": model["ue_fixed_ev100"],
        "fov_deg": float(np.degrees(2 * np.arctan(256.0 / lens[0]))),
    }
