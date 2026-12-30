"""Native ABI v2 Play fixture. No display processing or recording bytes here."""
from contextlib import closing
from dataclasses import replace
import json
from pathlib import Path

import numpy as np
from scipy.spatial.transform import Rotation

from marissim.sonar import config as profiles
from sim2real.tu160_sim2real.tracks import inputs as fixture
from marissim.sonar.gate import IDS, group_for
from marissim.sonar.paths import CORE

ROOT = fixture.ROOT
MAIN = fixture.MAIN
DECODER = fixture.DECODER
SPLITS = {g: (tag, tuple(i for i in IDS[tag] if group_for(tag, i) == g))
          for g, tag in (("fit", "play2"), ("test", "play2"), ("transfer", "play5"))}


def fixture_materials(scene, data, desc):
    """Keep the backing below the perforated cover in the Play 2 tank."""
    import acoustic_sim as ac
    slots = profiles.register_materials(scene, data)
    if desc["recording"] != "play2":
        return slots
    floor = json.loads(fixture.FIXTURE.read_text())["bottom"]
    z = floor["center_m"][2] + floor["size_m"][2]/2
    thickness = desc["rubber_top_m"] - z
    if thickness <= 0:
        raise ValueError("Expected the cover above the structural backing")
    # Incoherent, area-averaged return via open paths and lossy rubber.
    # One effective round-trip power fraction for this cover, not a
    # geometric hole fraction. No second opaque reflector at the mat top.
    m = data["materials"]["materials"]["concrete"] | data["tank"]["cover"]
    slot = max(slots.values()) + 1
    # ABI v2 uses the weight form for surfaces with a transmission loss.
    scene.register_materials([ac.AcousticMaterial(
        slot, m["impedance"], 1-m["beta"], m["beta"], m["rms_m"], m["corr_m"],
        transmission_loss=1.-m["return_power"], longitudinal_speed_mps=m["cp_mps"],
        structure=ac.AcousticStructure(ac.AcousticReflectionModel.ELASTIC_HALFSPACE,
            m["cs_mps"], m.get("longitudinal_loss_np_m", 0), m.get("shear_loss_np_m", 0)))])
    return slots | {"covered_backing": slot}


def geometry(scene, desc, slots, *, prepare_mesh=None):
    import acoustic_sim as ac
    from acoustic_sim.scenes import make_box_mesh, make_cylinder_mesh

    transforms = []
    flip = np.diag([1., -1., 1.])
    for idx, actor in enumerate(desc["actors"], 1):
        # Geometry comes from the fixture component. Labels only travel to SceneGT.
        role = actor["label"].split("_", 1)[1]
        label = actor["semantic_id"]
        sx, sy, sz = actor["scale"]
        if role == "FixedAircraft":
            vertices, faces = fixture.aircraft(DECODER)
            mat = slots["painted_plastic_shell"]
            mesh = ac.AcousticMesh(idx, vertices, faces, np.full(len(faces), mat, np.uint32), label, idx)
        elif role == "StandPlate":
            mesh = make_box_mesh((0, 0, 0), (sx, sy, sz), idx, slots["concrete"], label, idx)
            mesh.normals_xyz = np.zeros_like(mesh.vertices_xyz)
        elif role.startswith(("Support_", "MatLead_")) and sx == sy:
            mat = slots["rubber" if role.startswith("MatLead_") else "concrete"]
            # For a 5 mm radius, 64 sides bound sagitta by 6.1 um.
            mesh = make_cylinder_mesh((0, 0, -sz/2), (0, 0, sz/2), sx/2, 64, idx, mat, label, idx,
                                      analytic_normals=True)
        else:
            raise ValueError(f"Unexpected fixture component {role}")
        if prepare_mesh is not None:
            prepare_mesh(mesh, slots)
        scene.upsert_mesh(mesh)
        transform = np.eye(4)
        transform[:3, :3] = flip @ Rotation.from_quat(actor["rotation_xyzw"]).as_matrix() @ flip
        transform[:3, 3] = flip @ np.asarray(actor["translation_cm"]) / 100
        transforms.append(transform)
    scene.update_instance_transforms(range(1, len(transforms) + 1), np.stack(transforms))
    floor = json.loads(fixture.FIXTURE.read_text())["bottom"]
    bottom = floor["center_m"][2] + floor["size_m"][2]/2
    backing = "covered_backing" if "covered_backing" in slots else "concrete"
    planes = [(floor["center_m"], floor["size_m"], floor["semantic_id"], backing),
              ((0, 0, .005), (6, 3, .01), 200, "water_air")]
    for sign in (-1, 1):
        planes.extend([((sign*3.005, 0, bottom/2), (.01, 3, -bottom), 110, "glass"),
                       ((0, sign*1.505, bottom/2), (6, .01, -bottom), 110, "glass")])
    for idx, (center, size, label, material) in enumerate(planes, 100):
        mesh = make_box_mesh(center, size, idx, slots[material], label, idx)
        mesh.normals_xyz = np.zeros_like(mesh.vertices_xyz)
        scene.upsert_mesh(mesh)


