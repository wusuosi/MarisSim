"""Synthetic plate controls for both receiver modes. No recording or image processing."""
import argparse
from contextlib import closing
from dataclasses import replace
from pathlib import Path
import sys

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from marissim.sonar.paths import CORE
sys.path[:0] = [str(ROOT/"python"), str(CORE/"bindings/python")]
import acoustic_sim as ac
from acoustic_sim.scenes import make_box_mesh
from sim2real.tu160_sim2real.replay import offline
from sim2real.tu160_sim2real.replay import base as replay


def plate(scene, impedance):
    scene.set_environment(ac.AcousticSSPProfile([0], [1500], turbidity_backscatter=0, sea_state=0))
    scene.register_materials([ac.AcousticMaterial(8, impedance, .5, .5, .0001)])
    scene.upsert_mesh(make_box_mesh((.61, 0, 0), (.08, .4, .4), 1, 8, 13, 1))


def pose(x, t=0.):
    transform = np.eye(4)
    transform[0, 3] = x
    return ac.AcousticPoseMotion(transform, timestamp_sec=t)


def lf_control(data):
    cfg = replay.profiles.sonar_config(data, "lf")
    cfg = replace(cfg, num_beams=64, num_range_bins=128, rays_per_beam=64,
                  max_bounces=1, range_max_m=4, output_mask=5)
    with closing(ac.AcousticScene()) as scene:
        plate(scene, 1.5001e6)
        with closing(ac.AcousticSensor(scene, cfg)) as sensor:
            sensor.set_advanced_physics(replay.profiles.frontend(data, "lf"))
            knee = sensor.render_ping(pose(-1), clean=True)
            # The original return lies inside the soft knee. Verify the
            # boost rail on the same plate at half pressure as well.
            scene.register_materials([ac.AcousticMaterial(8, 1.5001e6, .5, .5, .0001,
                                                          transmission_loss=.75)])
            weak = sensor.render_ping(pose(-1), clean=True, reset=True)
            np.testing.assert_allclose(weak["clean_iq"], .5*knee["clean_iq"], atol=2.e-8)
            strong = sensor.render_ping(pose(-.1), clean=True, reset=True)
            sensor.update_config(replace(cfg, receiver=replace(cfg.receiver, max_gain_db=0)))
            control = sensor.render_ping(pose(-1), clean=True)
    for arm in ("clean_iq", "beam_iq"):
        assert weak[arm].tobytes() == control[arm].tobytes()
    result = {}
    for name, ping in (("control", control), ("weak", weak), ("knee", knee), ("strong", strong)):
        z = abs(ping["clean_iq"])
        row, beam = np.unravel_index(z.argmax(), z.shape)
        assert z[row, beam] > 0
        result[name] = dict(row=int(row), beam=int(beam), pressure=float(z[row, beam]),
                            fixed_dn=int(ping["clean_fixed"][row, beam]),
                            noisy_dn=int(ping["noisy_display"][row, beam]))
        for arm in ("noisy", "free"):
            g = getattr(ping["receiver_state"], arm+"_gain")
            result[name][arm+"_db"] = float(20*np.log10(float(g[row])))
    return result


def hf_trace(data):
    cfg, frontend = replay.sensor(data)
    trace = offline.gain_trace(data)
    # Two continuous segments at 20 Hz, separated by a reset.
    with closing(ac.AcousticScene()) as scene:
        plate(scene, 9.e6)
        with closing(ac.AcousticSensor(scene, cfg)) as sensor:
            sensor.set_advanced_physics(frontend)
            for i in (*range(6), *range(10, 16)):
                ping = sensor.render_ping(pose(.04*(i % 10), .05*i), clean=True, reset=i in (0, 10))
                trace.append(i, ping["receiver_state"])
    return trace.report()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("receipt", type=Path)
    args = parser.parse_args()
    config, hashes = replay.profiles.load()
    offline.write(args.receipt, dict(source="synthetic plates", sha256=hashes,
                                     lf=lf_control(config), hf=hf_trace(config)))
