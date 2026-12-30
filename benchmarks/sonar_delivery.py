"""Wall time per moving vehicle step, including RGB + LF sonar shared memory reads."""
import json
from pathlib import Path
import sys
import time
import numpy as np

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'python'))
from marissim import MarisEnv


def measure():
    sensors = [
        dict(type='UnderwaterCamera',id='rgb',offset_m=[.24,.06,.04],width=512,height=512,fov_deg=90.),
        dict(type='OptiXFLSSonar',id='fls',offset_m=[.25,0.,-.02],mode='LF',
             backend='ELEMENT_HQ',num_elements=64,range_bins=512,azimuth_bins=512,range_max_m=15.,gain_db=3.)
    ]
    times, ids, samples = [], [], []
    with MarisEnv(startup_timeout_s=120) as env:
        env.spawn_vehicle(sensors=sensors)
        for i in range(220):
            start=time.perf_counter()
            env.set_pose('rov0',[-4.2+.002*i,0.,-2.5,0.,0.,.05*i])
            state=env.step(copy_shm=True)
            dt=time.perf_counter()-start
            if i<20:
                continue
            data=state['agents']['rov0']
            rgb,fls=data['rgb'],data['fls']
            if rgb.shape!=(512,512,3) or fls.shape[-2:]!=(512,512) or not np.isfinite(fls).all():
                raise RuntimeError('Invalid sensor output')
            ids.append(state['seq_id'])
            times.append(dt)
            samples.append([float(rgb.mean()),float(fls.mean())])
    valid=bool(np.all(np.diff(ids)>0) and np.all(np.ptp(samples,axis=0)>0))
    hz=1/np.percentile(times,95)
    return dict(sensor_config=sensors,frames=len(times),valid=valid,mean_hz=1/np.mean(times),
                p95_latency_hz=hz,passed=bool(valid and hz>40.5),seconds=times,means=samples)


if __name__=='__main__':
    result=measure()
    Path(sys.argv[1]).write_text(json.dumps(result,indent=2))
    print({k:v for k,v in result.items() if k not in ('seconds','means')})
    sys.exit(int(not result['passed']))
