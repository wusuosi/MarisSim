"""User-selected 16x Play 2 fit reference. All corrections are in physical coordinates."""

from contextlib import closing
from dataclasses import replace

import acoustic_sim as ac
import numpy as np
import yaml

from sim2real.tu160_sim2real.replay import subdelay as replay
from sim2real.tu160_sim2real.geometry.fixture_detail import body_parts
from sim2real.tu160_sim2real.geometry.surfaces import Fixture
from sim2real.tu160_sim2real.tracks.trajectory import resets, timeline, track

PLAN = replay.PLAN.with_name("play2_16x_granular.yaml")


def load():
    plan = yaml.safe_load(PLAN.read_bytes())
    if (plan["name"], plan["domain"], plan["split"]) != ("granular", "extended", "fit"):
        raise ValueError("Expected the granular Play 2 fit profile")
    for key, item in plan["parameters"].items():
        lo, hi = item["limits"]
        if not lo <= item["value"] <= hi:
            raise ValueError(f"Out of bounds: {key}")
    wing = plan["wing"]
    for side in (-1, 1):
        for key, value in zip(("tip_x", "span", "tip_z", "bend_z", "twist", "chord"),
                              wing["correction"][side], strict=True):
            lo, hi = wing["basis"][key]["limits"]
            if not lo <= value <= hi:
                raise ValueError(f"Out of bounds: {key}, side {side}")
    return plan


def _correct_panel(mesh, slots, wing, q):
    # Assign solid paint to the steep edges before the residual optical fit.
    faces = mesh.indices_tri
    panel = np.flatnonzero(mesh.tri_material_ids == slots["panel"])
    points = mesh.vertices_xyz[faces[panel]]
    normal = np.cross(points[:, 1] - points[:, 0], points[:, 2] - points[:, 0])
    edges = abs(normal[:, 2]) < np.cos(np.deg2rad(q["face_limit"])) * np.linalg.norm(normal, axis=1)
    mesh.tri_material_ids[panel[edges]] = slots["painted_plastic"]
    ids = np.unique(faces[panel])
    if np.intersect1d(ids, faces[~np.isin(mesh.tri_material_ids, [slots["panel"], slots["painted_plastic"]])]).size:
        raise ValueError("Wing vertices are shared with the airframe")
    v = mesh.vertices_xyz.astype(float)
    root = wing["wing_root_mm"]
    for side in (-1, 1):
        dx, dy, dz, bend, twist, chord = np.array(wing["correction"][side]) * q["optical_shape"]
        j = ids[side * v[ids, 1] > 0]
        x, y = v[j, 0] * 1000, abs(v[j, 1]) * 1000
        t = np.clip((y - root) / (wing["effective_tip_mm"] - root), 0, 1)
        arm = x - wing["pivot_x_mm"] + wing["sweep"] * (y - wing["pivot_y_mm"])
        v[j, 0] += (dx * t + arm * .01 * np.clip(t * 4, 0, 1) * chord) / 1000
        v[j, 1] += dy * side * t / 1000
        v[j, 2] += (dz * t + bend * 4 * t * (1 - t) + np.deg2rad(twist) * t * arm) / 1000
    mesh.vertices_xyz = np.ascontiguousarray(v, np.float32)


def _strap(line, p, slot):
    """Sweep a closed rectangular strap along a measured centreline, in metres."""
    def unit(v):
        length = np.linalg.norm(v, axis=1, keepdims=True)
        if not (length > 1e-9).all():
            raise ValueError("Degenerate strap section")
        return v / length

    axis = unit(np.diff(line, axis=0))
    tangent = np.vstack([axis[0], unit(axis[:-1] + axis[1:]), axis[-1]])
    up = unit(np.cross(tangent, [0., 1., 0.]))
    u = np.cross(up, tangent) * p["band_width_m"] / 2
    v = up * p["band_height_m"] / 2
    corners = np.stack([line-u-v, line+u-v, line+u+v, line-u+v], axis=1).reshape(-1, 3)
    faces = [[0, 2, 1], [0, 3, 2]]
    for i in range(len(corners) - 4):
        k = i - i % 4 + (i + 1) % 4
        faces.extend([[i, k, k+4], [i, k+4, i+4]])
    end = len(corners) - 4
    faces.extend([[end, end+1, end+2], [end, end+2, end+3]])
    return corners, np.asarray(faces, np.uint32), np.zeros_like(corners), slot


