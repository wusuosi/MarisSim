"""Strict Phase 4 profile schema. Run with python python/marissim/physics.py.

Only PyYAML is required. Numerical bounds are input guards for these priors,
not claims about the validity of a scattering law at a particular frequency.
"""
import argparse
from ctypes import c_float
import hashlib
import json
from math import isclose, isfinite, pi
from pathlib import Path

import yaml

DEFAULT = Path(__file__).resolve().parents[3] / "configs/physics"
MATERIALS = ("steel concrete painted_plastic glass wood aluminum rigid_pvc acrylic rubber "
             "soft_mud fine_sand silt coarse_sand gravel rock").split()


class UniqueKeys(yaml.SafeLoader):
    def construct_mapping(self, node, deep=False):
        data = super().construct_mapping(node, deep)
        if len(data) != len(node.value) or not all(type(k) is str for k in data):
            raise ValueError(f"Expected unique string keys at {node.start_mark}")
        return data


def f32(value):
    """Use the actual C ABI precision for ordering checks."""
    return c_float(value).value


def number(lo, hi, *, integer=False):
    def check(x):
        return (type(x) in ((int,) if integer else (int, float))
                and lo <= x <= hi and isfinite(x)
                and isfinite(f32(x)) and (x == 0 or f32(x) != 0))
    return check


# A mapping requires exactly its declared keys. A list describes repeated
# records, a tuple enumerates choices and a callable constrains a scalar.
def name(s):
    return isinstance(s, str) and bool(s.strip())


fraction = number(0, 1)
distance = number(0, 12000)
speed = number(1, 20000)
bulk = dict(model=("fluid", "elastic_halfspace"), impedance=number(1, 1e9),
            cp_mps=speed, cs_mps=number(0, 20000), rms_m=number(0, 10),
            corr_m=number(1e-9, 100), beta=fraction)
OPTIONAL = dict(lambert_mu_db=number(-300, 0), lambert_power=number(1e-6, 64),
                longitudinal_loss_np_m=number(0, 1e6), shear_loss_np_m=number(0, 1e6))
shell = dict(material=tuple(MATERIALS), model=("elastic_layer",),
             thickness_m=number(1e-9, 100), backing=("air", "water"))
spectrum = [dict(radius_m=number(1e-8, .1), density_m4=number(0, 3.4e38),
                 width_m=number(1e-12, .2), volume_share=fraction)]
array = dict(num_elements=number(16, 512, integer=True), element_pitch_m=number(1e-9, 1),
             aperture_m=number(1e-8, 512), tx_pattern=("sinc", "cosine"),
             rx_pattern=("kaiser_das",), kaiser_beta=number(0, 20),
             phase_aberration_rad=number(0, pi), beam_width_deg=number(.01, 180),
             fractional_bandwidth=number(1e-4, 1), num_subbands=(3, 5, 7),
             azimuth_fov_deg=number(.01, 180), elevation_fov_deg=number(.01, 180),
             pulse_length_m=number(1e-8, 100), range_min_m=distance, range_max_m=distance,
             num_range_bins=number(32, 2048, integer=True), num_beams=number(32, 1024, integer=True))
receiver_schema = dict(r1=dict(self_noise_level=fraction, noise_rms=number(0, 1), negative_tail_probability=fraction,
                        tail_scale_db=number(0, 120), lna_knee=fraction, noise_fir_tap=fraction),
                r2=[dict(range_m=distance, gain=number(0, 1e6))],
                r3=dict(attack_s=number(1e-9, 3600), release_s=number(1e-9, 3600),
                        max_gain_db=number(-120, 120), headroom_db=number(0, 120)),
                display=dict(floor_db=number(-500, 500), ceiling_db=number(-500, 500),
                             gamma=number(.001, 100)))
header = dict(version=(2,), source=name)
SCHEMA = {
    "materials": dict(**header, materials=dict.fromkeys(MATERIALS, bulk),
                      interfaces=dict(water_air=bulk), structures={"*": shell}),
    "environment": dict(**header, temperature_c=number(-3, 50), salinity_psu=number(0, 50),
                        depth_m=distance, pressure_pa=number(1000, 1e8), sea_state=number(0, 6),
                        ssp=[dict(depth_m=distance, speed_mps=number(1000, 2000))],
                        sediment=dict(concentration_mg_l=number(0, 2650), packet_mg_l=number(.001, 2650), spectrum=spectrum),
                        bubbles=dict(gas_fraction=number(0, .001), packet_fraction=number(1e-15, .001), spectrum=spectrum),
                        optical=dict(extinction_per_m=number(0, 1e6), backscatter_per_m=number(0, 1e6))),
    "sonar_physics": dict(**header, device=name, backend=("ELEMENT_HQ",),
                          modes=dict(lf=dict(**array, center_freq_hz=(1200000,)),
                                     hf=dict(**array, center_freq_hz=(2100000,)))),
    "receiver_calibration": dict(**header, devices={"*": dict(lf=receiver_schema, hf=receiver_schema)}),
}