def sensor(data):
    import acoustic_sim as ac
    grid = json.loads(fixture.FIXTURE.read_text())["candidate"]
    # Frozen recording grid overrides the generic open-water preset.
    cfg = replace(profiles.sonar_config(data, "hf"), mode=ac.AcousticMode.CUSTOM,
        range_min_m=grid["range_min_m"], range_max_m=grid["range_max_m"],
        azimuth_fov_deg=grid["azimuth_fov_deg"], elevation_fov_deg=grid["elevation_fov_deg"],
        beam_width_deg=grid["beam_width_deg"], num_beams=grid["azimuth_bins"],
        num_range_bins=grid["range_bins"], rays_per_beam=data["tank"]["rays_per_beam"],
        max_bounces=3,
        output_mask=ac.AcousticOutputFlags.POLAR_INTENSITY | ac.AcousticOutputFlags.BEAM_IQ)
    return cfg, profiles.frontend(data, "hf")


def track(split, data, directory):
    tag, ids = SPLITS[split]
    if split == "fit":
        return fixture.trajectory(fixture.assert_fit_only_frames(tag, ids))
    check_lock(directory, data)
    from marissim.eval.referee import checked_path
    path = checked_path(MAIN / f"environments/sim2real/tu160_sim2real/{tag}/trajectory.npz")
    desc = json.loads((ROOT/f"configs/sim2real/{tag}_fixture.json").read_text())
    with np.load(path, allow_pickle=False) as z:
        np.testing.assert_array_equal(z["raw_id"], IDS[tag])
        np.testing.assert_array_equal(z["raw_id"][z["test"]], ids)
        if str(z["recording"]) != tag or desc["recording"] != tag:
            raise ValueError("Recording mismatch")
        world = np.asarray(desc["T_pool_from_body"]) @ z["T_body_from_sensor"][z["test"]]
        times = z["sonar_s"][z["test"]]
        rot = world[:, :3, :3]
        if not (np.allclose(world[:, 3], [0, 0, 0, 1]) and np.allclose(np.linalg.det(rot), 1, atol=1e-5)
                and np.allclose(rot @ rot.transpose(0, 2, 1), np.eye(3), atol=1e-5)):
            raise ValueError("Invalid rigid sensor frame")
        if not np.isfinite(world).all() or not (np.diff(times) > 0).all():
            raise ValueError("Bad trajectory")
        return desc, world, times


