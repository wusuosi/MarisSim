"""Validated tank profile over the shared catalogue and receiver.

The recording has its own fast-time grid. Keep its fitted front end, exposed
fixture, cover and suspension out of the generic LF/HF and UE presets.
"""
import hashlib
from math import exp, pi, sqrt
from pathlib import Path

import yaml

from marissim.sonar import physics as shared

PLAN = Path(__file__).resolve().parents[3] / "configs/sim2real/tu160_fit.yaml"
number = shared.number
SCHEMA = dict(
    rays_per_beam=number(512, 2048, integer=True),
    acquisition=dict(tgc_exponent=number(0, 2), tgc_start_m=number(.01, 12000),
                     tgc_reference_m=number(.01, 12000), tgc_end_m=number(.01, 12000),
                     elevation_height_m=number(1e-5, 1), elevation_steering_rad=number(-pi/2, pi/2),
                     delay_step_s=number(1e-10, 1e-6),
                     delay_rms_ns=number(0, 100), delay_correlation_m=number(1e-5, .1),
                     iq_full_scale=number(1e-6, 100),
                     resonance_fraction=shared.fraction, resonance_time_s=number(0, .001)),
    layer=dict(grain_ratio=number(1, 1024), short_correlation_ratio=number(.001, 10),
               long_correlation_ratio=number(.001, 10), short_log2_sd=number(0, 3),
               long_log2_sd=number(0, 3), unresolved_log2_sd=number(0, 3)),
    cover=dict(return_power=shared.fraction, beta=shared.fraction, rms_m=number(0, 10),
               corr_m=number(1e-9, 100)),
    suspension=dict(kind=("sediment", "bubbles"), radius_m=number(1e-8, .1),
                    log_radius_sd=number(0, .5), number_m3=number(0, 1e7),
                    speed_z_mps=number(-1, 1), support_m=number(.01, 100),
                    center_z_m=number(-100, 0), epoch_s=number(0, 1e5)))


def parse(raw):
    design = yaml.load(raw, Loader=shared.UniqueKeys)
    # Reject a misspelled parameter instead of retaining the generic default.
    array = shared.array
    rx = shared.receiver_schema
    shared.check(design, dict(
        **{k: array[k] for k in ("element_pitch_m", "kaiser_beta", "phase_aberration_rad",
                                  "fractional_bandwidth", "pulse_length_m")},
        gamma=rx["display"]["gamma"], floor_db=rx["display"]["floor_db"],
        lna_knee=rx["r1"]["lna_knee"], r2=rx["r2"],
        paint_lambert_power=shared.OPTIONAL["lambert_power"], concrete=shared.bulk,
        knots_m=[shared.distance], selected=shared.name, profiles={"*": [number(-1e9, 1e9)]},
        tank=SCHEMA), "fit")
    if design["selected"] not in design["profiles"] or any(len(v) != 12 for v in design["profiles"].values()):
        raise ValueError("Expected registered 12-parameter paint / receiver profiles")
    knots = design["knots_m"]
    if .54 not in knots or any(shared.f32(a) >= shared.f32(b) for a, b in zip(knots, knots[1:])):
        raise ValueError("Fit knots must increase and include the 0.54 m gain reference")
    return design


def plan():
    return parse(PLAN.read_bytes())


def base(data):
    return {k: v for k, v in data.items() if k != "tank"}


def samples(suspension):
    # Each mark represents one physical scatterer, independent of surface
    # quadrature. The field support, not the listening window, sets N.
    return round(4*pi/3*suspension["support_m"]**3*suspension["number_m3"])


def validate(data):
    shared.validate(base(data))
    q = data["tank"]
    shared.check(q, SCHEMA, "tank")
    a = q["acquisition"]
    if not a["tgc_start_m"] <= a["tgc_reference_m"] <= a["tgc_end_m"]:
        raise ValueError("Unordered time-gain distances")
    if (a["resonance_fraction"] or a["resonance_time_s"]) and a["resonance_time_s"] < 1e-8:
        raise ValueError("Missing or invalid transmit decay time")
    hf = data["sonar_physics"]["modes"]["hf"]
    if hf["num_elements"] != 160 or hf["tx_pattern"] != "sinc":
        raise ValueError("The tank profile requires the HF sinc array")
    s = q["suspension"]
    if s["number_m3"] and not 1 <= samples(s) <= 1048576:
        raise ValueError("Unrepresentable discrete volume support")


