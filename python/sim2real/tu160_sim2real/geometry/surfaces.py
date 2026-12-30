"""Object-space fixture materials. No camera or sonar image input."""

import itertools

import acoustic_sim as ac
import numpy as np

CATALOG = ("concrete", "rigid_pvc", "acrylic", "steel", "aluminum")


def components_of(v, f):
    from scipy.sparse import coo_matrix
    from scipy.sparse.csgraph import connected_components

    u, j = np.unique(v.round(5), axis=0, return_inverse=True)
    q = j[f]
    e = q.ravel()
    k = np.roll(q, 1, 1).ravel()
    mat = coo_matrix((np.ones(len(e)), (e, k)), shape=(len(u), len(u)))
    _n, labels = connected_components(mat, directed=False)
    size = np.bincount(labels)
    wing_groups = [g for g in np.argsort(-size) if np.ptp(u[labels == g, 1]) > 0.19]
    if len(wing_groups) != 2:
        raise ValueError("Expected two separate wing panels")
    category = np.zeros(len(f), int)
    for i, g in enumerate(wing_groups, 1):
        category[labels[q[:, 0]] == g] = i
    return category


def exhaust_faces(v, f):
    # Four round exhaust tube meshes aft of the x=-70 mm seam. Measured in the CAD frame.
    t = v[f]
    x = t[:, :, 0]
    y = np.abs(t[:, :, 1])
    z = t[:, :, 2]
    return (
        (x.min(1) > -0.120)
        & (x.max(1) < -0.069)
        & (y.min(1) > 0.024)
        & (y.max(1) < 0.070)
        & (z.max(1) < 0.024)
    )


def turned(m, p, main, fastener, lower=None):
    """Revolve a piecewise-linear profile, with independent analytic normals at the creases."""
    if p["assembly"] != 2:
        raise ValueError("Only the optically measured sleeve is retained")
    n = 96
    d = np.arange(n)
    a = d * (2 * np.pi / n)
    circle = np.column_stack((np.sin(a), -np.cos(a), np.zeros(n)))
    axis = np.array([0.0, 0.0, 1.0])
    half = float(m.vertices_xyz[:, 2].max())
    r = p["base_d_m"] / 2
    s = p["stem_d_m"] / 2
    z = half - p["joint_depth_m"]
    reach = p["joint_d_m"] / 2
    R = reach
    h = p["joint_length_m"] / 2
    b = min(p["chamfer_m"], 0.99 * h, 0.99 * (R - r))
    if lower is None:
        lower = main

    rings = [
        (r, -half, main),
        (r, z - h, main),
        (R - b, z - h, fastener),
        (R, z - h + b, fastener),
        (R, z + h - b, fastener),
        (R - b, z + h, fastener),
        (s, z + h, fastener),
        (s, half, main),
    ]
    xyz = []
    normals = []
    tri = []
    mats = []
    nxt = (d + 1) % n
    for (ra, za, _), (rb, zb, material) in itertools.pairwise(rings):
        if ra == rb and za == zb:
            continue
        start = len(xyz)
        xyz.extend(ra * circle + za * axis)
        xyz.extend(rb * circle + zb * axis)
        normal = ((zb - za) * circle - (rb - ra) * axis) / np.hypot(zb - za, rb - ra)
        normals.extend(normal)
        normals.extend(normal)
        tri.extend(
            start + np.vstack((np.c_[d, nxt, nxt + n], np.c_[d, nxt + n, d + n]))
        )
        if material == main and zb < z:
            material = lower
        mats.extend([material] * 2 * n)
    for sign, radius in ((-1, r), (1, s)):
        start = len(xyz)
        xyz.extend(radius * circle + sign * half * axis)
        xyz.append(sign * half * axis)
        normals.extend([sign * axis] * (n + 1))
        tri.extend(start + np.c_[d, nxt, d * 0 + n][:, ::sign])
        mats.extend([main if sign > 0 else lower] * n)
    m.vertices_xyz = np.asarray(xyz, np.float32)
    m.indices_tri = np.asarray(tri, np.uint32)
    m.normals_xyz = np.asarray(normals, np.float32)
    m.tri_material_ids = np.asarray(mats, np.uint32)


def make_surface(slot, m):
    structure = ac.AcousticStructure(
        model=ac.AcousticReflectionModel[m["model"].upper()],
        shear_speed_mps=m["cs_mps"],
        longitudinal_loss_np_m=m.get("longitudinal_loss_np_m", 0),
        shear_loss_np_m=m.get("shear_loss_np_m", 0),
        thickness_m=m.get("thickness_m", 0),
        backing=ac.AcousticBacking[m.get("backing", "water").upper()],
    )
    return ac.AcousticMaterial(
        slot,
        m["impedance"],
        1.0 - m["beta"],
        m["beta"],
        m["rms_m"],
        m["corr_m"],
        longitudinal_speed_mps=m["cp_mps"],
        structure=structure,
        beta=m["beta"],
        lambert_mu_db=m.get("lambert_mu_db", 0),
        lambert_power=m.get("lambert_power", 2),
    )


