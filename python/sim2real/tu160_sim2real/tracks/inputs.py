"""Frozen Play fit track and fixture mesh reader, independent of historical receivers.

Source is pinned by candidate hashes. Keep its fit-only interpolation,
mesh checksums and topology here without importing the replay driver.
"""
import ctypes
import csv
import struct
import hashlib
import itertools
import json
from pathlib import Path

import numpy as np
from scipy.spatial.transform import Rotation

from marissim.sonar.profile import ROOT, FIXTURE
from marissim.sonar.recording import read_play
from scipy.interpolate import CubicSpline
from scipy.spatial.transform import RotationSpline
from marissim.sonar.recording import FIXTURE_DR_M as DR_M, FIXTURE_SHAPE as SHAPE
from marissim.sonar.gate import IDS, group_for


FIT_IDS = tuple(i for i in IDS["play2"] if group_for("play2", i) == "fit")
if len(FIT_IDS) != 541 or IDS["play2"] != range(716):
    raise ValueError("Unexpected Play 2 split")


def assert_fit_only_frames(frames, ids=None):
    """Accept ordered (tag, raw_id) pairs, or a tag and an iterable of raw IDs."""
    if ids is not None:
        try:
            frames = zip(itertools.repeat(frames), ids)
        except TypeError as exc:
            raise ValueError("Expected an iterable of raw IDs") from exc
    result = []
    try:
        for tag, i in frames:
            # group_for alone treats unknown tags and out-of-range IDs as Play 2.
            if (tag != "play2" or isinstance(i, bool) or not isinstance(i, (int, np.integer))
                    or i not in IDS["play2"] or group_for(tag, int(i)) != "fit"
                    or (result and i <= result[-1][1])):
                raise ValueError(f"Expected ordered Play 2 fit IDs only, got {tag} {i}")
            result.append((tag, int(i)))
    except TypeError as exc:
        raise ValueError("Expected (tag, raw_id) pairs") from exc
    if not result:
        raise ValueError("Empty fit set")
    return tuple(result)


MAIN = Path("/home/ps/Desktop/HoloOcean-develop/MarisSim")
CAMERA = ROOT / "configs/sim2real/play2_camera.csv"
CLOCK = MAIN / "真实数据/hit_server_play2/synchronization_matches.csv"
RIG = ROOT / "configs/sim2real/play_rig.json"
SCENE = ROOT / "configs/sim2real/play2_fixture.json"
MESH = MAIN / "unreal/Plugins/MarisEnv_Tu160Sim2Real/Content/Exclusive/SM_Tu160_55cm.uasset"
DECODER = ROOT / "environments/sim2real/tools/libooz.so"


def load_truth(frames):
    frames = assert_fit_only_frames(frames)
    folder = MAIN / "真实数据/hit_server_play2/sonar"
    truth = np.empty((len(frames), *SHAPE), np.float32)
    for row, (_, raw_id) in zip(truth, frames):
        path = folder / f"pair_{raw_id:06d}.png"
        if path.resolve() != path:
            raise ValueError("Refusing redirected recording path")
        image, _ = read_play(path)
        row[:] = image / 255.
    return truth


def _sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def trajectory(frames):
    frames = assert_fit_only_frames(frames)
    scene = json.loads(SCENE.read_text())
    rig = json.loads(RIG.read_text())
    # Clock and pose metadata only. Independent splines avoid bridging any holdout.
    with CLOCK.open() as f:
        rows = {int(r["pair_index"]): r for r in csv.DictReader(f) if int(r["pair_index"]) in FIT_IDS}
    with CAMERA.open() as f:
        track = {int(r[0]): np.array(r[1:], float) for r in list(csv.reader(f))[1:] if int(r[0]) in FIT_IDS}
    if tuple(rows) != FIT_IDS or tuple(track) != FIT_IDS or scene["recording"] != "play2":
        raise ValueError("Invalid fit track")
    epoch = int(rows[0]["camera_utc_unix_ns"])
    poses = {}
    for ids in np.split(FIT_IDS, np.flatnonzero(np.diff(FIT_IDS) != 1) + 1):
        a, b = [np.array([int(rows[i][k+"_utc_unix_ns"])-epoch for i in ids])*1e-9
                for k in ("camera", "sonar")]
        t = b + rig["clock_delta_s"]
        if np.max(abs(t-a)) > .55*np.median(np.diff(a)) or np.any(np.diff(b) <= 0):
            raise ValueError("Invalid ping clock")
        x = np.stack([track[i] for i in ids])
        optical = np.tile(np.eye(4), (len(x), 1, 1))
        optical[:, :3, 3] = CubicSpline(a, x[:, :3])(t)
        optical[:, :3, :3] = RotationSpline(a, Rotation.from_quat(x[:, 3:]))(t).as_matrix()
        sensor = optical @ np.linalg.inv(rig["T_sonar_optical_from_camera"])
        sensor[:, :3, :3] = sensor[:, :3, :3] @ np.array([[0,-1,0],[0,0,-1],[1,0,0]])
        world = np.asarray(scene["T_pool_from_body"]) @ sensor
        poses.update(zip(ids, zip(world, b)))
    world, times = zip(*(poses[i] for _, i in frames))
    return scene, np.stack(world), np.array(times)


