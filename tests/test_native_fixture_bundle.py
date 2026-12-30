"""CPU checks that the UE input bundle preserves the native Python ABI values."""
import ctypes
import json
from pathlib import Path
import sys
import tempfile
import unittest

import numpy as np

ROOT=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(ROOT),str(ROOT/'python')]
from marissim.sonar.paths import CORE
sys.path.insert(0,str(CORE/'bindings/python'))
from acoustic_sim import wrapper as ac
from sim2real.tu160_sim2real.release import native_bundle as bundle


class BundleTests(unittest.TestCase):
    def test_material_union_matches_actual_binding(self):
        rows=[]
        class Calls:
            def acoustic_register_materials(self, handle, array, n):
                rows.extend(bundle.scalars(array[i]) for i in range(n));return 0
        scene=ac.AcousticScene.__new__(ac.AcousticScene)
        scene._handle=ctypes.c_void_p();scene._lib=Calls()
        mats=[ac.AcousticMaterial(1,2e6,.6,.4,.001,transmission_loss=.25),
              ac.AcousticMaterial(2,3e6,.5,.5,.002,beta=.038,lambert_power=2.2,lambert_mu_db=-1,
                                  structure=ac.AcousticStructure(2,500,1,2,.002,1))]
        scene.register_materials(mats)
        recorder=bundle.SceneRecorder();recorder.register_materials(mats)
        self.assertEqual(rows,list(recorder.materials.values()))
        self.assertEqual(rows[1]['flags'] & 2,2)

    def test_typed_arrays_and_manifest_tamper(self):
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)
            desc=bundle.array_file(p,'vertices.bin',[[1,2,3],[4,5,6]],'<f4')
            value={'schema':'maris_native_fixture_v1','meshes':[{'vertices':desc}]}
            import hashlib
            value['bundle_id']=hashlib.sha256(json.dumps(value,sort_keys=True,separators=(',',':'),allow_nan=False).encode()).hexdigest()
            file=p/'manifest.json';file.write_text(json.dumps(value))
            self.assertEqual(bundle.verify(file),value)
            with (p/'vertices.bin').open('ab') as f:f.write(b'\x00')
            with self.assertRaises(ValueError):bundle.verify(file)

    def test_legacy_and_extended_bundle(self):
        with tempfile.TemporaryDirectory() as tmp:
            for domain,n in [('legacy',9),('extended',24)]:
                file=bundle.export(Path(tmp)/domain,split='fit',domain=domain,frames=[1])
                data=bundle.verify(file)
                self.assertEqual(len(data['packets']),n)
                self.assertEqual([x['raw_id'] for x in data['timeline']],[0,1])
                self.assertEqual([x['reset'] for x in data['timeline']],[True,False])
                self.assertEqual(data['advanced']['acquisition']['volume_samples_per_packet'],871137)
                self.assertAlmostEqual(data['advanced']['acquisition']['delay_step_s'],1/19e6/16)
                self.assertEqual(len({x['packet_key'] for x in data['packets']}),n)
                self.assertNotIn('receiver',data['config'])
                for m in data['materials']:self.assertIsInstance(m['structure'],dict)
                self.assertGreater(len(data['meshes']),5)
                self.assertEqual(len(data['meshes']),len(data['instances']))


if __name__=='__main__':unittest.main()