class Fixture:
    def __init__(self, data, p, seed):
        self.p = p
        self.seed = seed
        self.catalog = data["materials"]["materials"]
        self.plastic = (
            self.catalog["painted_plastic"]
            | data["materials"]["structures"]["painted_plastic_shell"]
        )

    def register(self, scene, slots, desc):
        p = self.p
        self.roles = {
            idx: actor["label"].split("_", 1)[1]
            for idx, actor in enumerate(desc["actors"], 1)
        }
        name = CATALOG[p["support_catalog"]]
        self.post = self.catalog[name] | {
            k: p["support_" + k] for k in ("rms_m", "corr_m", "beta")
        }
        if self.post != self.catalog["concrete"]:
            slots["post"] = max(slots.values()) + 1
            scene.register_materials([make_surface(slots["post"], self.post)])
        if p["assembly"] >= 2 and p["joint_catalog"]:
            mat = self.catalog[CATALOG[p["joint_catalog"]]] | {
                k: p["joint_" + k] for k in ("rms_m", "corr_m", "beta")
            }
            slots["sleeve"] = max(slots.values()) + 1
            scene.register_materials([make_surface(slots["sleeve"], mat)])
        if p["lower_catalog"]:
            mat = self.catalog[CATALOG[p["lower_catalog"]]] | {
                k: p["lower_" + k] for k in ("rms_m", "corr_m", "beta")
            }
            slots["lower"] = max(slots.values()) + 1
            scene.register_materials([make_surface(slots["lower"], mat)])
        if p["exhaust_catalog"]:
            mat = self.catalog[CATALOG[p["exhaust_catalog"]]] | {
                k: p["exhaust_" + k] for k in ("rms_m", "corr_m", "beta")
            }
            if p["exhaust_skin_m"]:
                mat.update(
                    model="elastic_layer",
                    thickness_m=p["exhaust_skin_m"],
                    backing="water",
                )
            slots["exhaust"] = max(slots.values()) + 1
            scene.register_materials([make_surface(slots["exhaust"], mat)])
            if p["end_finish"]:
                mat = mat | {k: p["end_" + k] for k in ("rms_m", "corr_m", "beta")}
                slots["end"] = max(slots.values()) + 1
                scene.register_materials([make_surface(slots["end"], mat)])
        if p["panel_structure"]:
            if p["panel_structure"] == 2:
                mat = self.catalog["painted_plastic"]
            else:
                mat = self.plastic | {
                    "thickness_m": p["panel_thickness_m"],
                    "backing": "water" if p["panel_structure"] == 1 else "air",
                }
            slots["panel"] = max(slots.values()) + 1
            scene.register_materials([make_surface(slots["panel"], mat)])
        if p["attachment"]:
            mat = self.catalog[CATALOG[p["attachment_catalog"]]] | {
                k: p["attachment_" + k] for k in ("rms_m", "corr_m", "beta")
            }
            slots["strap"] = max(slots.values()) + 1
            scene.register_materials([make_surface(slots["strap"], mat)])

    def assign(self, m, slots):
        role = self.roles.get(m.mesh_id, "")
        if role == "FixedAircraft":
            if len(m.indices_tri) == 7014:
                from sim2real.tu160_sim2real.tracks.inputs import BAKED_SLOTS, aircraft_normals
                m.normals_xyz = aircraft_normals()
                fallback = slots["painted_plastic_shell"]
                ids = np.empty(len(m.indices_tri), dtype=np.uint32)
                cursor = 0
                for name, count in BAKED_SLOTS:
                    ids[cursor:cursor + count] = slots.get(name, fallback)
                    cursor += count
                m.tri_material_ids = ids
                return
            m.normals_xyz = np.zeros_like(m.vertices_xyz)
            if "exhaust" in slots:
                mask = exhaust_faces(m.vertices_xyz, m.indices_tri)
                m.tri_material_ids[mask] = slots["exhaust"]
                if "end" in slots:
                    terminal = m.vertices_xyz[m.indices_tri, 0].min(1) < -0.115
                    m.tri_material_ids[mask & terminal] = slots["end"]
            if "panel" in slots:
                mask = components_of(m.vertices_xyz, m.indices_tri) > 0
                m.tri_material_ids[mask] = slots["panel"]
            original = m.vertices_xyz
            if self.p["optical_shape"]:
                from sim2real.tu160_sim2real.geometry.form import apply

                apply(m, self.p)
            if self.p["measured_rims"] or self.p["rim_smoothing"]:
                from sim2real.tu160_sim2real.geometry.fixture_detail import rim_adjust

                rim_adjust(m, self.p, original)
            if self.p["attachment"]:
                from sim2real.tu160_sim2real.geometry.fixture_detail import attachments

                attachments(m, self.p, slots["strap"])
        if role.startswith("Support_") and "post" in slots:
            m.tri_material_ids = np.full(len(m.indices_tri), slots["post"], np.uint32)
        if role.startswith("Support_") and self.p["assembly"]:
            main = slots.get("post", slots["concrete"])
            turned(m, self.p, main, slots.get("sleeve", main), slots.get("lower", main))