BAKED_SLOTS = (
    ("painted_plastic", 1138),
    ("painted_plastic_shell", 1475),
    ("exhaust", 164),
    ("end", 176),
    ("panel", 1353),
    ("strap", 2708),
)


def _decode_baked_mesh(decoder=None):
    """Decode the baked MeshDescription in SM_Tu160_55cm.uasset in FLU metres with normals."""
    raw = MESH.read_bytes()
    if hashlib.sha256(raw).hexdigest() != "2ce6064f0b580789ec95a975fb2e1c6fcf1d2f763d62f0d5540868bf9ca4ad7f":
        raise ValueError("Unexpected asset revision")
    decoder = decoder or DECODER
    if not decoder.is_file():
        raise RuntimeError("Run bash scripts/build_mesh_decoder.sh once")
    decode = getattr(ctypes.CDLL(str(decoder)), "_Z17Kraken_DecompressPKhmPhm")
    decode.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t]
    start = raw.index(bytes.fromhex("b7756362"))
    total = int.from_bytes(raw[start+16:start+24], "big")
    chunks = []
    pos = start + 64
    rem = total
    while rem > 0:
        chunks.append(struct.unpack_from(">I", raw, pos)[0])
        pos += 4
        rem -= min(262144, rem)
    cursor = pos
    data = bytearray()
    for size in chunks:
        n = min(262144, total-len(data))
        buf = ctypes.create_string_buffer(n+256)
        if decode(raw[cursor:cursor+size], size, buf, n) != n:
            raise ValueError("Corrupt mesh block")
        cursor += size
        data.extend(buf[:n])
    if hashlib.sha256(data).hexdigest() != "9e9ca2ffb2f9e4e8f22bc0293413b80c6a5411c4920f1576cd854ec739a6f911":
        raise ValueError("Mesh decode failed")

    def attribute(name, dtype):
        offset = data.index(name + b"\x00") + len(name) + 1
        _, _, _, _, _, stride, count = struct.unpack_from("<7I", data, offset)
        return np.frombuffer(data, dtype, count*(stride//4), offset+28)

    v = attribute(b"Position ", "<f4").reshape(-1, 3)
    instance = attribute(b"VertexIndex", "<u4")
    triangles = attribute(b"VertexInstanceIndex", "<u4")
    # Baked RH OBJ was auto-converted to UE LH (Y flipped, winding kept as stored).
    faces = instance[triangles].reshape(-1, 3)
    normals_inst = attribute(b"Normal", "<f4").reshape(-1, 3) * np.array([1.0, -1.0, 1.0], dtype=np.float32)
    normals = np.zeros_like(v, dtype=np.float32)
    normals[instance] = normals_inst
    if len(faces) != 7014 or faces.max() >= len(v) or not np.isfinite(v).all():
        raise ValueError("Invalid topology")
    return v * [.01, -.01, .01], faces, normals


def aircraft(decoder=None):
    """Return baked FixedAircraft vertices (FLU m) and faces."""
    v, faces, _ = _decode_baked_mesh(decoder)
    return v, faces


def aircraft_normals(decoder=None):
    """Return baked FixedAircraft per-vertex normals in FLU (zero where face normals apply)."""
    _, _, normals = _decode_baked_mesh(decoder)
    return normals
