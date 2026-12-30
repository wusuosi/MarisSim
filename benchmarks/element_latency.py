"""Single-band M=64 regression. Run in separate processes per native library."""
from pathlib import Path
import sys
import numpy as np
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'third_party/ocean-acoustic-fls/bindings/python'))
from acoustic_sim import (AcousticScene, build_indoor_pool_pipes_scene, AcousticSensor,
                          AcousticBackendMode, AcousticOutputFlags, AcousticPoseMotion,
                          AcousticSonarConfig, make_pose_matrix)
from acoustic_sim.wrapper import AcousticAdvancedPhysicsConfig


def measure():
    scene=AcousticScene(0)
    build_indoor_pool_pipes_scene(scene)
    cfg=AcousticSonarConfig(backend=AcousticBackendMode.ELEMENT_HQ,num_elements=64,
                            range_max_m=14.,random_seed=777,
                            output_mask=int(AcousticOutputFlags.BEAM_IQ|AcousticOutputFlags.POLAR_INTENSITY))
    sensor=AcousticSensor(scene,cfg)
    sensor.set_advanced_physics(AcousticAdvancedPhysicsConfig(num_subbands=1))
    pose=AcousticPoseMotion(transform_4x4=make_pose_matrix(-4.2,0.,-.5,pitch_deg=8.))
    times=[]
    for _ in range(220):
        ping=sensor.render_ping(pose)
        times.append(ping['stats'].psf_ms)
    iq=ping['beam_iq'].copy()
    sensor.close()
    scene.close()
    if not np.isfinite(iq).all() or not np.any(iq):
        raise RuntimeError('Invalid IQ')
    print('PSF P50/P95 ms',np.percentile(times[20:],[50,95]))
    np.savez(sys.argv[1],iq=iq,ms=times[20:])
    if len(sys.argv)>2:
        ref=np.load(sys.argv[2])
        err=np.max(abs(iq-ref['iq']))
        print('speedup',np.median(ref['ms'])/np.median(times[20:]),'max IQ error',err)
        if err>=1e-4:
            raise SystemExit(1)


if __name__=='__main__':
    measure()
