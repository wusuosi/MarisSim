#!/usr/bin/env python3
"""Verify the Formal sonar package locally or reproduce its locked split(s) on CUDA."""
import argparse
import json
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from scripts.manage_outputs import directory, run_path
from marissim.sonar.paths import CORE

sys.path.insert(0, str(CORE / "bindings/python"))
os.environ["ACOUSTIC_CORE_LIB"] = str(CORE / "build/libacoustic_core.so")
os.environ["ACOUSTIC_PTX_PATH"] = str(CORE / "build/optix_acoustic_trace.ptx")
from sim2real.tu160_sim2real.release import frozen
from sim2real.tu160_sim2real.release import release
from sim2real.tu160_sim2real.tracks.domain import sha


def main():
    p = argparse.ArgumentParser(description=__doc__)
    action = p.add_mutually_exclusive_group(required=True)
    action.add_argument("--verify", action="store_true", help="Check every file, packet and frame in the formal package")
    action.add_argument("--check-inputs", action="store_true", help="Check pinned inputs only, without a GPU or a capture")
    action.add_argument("--run", metavar="NEW_ID", help="Replay into a new outputs/runs directory and compare native bytes")
    p.add_argument("--split", choices=frozen.SPLITS, help="For --run only. The default is all three splits.")
    args = p.parse_args()
    if args.split and args.run is None:
        p.error("--split requires --run")
    data = release.descriptor()
    splits = (args.split,) if args.split else frozen.SPLITS
    inputs = {s: release.verify_inputs(s, data["splits"][s]) for s in splits}
    print(f"Granular inputs verified for {', '.join(splits)}", flush=True)
    if args.check_inputs:
        return
    if args.verify:
        package = directory(ROOT / "outputs/baselines/sonar")
        if package.parent != ROOT / "outputs/baselines":
            raise ValueError("Invalid release directory")
        count = release.verify_inventory(package, data["inventory_sha256"])
        print(f"Verified {count} package files", flush=True)
    else:
        package = run_path(args.run)
        package.mkdir(parents=True, exist_ok=False)

    for split in splits:
        expected = data["splits"][split]
        dest = package / split
        if args.verify:
            control = json.loads((dest / "control.json").read_text())
            if control["capture_sha256"] != sha(dest / "capture.json"):
                raise ValueError(f"{split}: changed receiver control record")
        else:
            capture = frozen.capture(dest, split)
            checked = frozen.check_pair(dest, split)
            control = dict(**capture, controlled_raw_ids=checked, controls=["restore", "noise_off", "forced_gain"],
                           capture_sha256=sha(dest / "capture.json"))
        release.verify_control(control, expected)
        release.verify_capture(dest, split, inputs[split], expected)
        if not args.verify:
            (dest / "control.json").write_text(json.dumps(control, indent=2) + "\n")
        print(f"{split}: {expected['frames']} native pings and {len(expected['reset_ids'])} clips verified", flush=True)
    print(f"Granular replay verified at {package}")


if __name__ == "__main__":
    main()
