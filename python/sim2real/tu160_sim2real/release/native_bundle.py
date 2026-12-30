"""Export final native fixture inputs without creating a GPU scene or reading truth pixels."""
from __future__ import annotations

from copy import deepcopy
from dataclasses import replace
import ctypes
import hashlib
import json
from pathlib import Path

import numpy as np

from sim2real.tu160_sim2real.replay import subdelay as replay
from sim2real.tu160_sim2real.geometry.surfaces import Fixture


def digest(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def scalars(value, skip=()):
    result = {}
    for key, _ in value._fields_:
        if key in skip:
            continue
        item = getattr(value, key)
        result[key] = scalars(item) if isinstance(item, ctypes.Structure) else item
    return result


class SceneRecorder:
    """Record the exact material conversion and mesh bytes sent by the Python ABI."""
    def __init__(self):
        self.materials = {}
        self.meshes = {}
        self.instances = {}

    def register_materials(self, materials):
        from acoustic_sim.wrapper import _AcousticMaterialDesc, AcousticStructure, AcousticMaterialFlags
        for m in materials:
            explicit = m.beta is not None
            if int(m.flags) & AcousticMaterialFlags.LAMBERT and not explicit:
                raise ValueError('LAMBERT requires beta')
            native = _AcousticMaterialDesc(
                m.material_id, m.acoustic_impedance,
                m.lambert_power if explicit else m.specular_weight,
                m.beta if explicit else m.diffuse_weight,
                m.roughness_rms_m, m.corr_length_m,
                m.lambert_mu_db if explicit else m.transmission_loss,
                int(m.flags) | (AcousticMaterialFlags.LAMBERT if explicit else 0),
                m.longitudinal_speed_mps, m.normal_tex_id, m.roughness_tex_id,
                m.impedance_tex_id, m.structure or AcousticStructure())
            self.materials[m.material_id] = scalars(native)

    def upsert_mesh(self, mesh):
        self.meshes[mesh.mesh_id] = deepcopy(mesh)
        self.instances[mesh.instance_id] = dict(instance_id=mesh.instance_id,
            mesh_id=mesh.mesh_id, semantic_id=mesh.semantic_id, transform=np.eye(4))

    def update_instance_transforms(self, ids, matrices):
        for i, matrix in zip(ids, matrices, strict=True):
            self.instances[int(i)]['transform'] = np.asarray(matrix, dtype=np.float32).copy()


def array_file(directory, name, value, dtype):
    array = np.ascontiguousarray(value, dtype=dtype)
    if not np.isfinite(array).all():
        raise ValueError(f'Nonfinite array {name}')
    path = directory/name
    with path.open('xb') as stream:
        stream.write(array.tobytes())
    return dict(file=name, dtype=np.dtype(dtype).str, shape=list(array.shape), sha256=digest(path))


def fixture_digest(bundle):
    """All UE settings and mesh digests are invariant to the requested frame subset."""
    from sim2real.tu160_sim2real.release.release import digest as digest_json
    return digest_json({k: v for k, v in bundle.items() if k not in ("bundle_id", "timeline", "input_manifest")})


def granular_inputs(split, domain, frames):
    from sim2real.tu160_sim2real.release import frozen
    from sim2real.tu160_sim2real.release import release
    if domain != 'extended':
        raise ValueError('The granular profile requires the extended particle domain')
    if split not in frozen.SPLITS:
        raise ValueError('Unknown frozen split')
    expected = release.descriptor()["splits"][split]
    full = release.verify_inputs(split, expected)
    inputs = full if frames is None else frozen.inputs(split, frames)
    return expected, inputs


def check_granular(bundle):
    requested = [r['raw_id'] for r in bundle['timeline'] if r['selected']]
    expected, inputs = granular_inputs(bundle['split'], bundle['domain'], requested)
    if inputs != bundle['input_manifest'] or fixture_digest(bundle) != expected['native_fixture_sha256']:
        raise ValueError('Changed granular fixture, calibration, build or mesh')
    timeline = [dict(raw_id=r['raw_id'], timestamp_sec=r['time_s'], reset=r['reset'],
                     pose_flu_m=r['pose'], selected=r['requested']) for r in inputs['extended_inputs']['frames']]
    if timeline != bundle['timeline']:
        raise ValueError('Changed granular pose, order, clock or receiver history')


def source_inputs(split, domain, frames, profile=None):
    """Resolve the effective sensor, geometry and provenance together for export and UE checks."""
    if profile == 'granular':
        from sim2real.tu160_sim2real.release import frozen
        _, inputs = granular_inputs(split, domain, frames)
        return frozen.setup(), inputs
    if profile is not None:
        raise ValueError('Unknown native fixture profile')
    import acoustic_sim as ac
    data, params, packets = replay.settings(domain=domain)
    cfg, advanced = replay.base.sensor(data)
    flags = ac.AcousticOutputFlags
    cfg = replace(cfg, output_mask=cfg.output_mask | flags.CHANNEL_IQ | flags.GT_RANGE_NORMAL | flags.GT_SEMANTIC_INSTANCE)
    solid = Fixture(data, params, cfg.random_seed)
    return (data, packets, cfg, advanced, solid), replay.input_manifest(split, domain, frames)


def export(directory, *, split='fit', domain='extended', frames=None, profile=None):
    import acoustic_sim as ac
    from sim2real.tu160_sim2real.tracks import trajectory
    from sim2real.tu160_sim2real.replay import base
    from marissim.sonar import config as profiles
    (data, packets, cfg, advanced, solid), inputs = source_inputs(split, domain, frames, profile)
    desc, ids, poses, times = trajectory.track(split, frames)
    directory = Path(directory).resolve()
    directory.mkdir(parents=True, exist_ok=False)
    scene = SceneRecorder()
    slots = base.fixture_materials(scene, data, desc)
    solid.register(scene, slots, desc)
    base.geometry(scene, desc, slots, prepare_mesh=solid.assign)
    meshes = []
    for mesh_id, mesh in scene.meshes.items():
        record = dict(mesh_id=mesh_id, semantic_id=mesh.semantic_id, instance_id=mesh.instance_id,
                      is_deformable=bool(mesh.is_deformable))
        for field, key, dtype in [('vertices_xyz','vertices','<f4'),('indices_tri','indices','<u4'),
                                  ('tri_material_ids','tri_material_ids','<u4'),('normals_xyz','normals','<f4'),
                                  ('uv0_xy','uv0','<f4'),('tangents_xyzw','tangents','<f4')]:
            value = getattr(mesh, field)
            if value is not None:
                record[key] = array_file(directory, f'mesh-{mesh_id}-{key}.bin', value, dtype)
        meshes.append(record)
    cells = []
    for packet_key, packet in zip(replay.packet_keys(domain), packets, strict=True):
        q = {k:v for k,v in packet.items() if k != 'packet_key'}
        cell = profiles.suspension(data | {'tank':data['tank'] | {'suspension':q}})
        cell.packet_key = int(packet_key)
        row = scalars(cell.to_c(), ('sediment','bubbles','xyz_m','velocity_mps'))
        row.update(xyz_m=list(cell.xyz_m),velocity_mps=list(cell.velocity_mps),epoch_sec=q['epoch_s'])
        # C spectrum buffers are float32. Explicit arrays keep pointer lifetimes out of the format.
        for key in ('sediment','bubbles'):
            spectrum = getattr(cell,key)
            row[key] = {n:np.asarray(getattr(spectrum,n),dtype=np.float32).tolist() for n in ('radius_m','density_m4','width_m')}
        cells.append(row)
    native_cfg = cfg.to_c()
    config = scalars(native_cfg, ('struct_size','api_version','receiver'))
    receiver = scalars(cfg.receiver.to_c(), ('knot_count','range_m','gain'))
    receiver.update(range_m=np.asarray(cfg.receiver.range_m,dtype=np.float32).tolist(),gain=np.asarray(cfg.receiver.gain,dtype=np.float32).tolist())
    adv = advanced.as_dict()
    base_keys = [k for k,_ in ac.AcousticAdvancedPhysicsConfig._fields_ if k!='struct_size']
    acquisition = {k:v for k,v in adv.items() if k not in base_keys and k!='struct_size'}
    env = data['environment']
    instances = [r | {'transform':np.asarray(r['transform'],dtype=np.float32).ravel().tolist()} for r in scene.instances.values()]
    timeline = [dict(raw_id=int(i),timestamp_sec=float(t),reset=j==0 or ids[j-1]+1!=i,
                     pose_flu_m=pose.tolist(),selected=frames is None or i in frames)
                for j,(i,pose,t) in enumerate(zip(ids,poses,times,strict=True))]
    bundle = dict(schema='maris_native_fixture_v1',recording=desc['recording'],map=desc['map'],
        split=split,domain=domain,config=config,receiver=receiver,
        advanced=dict(base={k:adv[k] for k in base_keys},acquisition=acquisition),
        ssp=dict(temperature_c=env['temperature_c'],salinity_psu=env['salinity_psu'],turbidity_backscatter=0,
                 sea_state=env['sea_state'],depths_m=[p['depth_m'] for p in env['ssp']],sound_speeds_mps=[p['speed_mps'] for p in env['ssp']]),
        materials=list(scene.materials.values()),meshes=meshes,instances=instances,packets=cells,
        timeline=timeline,input_manifest=inputs,
        coordinates='right-handed forward-left-up metres; matrices row-major',
        camera_scope='Actual UE synchronized camera; existing optical assets unless transient geometry is explicitly enabled')
    if profile is not None:
        bundle["profile"] = profile
    raw = json.dumps(bundle,sort_keys=True,separators=(',',':'),allow_nan=False).encode()
    bundle['bundle_id'] = hashlib.sha256(raw).hexdigest()
    (directory/'manifest.json').write_text(json.dumps(bundle,ensure_ascii=False,indent=2,allow_nan=False)+'\n')
    verify(directory/'manifest.json')
    return directory/'manifest.json'


def verify(manifest):
    manifest=Path(manifest).resolve()
    bundle=json.loads(manifest.read_text())
    expected=bundle.pop('bundle_id')
    raw=json.dumps(bundle,sort_keys=True,separators=(',',':'),allow_nan=False).encode()
    if hashlib.sha256(raw).hexdigest()!=expected:
        raise ValueError('Changed bundle manifest')
    if bundle.get('profile') == 'granular':
        check_granular(bundle)
    elif bundle.get('profile') is not None or (bundle.get('input_manifest') or {}).get('profile') is not None:
        raise ValueError('Unknown or inconsistent native fixture profile')
    for mesh in bundle['meshes']:
        for desc in mesh.values():
            if not isinstance(desc,dict) or 'file' not in desc:continue
            path=manifest.parent/desc['file']
            if path.parent != manifest.parent or path.is_symlink() or digest(path) != desc['sha256']:
                raise ValueError('Changed or redirected mesh input')
            dtype=np.dtype(desc['dtype'])
            if dtype.str not in ('<f4','<u4') or path.stat().st_size!=int(np.prod(desc['shape']))*dtype.itemsize:
                raise ValueError('Invalid binary mesh length/type')
    bundle['bundle_id']=expected
    return bundle
