#!/usr/bin/env python3
r"""Tier 6 only. Mount only blind_pack/ read-only for each isolated reviewer.
Changing the working directory alone cannot hide siblings from the same user.

    python -B scripts/pack_visual_blind.py --baseline RUN_A --candidate RUN_B \
        --out-dir NEW_DIR --mode formal --seed 42
    python -B scripts/pack_visual_blind.py --reveal NEW_DIR --reviewers R1.json R2.json

Both runs use receivers/r123/dual/<tag>/view.npy in frozen raw-ID prefix order.
Provide the matching frames.csv there or dual/<tag>/pose.npz in the run.
Pre-register the sampling seed and run lengths. Slot/order randomization has a
separate private seed so knowing the diagnostic set cannot reveal the answers.
Each row of panels is a full frame followed by its central 2x crop, in time order.
Controls and shared blockers match frame, dimension, polar location, severity
and observation (ignoring spacing and common punctuation). Different wording
requires human review.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import random
import re
import secrets
import sys
import tempfile

import numpy as np
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
if __name__ == "__main__":
    sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from marissim.eval import referee as ref

PROMPT = ROOT / "configs/sim2real/visual_blind_prompt.md"
SPLITS = {"dev": {"play2": "fit"}, "formal": {"play2": "test", "play5": "transfer"}}
DIMENSIONS = {f"V{i}" for i in range(1, 9)}
ROLES = ("baseline", "candidate")
VERDICTS = ("PASS", "FAIL", "INCONCLUSIVE")


def require(condition, message):
    if not condition:
        raise ValueError(message)


def checked(path):
    path = ref.checked_path(path)
    for tag in re.findall(r"(?<![a-z])play[ _-]*0*(\d+)", str(path), re.I):
        require(tag in ("2", "5"), f"Unknown Play path: {path}")
    return path


def digest(path):
    return hashlib.sha256(checked(path).read_bytes()).hexdigest()


def read_json(path):
    def unique(pairs):
        require(len(dict(pairs)) == len(pairs), "Duplicate JSON key")
        return dict(pairs)

    return json.loads(checked(path).read_text(encoding="utf-8"), object_pairs_hook=unique)


def write_json(path, data):
    with path.open("x", encoding="utf-8") as stream:
        json.dump(data, stream, ensure_ascii=False, indent=2, allow_nan=False)
        stream.write("\n")


def load_views(run, mode):
    # load_replay opens both datasets and reads guardrail results, even for dev.
    run = checked(run)
    receiver = run / "receivers/r123/dual"
    for folder in (receiver, run / "dual"):
        if checked(folder).is_dir():
            for child in folder.iterdir():
                if child.name.lower().startswith("play"):
                    require(child.name in ref.TAGS, f"Unexpected replay tag: {child.name}")
    summary = {}
    for name in ("summary.json", "run.json"):
        path = checked(run / name)
        if path.exists():
            data = read_json(path)
            require(not ref.PLAY8.search(json.dumps(data)), "Play 8 metadata is locked")
            if name == "summary.json":
                summary = data
    require("receivers" not in summary or "r123" in summary["receivers"], "Missing r123")
    if "alignment" in summary:
        require(set(SPLITS[mode]) <= set(summary["alignment"]) <= set(ref.TAGS),
                "Unexpected alignment datasets")

    views = {}
    for tag in SPLITS[mode]:
        path = checked(receiver / tag / "view.npy")
        require(path.is_file() and path.stat().st_nlink == 1, f"Invalid replay file: {path}")
        x = np.load(path, mmap_mode="r", allow_pickle=False)
        require(isinstance(x, np.memmap) and x.dtype == np.uint8 and x.shape[1:] == ref.SHAPE
                and 0 < len(x) <= len(ref.IDS[tag]), f"Expected native uint8 prefix: {path}")
        if "alignment" in summary:
            row = summary["alignment"][tag]
            require(row["frames"] == len(x) and row.get("full", len(x) == len(ref.IDS[tag]))
                    == (len(x) == len(ref.IDS[tag])), "Replay alignment mismatch")
        pose = checked(run / "dual" / tag / "pose.npz")
        table = checked(path.with_name("frames.csv"))
        require(pose.is_file() or table.is_file(), f"Missing frame IDs: {path}")
        ref._check_ids(run, tag, ref.IDS[tag][:len(x)])
        views[tag] = x
    return views


def check_frames(mode, tag, ids):
    split = SPLITS[mode].get(tag)
    require(split and len(ids) in (1, 5), "Unexpected dataset or sequence length")
    for offset, raw_id in enumerate(ids):
        require(ref.frame_group(tag, raw_id) == split and raw_id == ids[0] + offset,
                f"Forbidden or discontinuous frame for {mode}: {tag} {raw_id}")
    return split


def sample_cases(mode, lengths, case_count, seed):
    require(mode in SPLITS and type(case_count) is int and case_count > 0, "Invalid mode/count")
    require(mode != "formal" or case_count == 12, "Formal review requires 12 cases")
    rng = random.Random(seed)
    cases, spare = [], []
    for tag, split in SPLITS[mode].items():
        ids = ref.IDS[tag]
        require(0 < lengths[tag] <= len(ids), "Invalid common prefix")
        pool = [i for i in ids[:lengths[tag]] if ref.frame_group(tag, i) == split]
        sequences = []
        if mode == "formal":
            # Partition each contiguous run into disjoint five-frame blocks.
            blocks = []
            for i in pool:
                if not blocks or len(blocks[-1]) == 5 or i != blocks[-1][-1] + 1:
                    blocks.append([])
                blocks[-1].append(i)
            sequences = rng.sample([block for block in blocks if len(block) == 5], 2)
        used = {i for block in sequences for i in block}
        singles = rng.sample([i for i in pool if i not in used],
                             case_count // len(SPLITS[mode]) - len(sequences))
        for frames in sequences + [[i] for i in singles]:
            check_frames(mode, tag, frames)
            cases.append((tag, frames))
            used.update(frames)
        spare.extend((tag, [i]) for i in pool if i not in used)
    # Prefer a separate reference so the identical control doesn't form a triplet.
    return cases, rng.choice(spare or cases)


def make_mapping(mode, cases, identical, blind_seed, distinct):
    rng = random.Random(blind_seed)
    rows = []

    def add(case, slots, control=None):
        tag, ids = case
        rows.append(dict(tag=tag, raw_id=ids[0], raw_ids=ids, split=check_frames(mode, tag, ids),
                         slot_A=slots[0], slot_B=slots[1], control_type=control))

    for case in cases:
        add(case, rng.sample(ROLES, 2))
    require(distinct, "No distinguishable A/B pair for the swap check")
    index = rng.choice(distinct)
    original = rows[index]
    add(cases[index], [original["slot_B"], original["slot_A"]], "swapped")
    swapped = rows[-1]
    add(identical, [rng.choice(ROLES)] * 2, "identical")
    rng.shuffle(rows)
    mapping = {f"C{i:02d}": row for i, row in enumerate(rows, 1)}
    swapped["source_case"] = next(k for k, row in mapping.items() if row is original)
    return mapping


def read_case(views, mode, tag, ids):
    check_frames(mode, tag, ids)  # validate the entire window before any pixel access
    frames = []
    for i in ids:
        real = ref._truth(tag, i)
        require(real.shape == ref.SHAPE and real.dtype == np.uint8, "Invalid truth image")
        row = {"R": real}
        for role in ROLES:
            x = views[role][tag][ref.IDS[tag].index(i)]
            require(not np.array_equal(x, real), f"Copied truth: {role} {tag} {i}")
            row[role] = x
        frames.append(row)
    return frames


def panel(frames, row):
    canvas = Image.new("L", (3 * 264, 24 + len(frames) * 540), 32)
    draw = ImageDraw.Draw(canvas)
    for col, key in enumerate(("R", row["slot_A"], row["slot_B"])):
        x = 4 + col * 264
        draw.text((x + 128, 12), "RAB"[col], fill=255, anchor="mm")
        for offset, frame in enumerate(frames):
            y = 24 + offset * 540
            full = Image.fromarray(frame[key][::-1])
            crop = full.crop((64, 132, 192, 220))
            canvas.paste(full, (x, y))
            canvas.paste(crop.resize((256, 176), Image.Resampling.NEAREST), (x, y + 356))
    return canvas


def pack(baseline, candidate, out_dir, mode, seed=42, case_count=12):
    out = checked(out_dir)
    require(not out.exists() or (out.is_dir() and not any(out.iterdir())),
            "Use a new or empty output directory")
    prompt = checked(PROMPT)
    require(prompt.is_file() and prompt.stat().st_size > 0,
            f"Supply the local review prompt before packing: {prompt}")
    runs = dict(baseline=checked(baseline), candidate=checked(candidate))
    views = {role: load_views(path, mode) for role, path in runs.items()}
    lengths = {tag: min(len(v[tag]) for v in views.values()) for tag in SPLITS[mode]}
    cases, identical = sample_cases(mode, lengths, case_count, seed)
    images = {}
    for tag, ids in cases + [identical]:
        images[tag, ids[0]] = read_case(views, mode, tag, ids)
    distinct = [j for j, (tag, ids) in enumerate(cases)
                if any(not np.array_equal(f["baseline"], f["candidate"])
                       for f in images[tag, ids[0]])]
    blind_seed = secrets.randbits(128)
    mapping = make_mapping(mode, cases, identical, blind_seed, distinct)
    out.mkdir(parents=True, exist_ok=True)
    private = out / "private"
    private.mkdir(mode=0o700)
    public = out / "blind_pack"
    public.mkdir()
    (public / "prompt.md").write_bytes(prompt.read_bytes())
    for name, row in mapping.items():
        panel(images[row["tag"], row["raw_id"]], row).save(public / f"{name}.png")
    write_json(private / "mapping.json", mapping)
    write_json(private / "hashes.json", {p.name: digest(p) for p in sorted(public.iterdir())})
    write_json(private / "sampling.json", dict(
        mode=mode, seed=seed, case_count=case_count, lengths=lengths,
        runs={k: str(v) for k, v in runs.items()}, blind_seed=blind_seed, distinct=distinct,
        hashes_sha256=digest(private / "hashes.json")))
    return public


def verify_pack(out):
    private, public = checked(out / "private"), checked(out / "blind_pack")
    sample = read_json(private / "sampling.json")
    mode = sample["mode"]
    cases, identical = sample_cases(mode, sample["lengths"], sample["case_count"], sample["seed"])
    mapping = read_json(private / "mapping.json")
    require(mapping == make_mapping(mode, cases, identical, sample["blind_seed"], sample["distinct"]),
            "Mapping does not match registered sample")
    hashes = read_json(private / "hashes.json")
    require(digest(private / "hashes.json") == sample["hashes_sha256"], "Hash manifest changed")
    names = {"prompt.md", *(f"{name}.png" for name in mapping)}
    require(set(hashes) == {p.name for p in public.iterdir()} == names, "Unexpected package contents")
    for name in names:
        path = checked(public / name)
        require(path.is_file() and path.stat().st_nlink == 1 and digest(path) == hashes[name],
                f"Hash check failed: {name}")
    require(hashes["prompt.md"] == digest(PROMPT), "Prompt changed")
    return mode, mapping


def validate_receipt(data, mapping):
    require(data["overall_verdict"] in VERDICTS and data["overall_verdict"] != "INCONCLUSIVE"
            and data["missing_or_unusable"] == [] and data["reviewed_count"] == len(mapping),
            "Incomplete review")
    require(isinstance(data["summary"], str) and data["summary"].strip(), "Missing review summary")
    cases = {c["case_id"]: c for c in data["cases"]}
    require(len(cases) == len(data["cases"]) and cases.keys() == mapping.keys(),
            "Duplicate, missing or unknown case")
    for name, case in cases.items():
        require(case["preference"] in ("A", "B", "TIE", "UNABLE"), f"Invalid preference: {name}")
        require(case["preference"] != "UNABLE" or mapping[name]["control_type"] == "identical",
                f"Unable to compare: {name}")
        for slot in "AB":
            scores = case["scores_" + slot]
            require(scores.keys() == DIMENSIONS and all(
                s == "N/A" or (type(s) is int and 0 <= s <= 3) for s in scores.values()),
                f"Invalid scores: {name}")
            require(scores["V8"] != "N/A", f"Missing overall realism rating: {name}")
            require((scores["V7"] == "N/A") == (len(mapping[name]["raw_ids"]) == 1),
                    f"Invalid temporal score: {name}")

    defects = data["defects"]
    require(isinstance(defects, list), "Missing defects array")
    documented = set()
    for d in defects:
        name, slot, dim = d["case_id"], d["slot"], d["dimension"]
        require(name in cases and slot in ("A", "B") and dim in DIMENSIONS,
                "Unknown defect case, slot or dimension")
        require(type(d["frame_offset"]) is int and 0 <= d["frame_offset"] < len(mapping[name]["raw_ids"]),
                f"Invalid frame offset: {name}")
        score = cases[name]["scores_" + slot][dim]
        require(type(d["severity"]) is int and score != "N/A" and 0 <= d["severity"] <= score,
                f"Defect inconsistent with scores: {name}")
        for axis, size in zip(("range_rows", "beam_columns"), ref.SHAPE):
            bounds = d["region"][axis]
            require(isinstance(bounds, list) and len(bounds) == 2 and all(type(i) is int for i in bounds)
                    and 0 <= bounds[0] <= bounds[1] < size, f"Invalid polar region: {name}")
        require(all(isinstance(d[k], str) and d[k].strip()
                    for k in ("reference", "observation", "verification")), f"Missing evidence: {name}")
        if d["severity"] == 3:
            documented.add((name, slot, dim))
    for name, case in cases.items():
        for slot in "AB":
            for dim, score in case["scores_" + slot].items():
                require(score != 3 or (name, slot, dim) in documented,
                        f"Undocumented blocking score: {name}")
    require(data["overall_verdict"] != "FAIL" or documented, "Unexplained FAIL")
    return cases, defects


def same_defect(a, b):
    """Conservative match. Even at the same location defects may be opposites."""
    if any(a[k] != b[k] for k in ("dimension", "frame_offset", "severity")):
        return False
    # The center of each approximate polar box must lie within the other.
    for axis in ("range_rows", "beam_columns"):
        x, y = a["region"][axis], b["region"][axis]
        if not (x[0] <= sum(y) / 2 <= x[1] and y[0] <= sum(x) / 2 <= y[1]):
            return False
    def observation(d):
        return re.sub(r"[\s，。！？、,!?]+", "", d["observation"]).casefold().rstrip(".")

    return bool(observation(a)) and observation(a) == observation(b)


def check_controls(mapping, cases, defects):
    def compare(left, right, control):
        # Compare absolute scores and localized defects for the SAME image.
        # Minor differences (0 vs 1) do not by themselves imply a material bias.
        def evidence(pair):
            name, slot = pair
            scores = cases[name]["scores_" + slot]
            issues = [d for d in defects if (d["case_id"], d["slot"]) == pair
                      and d["severity"] >= (2 if control == "identical" else 1)]
            return scores, issues

        a, da = evidence(left)
        b, db = evidence(right)
        for dim in DIMENSIONS:
            if a[dim] in (2, 3) or b[dim] in (2, 3):
                require(a[dim] == b[dim], f"{control}: inconsistent {dim} scores")
        for first, second in ((da, db), (db, da)):
            for d in first:
                require(any(same_defect(d, e) for e in second),
                        f"{control}: inconsistent defects")

    for name, row in mapping.items():
        preference = cases[name]["preference"]
        if row["control_type"] == "identical":
            require(preference in ("TIE", "UNABLE"), "identical: spurious preference")
            compare((name, "A"), (name, "B"), "identical")
        if row["control_type"] == "swapped":
            source = row["source_case"]
            reverse = {"A": "B", "B": "A", "TIE": "TIE", "UNABLE": "UNABLE"}
            require(preference == reverse[cases[source]["preference"]], "swapped: position bias")
            for slot, other in (("A", "B"), ("B", "A")):
                compare((name, slot), (source, other), "swapped")


def review(data, mapping):
    cases, defects = validate_receipt(data, mapping)
    check_controls(mapping, cases, defects)
    findings, preferences = [], {}
    for name, row in mapping.items():
        if row["control_type"]:
            continue
        pref = cases[name]["preference"]
        preferences[name] = row.get("slot_" + pref, pref)
    for d in defects:
        row = mapping[d["case_id"]]
        if not row["control_type"]:
            findings.append(dict(d, role=row["slot_" + d["slot"]], tag=row["tag"],
                                 split=row["split"], raw_id=row["raw_ids"][d["frame_offset"]]))
    blockers = [d for d in findings if d["role"] == "candidate" and d["severity"] == 3]
    return dict(verdict="FAIL" if blockers else "PASS", preferences=preferences,
                findings=findings, blockers=blockers)


def decide(mode, reports):
    expected = 2 if mode == "formal" else 1
    if len(reports) != expected or any(r["verdict"] == "INCONCLUSIVE" for r in reports):
        return "INCONCLUSIVE", f"Need {expected} complete independent review(s) with valid controls"
    if all(not r["blockers"] for r in reports):
        return "PASS", "No candidate blocker"
    if mode == "dev":
        return "FAIL", "Development reviewer reported a candidate blocker"
    for a in reports[0]["blockers"]:
        for b in reports[1]["blockers"]:
            if a["case_id"] == b["case_id"] and same_defect(a, b):
                return "FAIL", "Shared candidate blocker in " + a["case_id"] + " " + a["dimension"]
    return "INCONCLUSIVE", "Disagreement on candidate blockers requires focused review"


INVALID = (ValueError, KeyError, TypeError, IndexError, AttributeError, OSError)


def reveal(out_dir, reviewers):
    out = checked(out_dir)
    require(checked(out / "private").is_dir() and checked(out / "blind_pack").is_dir(),
            "Reveal requires the package root")
    paths = [checked(path) for path in reviewers]
    reports = []
    result = dict(verdict="INCONCLUSIVE", reviewers=reports)
    try:
        mode, mapping = verify_pack(out)
        result.update(mode=mode, mapping=mapping)
        seen = set()
        for path in paths:
            try:
                require(path.is_file(), "Not a reviewer file")
                data = read_json(path)
                key = hashlib.sha256(json.dumps(data, sort_keys=True).encode()).hexdigest()
                require(key not in seen, "Duplicate reviewer receipt")
                seen.add(key)
                report = review(data, mapping)
            except INVALID as exc:
                report = dict(verdict="INCONCLUSIVE", reason=str(exc))
            reports.append(dict(report, receipt=str(path)))
        result["verdict"], result["reason"] = decide(mode, reports)
    except INVALID as exc:
        result["reason"] = f"Invalid package: {exc}"
    target = checked(out / "revealed.json")
    require(target not in paths and (not target.exists() or target.is_file()), "Unsafe reveal target")
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        path = Path(tmp) / target.name
        write_json(path, result)
        path.replace(target)
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--candidate", type=Path)
    parser.add_argument("--out-dir", type=Path)
    parser.add_argument("--mode", choices=SPLITS)
    parser.add_argument("--seed", type=int, help="registered sampling seed (default 42)")
    parser.add_argument("--case-count", type=int, help="ordinary cases (default 12, formal fixed at 12)")
    parser.add_argument("--reveal", type=Path, metavar="OUT_DIR")
    parser.add_argument("--reviewers", type=Path, nargs="+", metavar="RECEIPT")
    args = parser.parse_args(argv)
    inputs = (args.baseline, args.candidate, args.out_dir, args.mode)
    try:
        if args.reveal:
            if not args.reviewers or any(v is not None for v in (*inputs, args.seed, args.case_count)):
                parser.error("Use --reveal OUT_DIR --reviewers R1.json [R2.json] alone")
            result = reveal(args.reveal, args.reviewers)
            print(result["verdict"], result["reason"])
        else:
            if not all(inputs) or args.reviewers:
                parser.error("Packing requires --baseline --candidate --out-dir --mode")
            print(pack(*inputs, 42 if args.seed is None else args.seed,
                       12 if args.case_count is None else args.case_count))
    except INVALID as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