def stream(split, data, directory=None):
    import acoustic_sim as ac
    desc, world, times = track(split, data, directory)
    ids = SPLITS[split][1]
    env = data["environment"]
    with closing(ac.AcousticScene()) as scene:
        slots = fixture_materials(scene, data, desc)
        ssp = ac.AcousticSSPProfile(
            [x["depth_m"] for x in env["ssp"]], [x["speed_mps"] for x in env["ssp"]],
            env["temperature_c"], env["salinity_psu"], 0, env["sea_state"])
        scene.set_environment(ssp)
        cell = profiles.suspension(data) if desc["recording"] == "play2" else None
        suspension = data["tank"]["suspension"]
        geometry(scene, desc, slots)
        cfg, adv = sensor(data)
        with closing(ac.AcousticSensor(scene, cfg)) as device:
            device.set_advanced_physics(adv)
            for j, i in enumerate(ids):
                if cell is not None:
                    # The marks move continuously through the observed water,
                    # including across gaps where receiver state is reset.
                    dz = suspension["speed_z_mps"]*(times[j] - suspension["epoch_s"])
                    cell.xyz_m = (0, 0, suspension["center_z_m"] + dz)
                    if np.linalg.norm(world[j, :3, 3]-cell.xyz_m)+cfg.range_max_m > cell.radius_m:
                        raise ValueError("Suspension support does not contain the listening interval")
                    ssp.medium = ac.AcousticMediumSnapshot(float(times[j]), [cell])
                    scene.set_environment(ssp)
                reset = not j or i != ids[j-1]+1
                pose = ac.AcousticPoseMotion(world[j], timestamp_sec=float(times[j]))
                yield device.render_ping(pose, clean=True, reset=reset)


def manifest(data):
    from acoustic_sim import agc, wrapper
    from marissim.eval import referee as ref
    import sys
    if any(k.startswith("marissim.sonar.") and k.endswith("_receiver") for k in sys.modules):
        raise RuntimeError("Unexpected Python receiver")
    actual, hashes = profiles.load()
    if actual != data:
        raise ValueError("Parameters differ from the validated YAML")
    lib = CORE/"build/libacoustic_core.so"
    binding = CORE/"bindings/python/acoustic_sim/wrapper.py"
    if (Path(wrapper.__file__).resolve() != binding.resolve()
            or Path(wrapper.get_lib()._name).resolve() != lib.resolve()):
        raise ValueError("Expected the paired acoustic core and Python binding")
    binaries = {p.name: fixture._sha(p) for p in (lib, lib.with_name("optix_acoustic_trace.ptx"))}
    if binaries != json.loads(lib.with_name("acoustic_pair.json").read_text()):
        raise ValueError("Mismatched library and PTX")
    files = [Path(__file__), Path(wrapper.__file__), Path(agc.__file__), Path(profiles.__file__), Path(ref.__file__),
             Path(fixture.__file__), Path(wrapper.__file__).with_name("scenes.py"), fixture.MESH, fixture.FIXTURE, fixture.RIG, fixture.CAMERA,
             fixture.SCENE, DECODER, ROOT/"configs/sim2real/tu160_fit.yaml", CORE/"core/include/acoustic_c_api.h",
             Path(profiles.shared.__file__), Path(wrapper.__file__).with_name("__init__.py"),
             CORE/"core/src/acoustic_c_api.cpp", CORE/"core/src/optix_pipeline/optix_params.h",
             CORE/"core/src/cuda_kernels/acoustic_kernels.cu", CORE/"core/src/cuda_kernels/acoustic_kernels.h",
             CORE/"core/src/cuda_kernels/continuous14.cuh", CORE/"core/src/physics/spectrum.h",
             CORE/"core/src/physics/medium.h",
             CORE/"core/src/cuda_kernels/receiver.cu", CORE/"core/src/cuda_kernels/receiver.h",
             CORE/"core/src/physics/surface.h", CORE/"core/src/physics/scattering14.h",
             CORE/"core/src/optix_pipeline/optix_acoustic_trace.cu",
             CORE/"core/src/cuda_kernels/element_beamformer_kernel.cu",
             *(ROOT/"twin"/f"{name}.py" for name in ("v15_calibrate", "v133_gate", "recording",
               "v15_metrics", "v15_offline", "v15_pairs", "v15_paths", "v14_profile"))]
    return dict(profiles=data, sha256=hashes | binaries | {p.name: fixture._sha(p) for p in files},
                fit_ids=list(SPLITS["fit"][1]), seed=42)


def locked_manifest(directory, data):
    # Reproduction from an already frozen YAML does not require re-search.
    ranking = directory/"fit-search.json"
    return manifest(data) | {"fit_receipt": fixture._sha(directory/"fit-final.json"),
                             "fit_search": fixture._sha(ranking) if ranking.exists() else None}


def check_lock(directory, data):
    if not directory or json.loads((directory/"lock.json").read_text()) != (
            locked_manifest(directory, data)):
        raise ValueError("Missing or changed fit lock")