def configure(data, name, design=None):
    design = plan() if design is None else design
    rms_um, lc_mm, pb, noise, platform, ceiling, cap, head, attack, release, tap, prob = design["profiles"][name]
    surfaces = data["materials"]["materials"]
    surfaces["painted_plastic"].update(rms_m=rms_um/1e6, corr_m=lc_mm/1000, beta=pb,
                                       lambert_power=design["paint_lambert_power"])
    array = data["sonar_physics"]["modes"]["hf"]
    if (array["num_elements"], array["element_pitch_m"], array["kaiser_beta"]) != (
            160, design["element_pitch_m"], design["kaiser_beta"]):
        raise ValueError("Frozen HF array changed")
    if surfaces["concrete"] != design["concrete"]:
        raise ValueError("Frozen concrete changed")
    array["phase_aberration_rad"] = design["phase_aberration_rad"]
    rx = data["receiver_calibration"]["devices"]["m1200d"]["hf"]
    rx["r1"].update(noise_rms=noise/1000, noise_fir_tap=tap, negative_tail_probability=prob,
                    self_noise_level=platform)
    rx["r3"].update(attack_s=attack, release_s=release, headroom_db=head, max_gain_db=cap)
    rx["display"].update(gamma=design["gamma"], ceiling_db=ceiling)


def load():
    data, hashes = shared.load()
    raw = PLAN.read_bytes()
    design = parse(raw)
    array = data["sonar_physics"]["modes"]["hf"]
    if array["element_pitch_m"] != design["element_pitch_m"]:
        raise ValueError("Nominal pitch differs from the shared HF device")
    for k in ("kaiser_beta", "fractional_bandwidth", "pulse_length_m"):
        array[k] = design[k]
    surfaces = data["materials"]["materials"]
    surfaces["concrete"] = design["concrete"]
    rx = data["receiver_calibration"]["devices"]["m1200d"]["hf"]
    rx["r1"]["lna_knee"] = design["lna_knee"]
    rx["r2"] = design["r2"]
    rx["display"]["floor_db"] = design["floor_db"]
    data["tank"] = design["tank"]
    configure(data, design["selected"], design)
    validate(data)
    return data, hashes | {PLAN.name: hashlib.sha256(raw).hexdigest()}


def register_materials(scene, data):
    return shared.register_materials(scene, base(data))


def receiver_values(data, mode):
    return shared.receiver_values(base(data), mode)


def sonar_config(data, mode):
    validate(data)
    return shared.sonar_config(base(data), mode)


def frontend(data, mode):
    import acoustic_sim as ac
    validate(data)
    front = shared.frontend(base(data), mode)
    if mode != "hf":
        return front
    t = data["tank"]
    return ac.AcousticAdvancedAcquisitionConfig.from_base(
        front, **t["acquisition"], layer=ac.AcousticLayerSpectrum(**t["layer"]),
        volume_samples_per_packet=samples(t["suspension"]))


def size_spectrum(radius, total, log_sd):
    """Eleven-point probabilists' Gauss-Hermite quadrature by number."""
    # dN/d(ln a) is Gaussian, normalized to the number density. The
    # widths convert the quadrature back to dN/da in the native ABI.
    if log_sd:
        from numpy.polynomial.hermite_e import hermegauss
        nodes, weights = hermegauss(11)
        groups = [(radius*exp(log_sd*x), total*w/sqrt(2*pi),
                   w*exp(.5*x*x)*log_sd) for x, w in zip(nodes, weights)]
    else:
        groups = [(radius, total, .5)]
    volume = sum(a**3*n for a, n, _ in groups)
    bins = [dict(radius_m=float(a), width_m=float(a*width), density_m4=float(n/(a*width)),
                 volume_share=float(a**3*n/volume)) for a, n, width in groups]
    return float(4*pi/3*volume), bins


def suspension(data):
    """One advected population. Use the same spectrum for pressure and loss."""
    from copy import deepcopy
    q = data["tank"]["suspension"]
    if not q["number_m3"]:
        return None
    env = deepcopy(base(data))
    fraction, bins = size_spectrum(q["radius_m"], q["number_m3"], q["log_radius_sd"])
    # This tank has its own suspension. Do not silently entrain the other
    # population from a generic preset at this population's velocity.
    for kind, key in (("sediment", "concentration_mg_l"), ("bubbles", "gas_fraction")):
        block = env["environment"][kind]
        if kind == q["kind"]:
            # Quartz mass in mg/L = volume fraction * 2650 kg/m³ * 1000.
            block[key] = fraction * (2650000 if kind == "sediment" else 1.)
            block["spectrum"] = bins
        else:
            block[key] = 0.
            for item in block["spectrum"]:
                item["density_m4"] = 0.
    cell = shared.medium_cell(env, (0, 0, q["center_z_m"]), q["support_m"],
                              velocity_mps=(0, 0, q["speed_z_mps"]), packet_key=1)
    cell.surface_z_m = 0.
    return cell
