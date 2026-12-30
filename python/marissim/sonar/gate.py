"""Check the numerical V13.3 UE gate from paired Play 2 and Play 5 CSVs.

Run python python/marissim/sonar/gate.py <run>/dual. A is the control, B the candidate.
Optional rawpeak and viewpeak are reported as medians in mm.
Matched uses the frozen semantic footprint. UE uses the live control footprint.
Both use the same 4x4-block threshold of 30 in the displayed images. This checks
the frame tables, not their provenance, the rendered data or visual acceptance.
"""

import argparse
import csv
import json
import math
from pathlib import Path

import numpy as np


DISTANCE_EPS_MM = 1e-8
# Freeze the raw recording IDs and weak counts independently of the capture.
IDS = {"play2": range(716), "play5": range(4, 2102)}
WEAK = {"fit": 106, "test": 19, "transfer": 286}
MASKS = ("matched", "ue")
CHANNELS = ("raw", "view")
COUNTS = ("cells", "fp", "fn", "count", "largest", "real", "err")
RATIOS = ("iou", "extra", "recall")
INTEGER = {p + f for p in MASKS for f in COUNTS} | {
    p + f for p in CHANNELS for f in ("far", "far_n")
}
FLOAT = {"gain_error"} | {p + f for p in CHANNELS for f in (*RATIOS, "dist")}
FIELDS = INTEGER | FLOAT | {"tag", "id", "mode", "group", "weak"}
PEAKS = {"rawpeak", "viewpeak"}
SHARED = ("weak", "rawfar_n", "viewfar_n", "matchedcells", "matchedreal", "uecells", "uereal")


def group_for(tag, frame):
    if tag == "play5":
        return "transfer"
    return "test" if frame // 35 % 4 == 3 else "fit"


def parse_row(tag, row):
    if None in row or not all(row.values()):
        raise ValueError("missing or excess fields")
    frame = int(row["id"])
    if row["tag"] != tag or frame not in IDS[tag] or row["mode"] not in ("A", "B"):
        raise ValueError("invalid sequence, raw frame ID or mode")
    if row["group"] != group_for(tag, frame) or row["weak"] not in ("0", "1"):
        raise ValueError("invalid split or weak flag")
    for key in INTEGER:
        row[key] = int(row[key])
        if row[key] < 0:
            raise ValueError(f"negative {key}")
    for key in FLOAT | (row.keys() & PEAKS):
        row[key] = float(row[key])
        if not math.isfinite(row[key]) or row[key] < 0:
            raise ValueError(f"invalid {key}")
    for p in MASKS:
        cells, fp, fn, count, largest, real, err = (row[p + f] for f in COUNTS)
        if not fp + fn <= cells <= 88 * 64 or largest > cells - fn or real > cells - fp:
            raise ValueError(f"inconsistent {p} footprint")
        if count != abs(fp - fn) or err != abs(largest - real):
            raise ValueError(f"inconsistent {p} errors")
    for p in CHANNELS:
        if any(row[p + key] > 1 for key in RATIOS) or row[p + "iou"] > row[p + "recall"]:
            raise ValueError(f"invalid {p} ratios")
        if not row[p + "far"] <= row[p + "far_n"] <= (352 - 210) * 256:
            raise ValueError(f"invalid {p} far counts")
    if row["rawfar_n"] != row["viewfar_n"]:
        raise ValueError("raw/view target counts disagree")
    return frame, row["mode"]


def load_pairs(path, tag):
    pairs = {}
    with path.open(newline="", encoding="utf-8") as stream:
        reader = csv.DictReader(stream, strict=True)
        header = reader.fieldnames or []
        if len(header) != len(set(header)) or set(header) not in (FIELDS, FIELDS | PEAKS):
            raise ValueError(f"{path}: incorrect or duplicate CSV columns")
        for row in reader:
            try:
                key = parse_row(tag, row)
                if key in pairs:
                    raise ValueError(f"duplicate {key}")
            except ValueError as exc:
                raise ValueError(f"{path}:{reader.line_num}: {exc}") from exc
            pairs[key] = row
    for frame in IDS[tag]:
        for mode in ("A", "B"):
            if (frame, mode) not in pairs:
                raise ValueError(f"{path}: missing {frame} {mode}")
        a, b = pairs[frame, "A"], pairs[frame, "B"]
        for field in SHARED:
            if a[field] != b[field]:
                raise ValueError(f"{path}: {frame} mismatched {field}")
    return pairs


def summarize(rows, group):
    def column(field):
        return np.asarray([r[field] for r in rows])

    weak = column("weak") == "1"
    if weak.sum() != WEAK[group]:
        raise ValueError(f"{group}: expected {WEAK[group]} weak frames")
    result = {"n": len(rows), "gain": column("gain_error").mean()}
    for p in MASKS:
        cells = column(p + "cells").sum()
        if not cells:
            raise ValueError(f"{group}: empty {p} mask")
        result[p] = {f: column(p + f).sum() / cells for f in COUNTS[1:]}
    for p in CHANNELS:
        denominator = column(p + "far_n").sum()
        if not denominator:
            raise ValueError(f"{group}: no far targets")
        result[p] = {
            "iou": column(p + "iou").mean(),
            "mm": np.median(column(p + "dist")),
            "far": column(p + "far").sum() / denominator,
            "weak": column(p + "recall")[weak].mean(),
            "extra": column(p + "extra").mean(),
        }
        if p + "peak" in rows[0]:
            result[p]["peak_mm"] = np.median(column(p + "peak"))
    return result


def failures(group, control, candidate):
    failed = []
    for mask in MASKS:
        for name in ("fp", "fn", "count"):
            if candidate[mask][name] >= control[mask][name]:
                failed.append(f"{group}.{mask}.{name}")
    for channel in CHANNELS:
        a, b = control[channel], candidate[channel]
        if b["iou"] <= a["iou"]:
            failed.append(f"{group}.{channel}.iou")
        if b["mm"] >= a["mm"] - DISTANCE_EPS_MM:
            failed.append(f"{group}.{channel}.mm")
        for name in ("far", "weak"):
            if b[name] < a[name]:
                failed.append(f"{group}.{channel}.{name}")
    return failed


def evaluate(dual):
    scores, failed = {}, []
    has_peaks = None
    for tag, ids in IDS.items():
        pairs = load_pairs(Path(dual) / tag / "frames.csv", tag)
        current = "rawpeak" in pairs[ids.start, "A"]
        if has_peaks is not None and current != has_peaks:
            raise ValueError("inconsistent peak columns across sequences")
        has_peaks = current
        for group in (("fit", "test") if tag == "play2" else ("transfer",)):
            frames = [i for i in ids if group_for(tag, i) == group]
            for mode in ("A", "B"):
                scores[group + mode] = summarize([pairs[i, mode] for i in frames], group)
            if group != "fit":
                failed.extend(failures(group, scores[group + "A"], scores[group + "B"]))
    return {"status": "FAIL" if failed else "PASS", "failed": failed, "scores": scores}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dual", type=Path)
    args = parser.parse_args(argv)
    try:
        report = evaluate(args.dual)
        print(json.dumps(report, indent=2, allow_nan=False))
        return int(report["status"] == "FAIL")
    except (OSError, ValueError, csv.Error) as exc:
        print(json.dumps({"status": "INCONCLUSIVE", "error": str(exc)}))
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