def check(value, schema, path):
    if isinstance(schema, dict):
        if not isinstance(value, dict) or not value:
            raise ValueError(f"{path} requires a nonempty mapping")
        if schema is bulk:
            schema = schema | {k: v for k, v in OPTIONAL.items() if k in value}
        if "*" not in schema and value.keys() != schema.keys():
            raise ValueError(f"{path} missing or unknown keys {schema.keys() ^ value.keys()}")
        for key, item in value.items():
            if not name(key):
                raise ValueError(f"Invalid key in {path}")
            check(item, schema.get(key, schema.get("*")), f"{path}.{key}")
    elif isinstance(schema, list):
        if not isinstance(value, list) or not value:
            raise ValueError(f"{path} requires a nonempty list")
        for i, item in enumerate(value):
            check(item, schema[0], f"{path}[{i}]")
    elif isinstance(schema, tuple):
        if type(value) != type(schema[0]) or value not in schema:
            raise ValueError(f"{path} expected one of {schema}")
    elif not schema(value):
        raise ValueError(f"Invalid {path} = {value!r}")


def increasing(rows, key):
    if any(f32(a[key]) >= f32(b[key]) for a, b in zip(rows, rows[1:])):
        raise ValueError(f"{key} must be strictly increasing")


def validate(data):
    check(data, SCHEMA, "v15")
    library, env = data["materials"], data["environment"]
    for key, mat in (library["materials"] | library["interfaces"]).items():
        fluid = mat["model"] == "fluid"
        if fluid != (mat["cs_mps"] == 0) or f32(mat["cs_mps"]) >= f32(mat["cp_mps"]):
            raise ValueError(f"Inconsistent shear speed for {key}")
        if fluid and mat.get("shear_loss_np_m", 0):
            raise ValueError(f"Shear loss in fluid {key}")
        if (key == "water_air" and not fluid) or (key in {"steel", "concrete", "rock", "painted_plastic", "rigid_pvc", "acrylic"} and fluid):
            raise ValueError(f"Invalid reflection model for {key}")
    for key, structure in library["structures"].items():
        if (key in MATERIALS or key == "water_air"
                or library["materials"][structure["material"]]["model"] != "elastic_halfspace"):
            raise ValueError(f"Invalid elastic structure {key}")
    if len(env["ssp"]) > 64:
        raise ValueError("SSP exceeds ABI capacity")
    increasing(env["ssp"], "depth_m")
    for field, amount in (("sediment", "concentration_mg_l"), ("bubbles", "gas_fraction")):
        samples = env[field]["spectrum"]
        increasing(samples, "radius_m")
        if (len(samples) > 256 or any(f32(x["width_m"]) > 2*f32(x["radius_m"]) for x in samples)
                or not isclose(sum(x["volume_share"] for x in samples), 1, rel_tol=1e-7)):
            raise ValueError(f"Invalid {field} quadrature or packet composition")
        volume = sum(4*pi/3*f32(x["radius_m"])**3*f32(x["width_m"])*f32(x["density_m4"])
                     for x in samples)
        expected = f32(env[field][amount]) / (2650000 if field == "sediment" else 1)
        if abs(volume-expected) > 2e-5*expected:
            raise ValueError(f"Inconsistent {field} loading and spectrum")
    if env["optical"]["backscatter_per_m"] > env["optical"]["extinction_per_m"]:
        raise ValueError("Optical backscatter exceeds extinction")
    sonar = data["sonar_physics"]
    devices = data["receiver_calibration"]["devices"]
    if sonar["device"] not in devices:
        raise ValueError("Missing calibration for sonar device")
    for device in devices.values():
        for rx in device.values():
            increasing(rx["r2"], "range_m")
            if not 2 <= len(rx["r2"]) <= 65536 or f32(rx["display"]["floor_db"]) >= f32(rx["display"]["ceiling_db"]):
                raise ValueError("Invalid R2 curve or display interval")
    for mode, cfg in sonar["modes"].items():
        if not isclose(cfg["aperture_m"], (cfg["num_elements"]-1)*cfg["element_pitch_m"], rel_tol=1e-6):
            raise ValueError(f"Inconsistent {mode} aperture")
        curve = devices[sonar["device"]][mode]["r2"]
        if not (f32(curve[0]["range_m"]) <= f32(cfg["range_min_m"])
                < f32(cfg["range_max_m"]) <= f32(curve[-1]["range_m"])):
            raise ValueError(f"Invalid {mode} range or insufficient R2 coverage")