def _paths(p, straps):
    z = straps["origin_z_mm"]
    for side in ("left", "right"):
        y = p["optical"]["heads"][side][1] * 1000
        start = [p["band_start_m"] * 1000, y, straps["rear_start_z_mm"] - z]
        yield np.array([start, *straps["rear_mm"][side]]) * .001 + [0, 0, z * .001]
        if side == "right":
            front = [[x, y, h] for x, h in straps["front_right_xz_mm"]]
            yield np.array(front) * .001 + [0, 0, z * .001]


class GranularFixture(Fixture):
    def __init__(self, data, p, seed, plan):
        self.plan = plan
        q = self.q = {k: item["value"] for k, item in plan["parameters"].items()}
        if q["tie_path"] != 2 or q["panel_structure"] != 3 or p["attachment"] != 2:
            raise ValueError("Expected the measured straps and air-backed panels")
        # optical_shape in the new fit scales an *additional* correction.
        # The original 16x fixture must first apply its own mode 2 as before.
        overrides = {k: q[k] for k in ("exhaust_rms_m", "lower_rms_m", "lower_corr_m",
                     "support_rms_m", "joint_rms_m", "attachment_rms_m", "end_rms_m", "panel_structure")}
        super().__init__(data, p | overrides | {"panel_thickness_m": q["panel_thickness"]}, seed)
        # Limit the new diffuse response to the wing panel slot.
        self.plastic = self.plastic | dict(
            rms_m=q["panel_rms"], corr_m=q["panel_corr"], beta=q["panel_beta"],
            lambert_power=q["grazing_n"], lambert_mu_db=q["cap_db"],
            longitudinal_loss_np_m=0, shear_loss_np_m=0)

    def assign(self, mesh, slots):
        already_baked = self.roles.get(mesh.mesh_id) == "FixedAircraft" and len(mesh.indices_tri) == 7014
        super().assign(mesh, slots)
        if self.roles.get(mesh.mesh_id) == "FixedAircraft" and not already_baked:
            _correct_panel(mesh, slots, self.plan["wing"], self.q)
            body_parts(mesh, [_strap(line, self.p, slots["strap"]) for line in _paths(self.p, self.plan["straps"])])


def setup(plan):
    data, params, packets = replay.settings(plan["domain"])
    q = {k: item["value"] for k, item in plan["parameters"].items()}
    data["tank"]["layer"]["unresolved_log2_sd"] = q["unresolved_log2_sd"]
    for key in ("elevation_height_m", "elevation_steering_rad", "iq_full_scale"):
        data["tank"]["acquisition"][key] = q[key]
    cfg, adv = replay.base.sensor(data)
    rx = {k: q[k] for k in ("noise_rms", "attack_s", "release_s", "max_gain_db", "headroom_db", "gamma")}
    flags = ac.AcousticOutputFlags
    mask = cfg.output_mask | flags.CHANNEL_IQ | flags.GT_RANGE_NORMAL | flags.GT_SEMANTIC_INSTANCE
    cfg = replace(cfg, receiver=replace(cfg.receiver, **rx), output_mask=mask)
    adv.kaiser_beta = q["kaiser_beta"]
    adv.phase_aberration_rad = q["phase_aberration_rad"]
    return data, packets, cfg, adv, GranularFixture(data, params, cfg.random_seed, plan)


def render(frames=None, *, plan=None):
    """Advance every ping from each selected clip's start. Yield requested raw IDs only."""
    plan = load() if plan is None else plan
    _, wanted = timeline(frames)
    desc, ids, poses, times = track("fit", frames)
    data, packets, cfg, adv, solid = setup(plan)
    env = data["environment"]
    ssp = ac.AcousticSSPProfile([p["depth_m"] for p in env["ssp"]], [p["speed_mps"] for p in env["ssp"]],
                               env["temperature_c"], env["salinity_psu"], 0, env["sea_state"])
    with closing(ac.AcousticScene()) as scene:
        slots = replay.base.fixture_materials(scene, data, desc)
        solid.register(scene, slots, desc)
        scene.set_environment(ssp)
        replay.base.geometry(scene, desc, slots, prepare_mesh=solid.assign)
        with closing(ac.AcousticSensor(scene, cfg)) as dev:
            dev.set_advanced_physics(adv)
            for i, pose, t, reset in zip(ids, poses, times, resets(ids), strict=True):
                t = float(t)
                cells = replay.medium_cells(data, packets, t, domain=plan["domain"])
                if any(np.linalg.norm(pose[:3, 3] - c.xyz_m) + cfg.range_max_m > c.radius_m for c in cells):
                    raise ValueError("Incomplete suspension coverage")
                ssp.medium = ac.AcousticMediumSnapshot(t, cells)
                scene.set_environment(ssp)
                row = dev.render_ping(ac.AcousticPoseMotion(pose, timestamp_sec=t), clean=True, reset=reset)
                if i in wanted:
                    yield i, row
