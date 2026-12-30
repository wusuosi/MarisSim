"""Parametric resizing in local body coordinates. Origin, trajectory and rigid transforms are fixed."""

import numpy as np


def basis(v, CFG):
    # Inputs in body metres, deformation parameters in mm.
    d = CFG["fixed"]
    x, y, z = (v * 1000.0).T
    B = np.zeros((len(v), 3, len(CFG["parameters"])))
    root = np.clip(
        (abs(y) - d["root_zone_start_mm"])
        / (d["wing_root_mm"] - d["root_zone_start_mm"]),
        0,
        1,
    )
    front = np.clip(x / d["half_length_mm"], 0.0, 1.0)
    aft = np.clip(-x / d["half_length_mm"], 0.0, 1.0)
    B[:, 0, 0] = B[:, 2, 1] = front * (1 - root)
    B[:, 0, 2] = B[:, 2, 3] = aft * (1 - root)
    B[:, 2, 4] = np.clip(
        (z - d["fin_start_z_mm"]) / (d["fin_top_z_mm"] - d["fin_start_z_mm"]), 0, 1
    )
    for j, side in [(5, 1), (8, -1)]:
        u = np.clip(
            (side * y - d["wing_root_mm"]) / (d["half_span_mm"] - d["wing_root_mm"]),
            0,
            1,
        )
        B[:, 0, j] = B[:, 2, j + 2] = u
        B[:, 1, j + 1] = u * side
    return B * 0.001


def measured(v, mode, CFG):
    data = CFG
    p = np.array(data["parameters_mm"])
    if mode == 1:
        p[5:] = 0.0
    if mode == 2:
        p[:5] = 0.0
    return v + np.einsum("ijk,k->ij", basis(v, CFG), p)


def apply(m, p):
    CFG = p["optical"]
    Z0 = np.array([0.0, 0.0, CFG["fixed"]["fin_top_z_mm"] * 0.001])
    v = m.vertices_xyz.astype(float) - Z0
    f = m.indices_tri
    q = measured(v, p["optical_shape"], CFG)

    def crossed(a):
        t = a[f]
        return np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])

    if np.any((crossed(v) * crossed(q)).sum(1) < -1.0e-20):
        raise ValueError("Inverted face")
    m.vertices_xyz = np.ascontiguousarray(q + Z0, np.float32)