def load(directory=DEFAULT):
    """Return validated snapshots and hashes of the exact bytes parsed."""
    data, hashes = {}, {}
    for layer in SCHEMA:
        path = Path(directory) / f"{layer}.yaml"
        raw = path.read_bytes()
        data[layer] = yaml.load(raw, Loader=UniqueKeys)
        hashes[path.name] = hashlib.sha256(raw).hexdigest()
    validate(data)
    return data, hashes


# Preserve UE slots 0..10, including two non-catalog geometry presets.
SLOTS = ("concrete steel water_air rock fine_sand soft_mud rubber wood - - glass "
         "painted_plastic aluminum rigid_pvc acrylic silt coarse_sand gravel").split()


def catalog(data):
    """Yield the same flat ABI slots for Python and the compiled bridge."""
    validate(data)
    layer = data["materials"]
    bulk = layer["materials"] | layer["interfaces"]
    structures = layer["structures"]
    for slot, key in enumerate(SLOTS + sorted(structures)):
        if slot in (8, 9):
            continue
        if key in structures:
            shape = structures[key]
            yield slot, key, bulk[shape["material"]] | shape
        else:
            yield slot, key, bulk[key]


def register_materials(scene, data):
    """Upload all bulk, interface and derived structure slots. Return name -> ID."""
    import acoustic_sim as ac
    names, materials = {}, []
    for slot, key, m in catalog(data):
        shape = ac.AcousticStructure(
            model=ac.AcousticReflectionModel[m["model"].upper()],
            shear_speed_mps=m["cs_mps"],
            longitudinal_loss_np_m=m.get("longitudinal_loss_np_m", 0),
            shear_loss_np_m=m.get("shear_loss_np_m", 0),
            thickness_m=m.get("thickness_m", 0),
            backing=ac.AcousticBacking[m.get("backing", "water").upper()])
        materials.append(ac.AcousticMaterial(
            slot, m["impedance"], 1-m["beta"], m["beta"], m["rms_m"], m["corr_m"],
            flags=int(key == "water_air"), longitudinal_speed_mps=m["cp_mps"], structure=shape,
            beta=m["beta"], lambert_mu_db=m.get("lambert_mu_db", 0),
            lambert_power=m.get("lambert_power", 2)))
        names[key] = slot
    scene.register_materials(materials)
    return names


def receiver_values(data, mode):
    validate(data)
    rx = data["receiver_calibration"]["devices"][data["sonar_physics"]["device"]][mode]
    display = rx["display"]
    # The FIR is applied to array channels via AcousticAdvancedPhysicsConfig.
    detector = {k: v for k, v in rx["r1"].items() if k not in ("noise_fir_tap", "self_noise_level")}
    return dict(**detector, **rx["r3"], range_m=[x["range_m"] for x in rx["r2"]],
                gain=[x["gain"] for x in rx["r2"]], display_floor_db=display["floor_db"],
                display_ceiling_db=display["ceiling_db"], gamma=display["gamma"])


def receiver(data, mode):
    import acoustic_sim as ac
    return ac.AcousticReceiverCalibration(**receiver_values(data, mode))


def sonar_config(data, mode):
    """Build a calibrated preset before any explicit recording grid overrides."""
    import acoustic_sim as ac
    sonar = data["sonar_physics"]
    preset = sonar["modes"][mode]
    receiver_mode = data["receiver_calibration"]["devices"][sonar["device"]][mode]
    return ac.AcousticSonarConfig(
        mode={"lf": ac.AcousticMode.M1200D_LF_1200KHZ, "hf": ac.AcousticMode.M1200D_HF_2100KHZ}[mode],
        **{k: preset[k] for k in ("center_freq_hz", "num_elements", "element_pitch_m", "pulse_length_m",
                                 "azimuth_fov_deg", "elevation_fov_deg", "beam_width_deg", "range_min_m",
                                 "range_max_m", "num_beams", "num_range_bins")},
        gain_db=0, self_noise_level=receiver_mode["r1"]["self_noise_level"], receiver=receiver(data, mode))


def frontend(data, mode):
    """Shared calibrated array and per-element noise for replay and UE."""
    import acoustic_sim as ac
    sonar = data["sonar_physics"]
    array = sonar["modes"][mode]
    r1 = data["receiver_calibration"]["devices"][sonar["device"]][mode]["r1"]
    return ac.AcousticAdvancedPhysicsConfig(
        **{k: array[k] for k in ("num_subbands", "kaiser_beta", "pulse_length_m",
                                 "fractional_bandwidth", "phase_aberration_rad")},
        noise_fir_tap=r1["noise_fir_tap"],
        elevation_sidelobe_strength=float(array["tx_pattern"] == "sinc"), ambient_noise_pressure=0)


