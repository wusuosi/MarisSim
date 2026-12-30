"""Independent optical additions to the acoustic CAD, in object metres."""

from functools import lru_cache

import numpy as np
from scipy.spatial import ConvexHull


def body_parts(m, surfaces):
    v = [m.vertices_xyz]
    f = [m.indices_tri]
    a = [m.tri_material_ids]
    n = [m.normals_xyz]
    native_smooth = n[0] is None
    k = len(v[0])
    for vertices, tri, normals, mat in surfaces:
        assert np.min(tri) >= 0 and np.max(tri) < len(vertices)
        v.append(vertices)
        f.append(tri + k)
        n.append(normals)
        a.append(np.full(len(tri), mat, np.uint32))
        k += len(vertices)
    m.vertices_xyz = np.ascontiguousarray(np.vstack(v), dtype=np.float32)
    m.indices_tri = np.ascontiguousarray(np.vstack(f), dtype=np.uint32)
    m.tri_material_ids = np.ascontiguousarray(np.hstack(a), dtype=np.uint32)
    m.normals_xyz = (
        None if native_smooth else np.ascontiguousarray(np.vstack(n), dtype=np.float32)
    )


@lru_cache(10)
def sphere(level):
    """Indexed icosphere with outward winding."""
    c = (1 + np.sqrt(5)) / 2
    v = np.array([[0, i, j * c] for i in (1, -1) for j in (1, -1)])
    v = np.concatenate([np.roll(v, j, axis=1) for j in range(3)])
    v = v / np.linalg.norm(v, axis=1, keepdims=True)
    f = ConvexHull(v).simplices.copy()
    for _ in range(level):
        edges = np.sort(np.stack([f, np.roll(f, -1, 1)], axis=-1).reshape(-1, 2))
        e, idx = np.unique(edges, axis=0, return_inverse=True)
        mid = v[e].sum(1)
        mid /= np.linalg.norm(mid, axis=1, keepdims=True)
        a, b, d = f.T
        x, y, z = idx.reshape(-1, 3).T + len(v)
        f = np.vstack([np.c_[a, x, z], np.c_[b, y, x], np.c_[d, z, y], np.c_[x, y, z]])
        v = np.vstack([v, mid])
    t = v[f]
    flip = (np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]) * t[:, 0]).sum(1) < 0
    f[flip] = f[flip, ::-1]
    return v, f


def rounded(pos, diameter, e, mat):
    d = np.array(diameter) / 2
    v, f = sphere(3)

    def power(x, e):
        return np.sign(x) * np.abs(x) ** e

    n = power(v, 2 - e) / d
    return pos + d * power(v, e), f, n / np.linalg.norm(n, axis=1, keepdims=True), mat


def strap(a, b, width, depth, mat):
    from acoustic_sim.scenes import make_box_mesh

    axis = b - a
    length = np.linalg.norm(axis)
    u = axis / length
    side = np.cross([0.0, 0.0, 1.0], u)
    if np.linalg.norm(side) < 1.0e-7:
        side = np.array([0.0, 1.0, 0.0])
    side /= np.linalg.norm(side)
    block = make_box_mesh((0, 0, 0), (length, width, depth), 1, mat, 1, 1)
    v = (a + b) * 0.5 + block.vertices_xyz @ np.array([u, side, np.cross(u, side)])
    return v, block.indices_tri, np.zeros_like(v), mat


def rim_adjust(m, p, original=None):
    # Keep the collars and forward part of the CAD. Move the lip vertices only.
    data = p["optical"]
    v = m.vertices_xyz.astype(float)
    u = v if original is None else np.asarray(original, float)
    f = m.indices_tri
    delta = np.array(data["offset_mm"]) * 0.001 * p["measured_rims"]
    delta_all = np.zeros_like(v)
    rings = []
    for sign in (-1, 1):
        for outer in (0, 1):
            mask = (
                (sign * u[:, 1] > 0.030)
                & ((abs(u[:, 1]) > 0.050) == outer)
                & (u[:, 0] < -0.115)
                & (u[:, 0] > -0.119)
                & (u[:, 2] < 0.024)
            )
            if mask.sum() != 12:
                raise ValueError("Unexpected rim topology")
            if p["measured_rims"]:
                delta_all[mask] = u[mask] - v[mask] + delta * [1, sign, 1]
            rings.append(mask)
            if p["rim_smoothing"] == 1:
                q = v[mask] - v[mask].mean(0)
                q[:, 0] = 0.0
                m.normals_xyz[mask] = -q / np.linalg.norm(q, axis=1, keepdims=True)

    def normal(a):
        t = a[f]
        return np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])

    new = v + delta_all
    assert np.all(np.sum(normal(new) * normal(v), axis=1) >= 0)
    m.vertices_xyz = np.ascontiguousarray(new, np.float32)
    if p["rim_smoothing"] == 2:
        divided_normals(m, rings)


def divided_normals(m, rings):
    # A shared vertex at the rim has two different normals. Duplicate face
    # corners so that the interior and exterior never interpolate through one another.
    v = m.vertices_xyz.astype(float)
    f = m.indices_tri
    out = np.zeros((len(f), 3, 3))
    for mask in rings:
        ii = np.flatnonzero(mask[f].any(axis=1))
        t = v[f[ii]]
        axis = np.linalg.svd(v[mask] - v[mask].mean(0), full_matrices=False)[2][-1]
        if axis[0] < 0:
            axis = -axis
        # Preserve taper and inward/outward winding on every manufactured facet.
        n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
        n /= np.maximum(1e-20, np.linalg.norm(n, axis=1, keepdims=True))
        cn = v[mask].mean(0)

        def radial(a, cn=cn, axis=axis):
            d = a - cn
            r = d - (d @ axis)[..., None] * axis
            return r / np.maximum(1e-15, np.linalg.norm(r, axis=-1, keepdims=True))

        ndot = n @ axis
        r = radial(t)
        sign = np.sign((n * radial(t.mean(1))).sum(1))
        q = (
            r * ((sign * np.sqrt(np.maximum(0, 1.0 - ndot * ndot)))[:, None, None])
            + ndot[:, None, None] * axis
        )
        ok = (np.sum(q * n[:, None, :], axis=-1).min(1) > 0.80) & (abs(ndot) < 0.5)
        out[ii[ok]] = q[ok]
    m.vertices_xyz = np.ascontiguousarray(v[f].reshape(-1, 3), np.float32)
    m.normals_xyz = np.ascontiguousarray(out.reshape(-1, 3), np.float32)
    m.indices_tri = np.arange(f.size, dtype=np.uint32).reshape(-1, 3)


def attachments(m, p, mat):
    points = p["optical"]["heads"]
    parts = []
    for info in points.values():
        q = np.asarray(info) + [0, 0, 0.11355302 / 2]
        parts.append(
            rounded(
                q,
                (p["head_width_m"], p["head_width_m"], p["head_height_m"]),
                p["attachment_shape"],
                mat,
            )
        )
        # Top of wing measured at the same span on the CAD. Do not fit sonograms.
        support = q.copy()
        support[0] = min(q[0], 0.007)
        support[2] = 0.0234
        parts.append(strap(support, q, p["band_width_m"], p["band_height_m"], mat))
        if p["attachment"] >= 2:
            start = np.array([p["band_start_m"], q[1], 0.0214])
            mid = np.array([-0.027, q[1], 0.0240])
            parts.extend(
                [
                    strap(start, mid, p["band_width_m"], p["band_height_m"], mat),
                    strap(mid, support, p["band_width_m"], p["band_height_m"], mat),
                ]
            )
    body_parts(m, parts)
