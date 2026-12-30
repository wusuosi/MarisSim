"""Effective painted-model-v2 settings shared by replay and offline calibration."""
import hashlib
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
FIXTURE = ROOT / "configs/sim2real/fixture.json"
DEFAULTS = {
    "LNA_KNEE": 0., "LNA_DELAY_NS": 0., "CROSSTALK": 0.,
    "PARTICLE_DENSITY": 0., "PARTICLE_M": 0., "FLOOR_SHARE": 0.,
    "REFINED": 0, "MACRO_M": .012, "SLOPE": 0., "COVERAGE": 0., "EDGE_LENGTH_M": 0.,
    "DELAY_NS": 0., "DELAY_CORR_M": .006,
    "LATTICE": 0, "COMPRESSED": 0, "EDGE_SIGMA_M": 0., "STRUT_DIFFUSION": 0., "EDGE_MIX": 0.,
    "ENABLE": 1, "MIRROR": 1, "ROUGH": 1, "EDGES": 1, "WAVE": 1,
    "ALPHA": .12, "CELL_M": .003, "EDGE_WIDTH_M": .002,
    "GRAZING_MIX": 0., "TX_LENGTH_M": 0., "ELEVATION_SCALE": 1.,
    "EDGE_SHARE": .65, "WS": .45, "WD": .08, "TAPER": .3,
}
LIMITS = {
    "LNA_KNEE": (0, 1), "LNA_DELAY_NS": (0, 80), "CROSSTALK": (0, .45),
    "PARTICLE_DENSITY": (0, 8000), "PARTICLE_M": (0, .02), "FLOOR_SHARE": (0, 1),
    "MACRO_M": (.003, .08), "SLOPE": (0, 1), "COVERAGE": (0, 1), "EDGE_LENGTH_M": (0, .05),
    "DELAY_NS": (0, 60), "DELAY_CORR_M": (.002, .025),
    "EDGE_SIGMA_M": (0, .001), "STRUT_DIFFUSION": (0, 1), "EDGE_MIX": (0, 1),
    "ALPHA": (.04, .5), "CELL_M": (.0005, .02), "EDGE_WIDTH_M": (.0002, .006),
    "GRAZING_MIX": (0, 1), "TX_LENGTH_M": (0, 1), "ELEVATION_SCALE": (.7, 1.5),
    "EDGE_SHARE": (0, 1), "WS": (0, 1), "WD": (0, 1), "TAPER": (0, 1),
}
APERTURE = {
    "ACTIVE": "134,154,160,160,160", "BETA": "3.5,2.6,1.9,1.6,1.2",
    "PHASE": ".425,.4625,.5,.5375,.575", "COSINE": ".85,.925,1,1.075,1.15",
}
BASE = {
    "STRUT": 1, "STRUT_Z": 2500000, "STRUT_C": 2300, "STRUT_WS": .5,
    "STRUT_WD": .4, "STRUT_ROUGH_M": .004, "ENV": 1, "AMBIENT_SCALE": .1,
    "SELF_NOISE_SCALE": 1, "NOISE_CORR": .35, "NOISE_SPATIAL": .35,
    "MULTIPATH_FAR_SCALE": 1, "BRDF": 0, "MICRONORMAL": 0, "DIAG": 0,
}


def validate(values):
    if values.keys() - DEFAULTS.keys():
        raise ValueError("Unknown V14 setting")
    p = DEFAULTS | values
    for name, v in p.items():
        if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v):
            raise ValueError(name)
        if name in LIMITS:
            lo, hi = LIMITS[name]
            if not lo <= v <= hi:
                raise ValueError(name)
        elif type(v) is not int or v not in (0, 1):
            raise ValueError(name)
    if p["LNA_DELAY_NS"] and not p["LNA_KNEE"]:
        raise ValueError("Overload delay requires LNA_KNEE")
    if bool(p["PARTICLE_DENSITY"]) != bool(p["PARTICLE_M"]) or (p["PARTICLE_M"] and not p["WAVE"]):
        raise ValueError("Particle echoes require density, scattering length and WAVE")
    if 0 < p["EDGE_LENGTH_M"] < .0005:
        raise ValueError("EDGE_LENGTH_M")
    if p["WS"] + p["WD"] > 1:
        raise ValueError("Passive scattering requires WS + WD <= 1")
    return p


def environment(values):
    p = validate(values)
    return {
        "MARIS_133_FIXTURE": "painted-model-v2", "MARIS_134_P0": "1", "MARIS_134_P1": "1",
        **{"MARIS_134_"+k: v for k, v in APERTURE.items()},
        **{"MARIS_135_"+k: str(v) for k, v in BASE.items()},
        **{"MARIS_14_"+k: str(v) for k, v in p.items()},
    }


def replay_environment(environ, physics):
    """Resolve defaults explicitly. Reject stale native switches and silent no-ops."""
    if environ.get("MARIS_14_ENABLE", "0") == "0":
        return {}
    values = {}
    for name, value in environ.items():
        if name.startswith("MARIS_14_"):
            key = name.removeprefix("MARIS_14_")
            if key not in LIMITS and value not in ("0", "1"):
                raise ValueError(name)
            values[key] = float(value) if key in LIMITS else int(value)
    if any(physics["MARIS_135_"+k] != "0" for k in ("BRDF", "MICRONORMAL")):
        raise ValueError("Legacy surface models conflict with V14")
    resolved = environment(values)
    if "MARIS_135_NOISE_CORR" in physics and "MARIS_135_NOISE_SPATIAL" not in physics:
        resolved["MARIS_135_NOISE_SPATIAL"] = physics["MARIS_135_NOISE_CORR"]
    if "MARIS_135_AMBIENT_SCALE" not in physics:
        resolved["MARIS_135_AMBIENT_SCALE"] = "1"
    return resolved | physics


def fixture(candidate=None):
    data = json.loads(FIXTURE.read_text())
    if candidate is not None:
        for key, value in data["candidate"].items():
            if candidate.get(key) != value:
                raise ValueError(f"UE candidate differs from offline fixture at {key}")
    return data


def verify_build(lib, ptx):
    """Reject mismatched artifacts even when both private layouts have the same size."""
    hashes = {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in (lib, ptx)}
    if hashes != json.loads((lib.parent / "acoustic_pair.json").read_text()):
        raise ValueError("Acoustic library/PTX checksum mismatch")
    if b"MARIS_14_ENABLE" not in lib.read_bytes() or (lib.parent / "shell_options.txt").read_text().strip() != "-DFLS_SHELL_AIR=1":
        raise ValueError("Expected V14 air-backed build")
    return hashes