def medium_header(data):
    """Compile the validated packet priors into the standalone water module."""
    validate(data)
    env = data["environment"]
    lines = ["#pragma once", "// Generated by physics.py --medium from environment.yaml.",
             "namespace MarisWater::Profile", "{"]
    for name, value in (("Temperature", env["temperature_c"]), ("Salinity", env["salinity_psu"]),
                        ("Depth", env["depth_m"]), ("Pressure", env["pressure_pa"]),
                        ("SandMgL", env["sediment"]["packet_mg_l"]),
                        ("GasFraction", env["bubbles"]["packet_fraction"])):
        lines.append(f"inline constexpr float {name} = {float(value)!r}f;")
    for name, block in (("Sand", "sediment"), ("Gas", "bubbles")):
        for key, suffix in (("radius_m", "Radius"), ("width_m", "Width"), ("volume_share", "Share")):
            values = ", ".join(f"{float(x[key])!r}f" for x in env[block]["spectrum"])
            lines.append(f"inline constexpr float {name}{suffix}[] = {{{values}}};")
    return "\n".join(lines+["}", ""])


def medium_cell(data, xyz_m, radius_m, velocity_mps=(0, 0, 0), packet_key=0):
    """Bind absolute, measured number spectra without applying the source priors."""
    import acoustic_sim as ac
    validate(data)
    env = data["environment"]

    def bins(block):
        return ac.AcousticRadiusSpectrum(*[[x[key] for x in env[block]["spectrum"]]
                                           for key in ("radius_m", "density_m4", "width_m")])

    return ac.AcousticMediumCell(xyz_m, radius_m, velocity_mps, env["temperature_c"],
                                 env["salinity_psu"], env["pressure_pa"],
                                 env["sediment"]["concentration_mg_l"], env["bubbles"]["gas_fraction"],
                                 bins("sediment"), bins("bubbles"), packet_key)


def bridge_header(data):
    """Generate UE C++ constants without introducing a runtime YAML dependency."""
    lines = ["// Generated by physics.py --bridge from materials.yaml", "#pragma once",
             '#include "acoustic_c_api.h"', "", "namespace AcousticCatalog {",
             f'constexpr unsigned Count = {len(SLOTS)+len(data["materials"]["structures"])};',
             "constexpr const char* Names[Count] = {",
             *[f'    "{name}",' for name in SLOTS + sorted(data["materials"]["structures"])],
             "};", "inline void Populate(AcousticMaterialDesc* out) {"]

    def f(v):
        return f"{float(v)!r}f"

    for slot, key, m in catalog(data):
        if not key.isidentifier() or not key.isascii():
            raise ValueError(f"Invalid bridge name {key}")
        flag = " | ACOUSTIC_MAT_FLAG_WATER_AIR_INTERFACE" if key == "water_air" else ""
        lines.extend([
            f"    {{ // {key}",
            f"        auto& d=out[{slot}];",
            f"        d={{}}; d.material_id={slot}; d.flags=ACOUSTIC_MAT_FLAG_LAMBERT{flag};",
            f'        d.acoustic_impedance={f(m["impedance"])}; d.longitudinal_speed_mps={f(m["cp_mps"])};',
            f'        d.roughness_rms_m={f(m["rms_m"])}; d.corr_length_m={f(m["corr_m"])};',
            f'        d.beta={f(m["beta"])}; d.lambert_mu_db={f(m.get("lambert_mu_db",0))}; '
            f'd.lambert_power={f(m.get("lambert_power",2))};',
            f'        d.structure={{ACOUSTIC_{m["model"].upper()}, {f(m["cs_mps"])}, '
            f'{f(m.get("longitudinal_loss_np_m",0))}, {f(m.get("shear_loss_np_m",0))}, '
            f'{f(m.get("thickness_m",0))}, ACOUSTIC_BACKING_{m.get("backing","water").upper()}}};',
            "    }"])
    return "\n".join(lines + ["}", "} // namespace AcousticCatalog", ""])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", nargs="?", type=Path, default=DEFAULT)
    parser.add_argument("--snapshot", action="store_true", help="Include validated profiles in JSON output")
    parser.add_argument("--bridge", type=Path, help="Write static bridge material descriptors")
    parser.add_argument("--medium", type=Path, help="Write MarisWater packet priors")
    args = parser.parse_args()
    profiles, hashes = load(args.directory)
    if args.medium:
        args.medium.write_text(medium_header(profiles), encoding="utf-8")
    if args.bridge:
        args.bridge.write_text(bridge_header(profiles), encoding="utf-8")
    print(json.dumps(dict(sha256=hashes, **({"profiles": profiles} if args.snapshot else {})), indent=2))
