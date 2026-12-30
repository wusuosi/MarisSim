#!/usr/bin/env python3
"""Export a locked native 16x fixture bundle for actual UE rendering."""
import argparse
from pathlib import Path
import sys

ROOT=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(ROOT),str(ROOT/'python')]
from marissim.sonar.paths import CORE
sys.path.insert(0,str(CORE/'bindings/python'))
from sim2real.tu160_sim2real.release.native_bundle import export

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--split',choices=['fit','test','transfer'],default='fit')
    p.add_argument('--domain',choices=['legacy','extended'],default='extended')
    p.add_argument('--profile', choices=['granular'], help='Use the calibrated Tu-160 geometry and parameters')
    p.add_argument('--frames',nargs='+',type=int)
    p.add_argument('--out',required=True,type=Path)
    args=p.parse_args()
    print(export(args.out,split=args.split,domain=args.domain,frames=args.frames,profile=args.profile))
