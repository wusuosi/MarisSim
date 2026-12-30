"""Build offline UE comparison sheets. Share only sheets/blind/ with the reviewer.

.venv/bin/python scripts/lookdev_sheet.py outputs/runs/<run> [--before-only]
Inputs: {before,after}/<level>/C01.png ... C08.png, plus C03_BaseColor.png etc.
Metrics describe displayed PNGs, not scene HDR, physical luminance or material albedo.
"""

import argparse
import hashlib
import io
import itertools
import json
import re
import secrets
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageOps

LEVELS = (
    "L_Tu160Sim2RealPool",
    "L_Play2RigidReplay",
    "L_Play2OpticalFixture",
    "L_Play5OpticalFixture",
)
CAMERAS = tuple(f"C{i:02}" for i in range(1, 9))
STAGES = ("before", "after")
FONT = Path("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc")
SRGB = np.arange(256, dtype=np.float32) / 255
LINEAR = np.where(SRGB <= 0.04045, SRGB / 12.92, ((SRGB + 0.055) / 1.055) ** 2.4)


def decode(path, warnings):
    data = path.read_bytes()
    end = data.find(bytes.fromhex("0000000049454e44ae426082"))
    if end < 0:
        raise ValueError("Incomplete PNG or invalid IEND")
    if end + 12 != len(data):
        warnings.append(f"{path}: PNG has trailing data")
    with Image.open(io.BytesIO(data), formats=["PNG"]) as src:
        src.verify()
    with Image.open(io.BytesIO(data)) as src:
        if min(src.size) < 3:
            raise ValueError(f"Insufficient dimensions: {src.size}")
        rgb = src.convert("RGB")
    return rgb, hashlib.sha256(data).hexdigest()


def stats(rgb):
    """Relative linear luminance, assuming standard sRGB-encoded 8-bit screenshots."""
    y = sum(w * LINEAR[rgb[..., i]] for i, w in enumerate((0.2126, 0.7152, 0.0722)))
    lo, mid, hi = np.percentile(y, [1, 50, 99])
    return {
        "mean_y": float(y.mean(dtype=np.float64)),
        "p01_y": float(lo),
        "p50_y": float(mid),
        "p99_y": float(hi),
        "black_pct": 100 * float(np.all(rgb == 0, axis=2).mean()),
        "white_pct": 100 * float(np.all(rgb == 255, axis=2).mean()),
        "any_255_pct": 100 * float(np.any(rgb == 255, axis=2).mean()),
    }


def measure(image, sha):
    rgb = np.asarray(image)
    bands = np.array_split(rgb, 3)
    return {
        "size": list(image.size),
        "file_sha256": sha,
        "rgb_sha256": hashlib.sha256(rgb).hexdigest(),
        "full": stats(rgb),
        **{
            key: stats(band)
            for key, band in zip(("top", "middle", "bottom"), bands, strict=True)
        },
    }


def mae(a, b):
    return float(np.abs(np.asarray(a, dtype=np.int16) - np.asarray(b)).mean())


def check_views(run, stages):
    """Verify paired editor readbacks independently of scene appearance."""
    from lookdev_capture import BUFFERS, PREFIX
    from lookdev_capture import CAMERAS as poses

    checked = 0
    # The four raw GBuffer targets are emitted at internal shading resolution.
    buffer_size = None
    for level in LEVELS:
        for camera, (pos, aim, fov) in poses.items():
            x, y, z = np.subtract(aim, pos)
            angles = np.degrees([np.arctan2(z, np.hypot(x, y)), np.arctan2(y, x), 0])
            modes = ["Lit"]
            if camera in ("C01", "C04", "C07"):
                modes.append("LightingOnly")
            if camera in ("C02", "C06"):
                modes.append("ReflectionView")
            for stage in stages:
                for mode in modes:
                    stem = camera if mode == "Lit" else camera + "_" + mode
                    base = run / stage / level
                    source = base / (stem + ".json")
                    state = json.loads(source.read_text())
                    flags = state["cvars"]
                    if (
                        state["map"] != PREFIX + level
                        or state["mode"] != mode
                        or not state["game"]
                        or not np.allclose(state["pos"], pos, rtol=0, atol=0.1)
                        or not np.allclose(state["rot"], angles, rtol=0, atol=0.01)
                        or abs(state["fov"] - fov) > 0.01
                        or state["ev"] != [4.5, 4.5, -2.0]
                        or (mode == "LightingOnly")
                        != (flags["ShowFlag.LightingOnlyOverride"] == "1")
                        or (mode == "ReflectionView")
                        != (flags["r.Lumen.Visualize"] == "4")
                        or (stage == "after" and not state["front"])
                    ):
                        raise ValueError(f"Unexpected view settings: {source}")
                    required = [stem]
                    if mode == "Lit" and camera in ("C01", "C03", "C04"):
                        if (
                            flags["r.BufferVisualizationDumpFrames"] != "1"
                            or flags["r.BufferVisualizationOverviewTargets"] != BUFFERS
                        ):
                            raise ValueError(f"Missing GBuffer request: {source}")
                        required.extend(stem + "_" + b for b in BUFFERS.split(","))
                    for name in required:
                        with Image.open(base / (name + ".png")) as im:
                            if name != stem and buffer_size is None:
                                buffer_size = im.size
                            if im.size != ((1440, 810) if name == stem else buffer_size):
                                raise ValueError(f"Unexpected resolution {name}")
                        checked += 1
    return checked


def inspect(run, stages, report):
    """Retain only small thumbnails after scoring each pair."""
    images = report["images"]
    errors, warnings = report["errors"], report["warnings"]
    views_by_camera = {(stage, cam): {} for stage in stages for cam in CAMERAS}
    for level in LEVELS:
        thumbs = {stage: {} for stage in stages}
        extras = {
            p.stem
            for stage in stages
            for p in (run / stage / level).glob("C0?_*.png")
            if re.fullmatch(r"C0[1-8]_.+", p.stem)
        }
        for stem in (*CAMERAS, *sorted(extras)):
            pair = []
            key = f"{level}/{stem}"
            for stage in stages:
                name = f"{stage}/{key}.png"
                path = run / name
                if stem in extras and not path.exists():
                    warnings.append(f"Unpaired diagnostic: {name}")
                    continue
                try:
                    image, sha = decode(path, warnings)
                except (
                    OSError,
                    SyntaxError,
                    ValueError,
                    Image.DecompressionBombError,
                ) as exc:
                    errors.append(f"{name}: {exc}")
                    continue
                images[name] = measure(image, sha)
                pair.append(image)
                if stem in CAMERAS:
                    thumbs[stage][stem] = image.resize((96, 54), Image.Resampling.BOX)
                    views_by_camera[stage, stem][level] = thumbs[stage][stem]
            if len(pair) == 2:
                before, after = pair
                if before.size != after.size:
                    errors.append(f"{key}: size mismatch {before.size} / {after.size}")
                    continue
                delta = mae(before, after)
                report["pair_mae_rgb8"][key] = delta
                if not delta:
                    warnings.append(f"Unchanged pair: {key}")
        for stage, views in thumbs.items():
            distances = {}
            for a, b in itertools.combinations(views, 2):
                diff = mae(views[a], views[b])
                distances[f"{a}/{b}"] = diff
                if diff <= 1:
                    # One display code is a recheck hint, never a pass/fail threshold.
                    same = (
                        images[f"{stage}/{level}/{a}.png"]["rgb_sha256"]
                        == images[f"{stage}/{level}/{b}.png"]["rgb_sha256"]
                    )
                    warnings.append(
                        f"{stage}/{level}: {'identical' if same else 'similar'} views {a}/{b}, thumbnail MAE {diff:.4f}"
                    )
            report["view_mae_96x54_rgb8"][f"{stage}/{level}"] = distances
    # These rooms share fixtures. Small deltas are expected but can also be stale captures.
    for (stage, cam), maps in views_by_camera.items():
        distances = {}
        for a, b in itertools.combinations(maps, 2):
            distances[f"{a}/{b}"] = mae(maps[a], maps[b])
            if (
                images[f"{stage}/{a}/{cam}.png"]["rgb_sha256"]
                == images[f"{stage}/{b}/{cam}.png"]["rgb_sha256"]
            ):
                warnings.append(f"Identical views across levels: {stage}/{cam} {a}/{b}")
        report["level_mae_96x54_rgb8"][f"{stage}/{cam}"] = distances


def compose(run, report, order, level, page, stems, blind):
    """Letterbox without crop, image-dependent gain, registration or colour grading."""
    width, height, gap = 1120, 630, 18
    pitch = height + 66
    canvas = Image.new(
        "RGB", (2 * width + 3 * gap, 105 + pitch * len(stems)), "#101923"
    )
    draw = ImageDraw.Draw(canvas)
    title = ImageFont.truetype(str(FONT), 32, index=2)
    body = ImageFont.truetype(str(FONT), 23, index=2)
    draw.text(
        (gap, 10), f"MARISSIM    /    {level}    /    {page}", "#f5f7fb", font=title
    )
    note = (
        "盲审    每行 A / B 顺序独立，诊断通道沿用相同机位的顺序"
        if blind
        else "同机位对照    Y 为显示图线性相对亮度    黑、白为 RGB 三通道同时到达端点的像素比例"
    )
    draw.text((gap, 61), note, "#98b5c8", font=body)
    for i, stem in enumerate(stems):
        stages = order[f"{level}/{stem[:3]}"] if blind else STAGES
        for col, stage in enumerate(stages):
            name = f"{stage}/{level}/{stem}.png"
            data = (run / name).read_bytes()
            record = report["images"][name]
            if hashlib.sha256(data).hexdigest() != record["file_sha256"]:
                raise ValueError(f"Capture changed during QA: {name}")
            with Image.open(io.BytesIO(data)) as image:
                tile = ImageOps.contain(
                    image.convert("RGB"), (width, height), Image.Resampling.LANCZOS
                )
            x, y = gap + col * (width + gap), 105 + i * pitch
            label = f"{stem}    {'AB'[col]}"
            if not blind:
                m = record["full"]
                label = (
                    f"{stem}    {stage.upper()}    Y {m['mean_y']:.3f}    "
                    f"黑 {m['black_pct']:.2f}%    白 {m['white_pct']:.2f}%"
                )
            draw.text((x, y), label, "#9ad9d2", font=body)
            canvas.paste(
                tile,
                (x + (width - tile.width) // 2, y + 40 + (height - tile.height) // 2),
            )
    folder = run / "sheets" / ("blind" if blind else "engineering")
    folder.mkdir(exist_ok=True)
    canvas.save(folder / f"{level}_{page}.png", compress_level=3)


def build(run, before_only=False):
    if not run.is_dir():
        raise NotADirectoryError(run)
    output = run / "sheets"
    output.mkdir(exist_ok=True)
    if (output / "key.json").exists():
        raise FileExistsError(
            "Completed blind set exists. Use a new run for another comparison."
        )
    report = {
        "images": {},
        "pair_mae_rgb8": {},
        "view_mae_96x54_rgb8": {},
        "level_mae_96x54_rgb8": {},
        "errors": [],
        "warnings": [],
        "units": "8-bit display RGB, sRGB inverse transfer for relative Y. Equal-height horizontal thirds. No HDR or visual verdict.",
    }
    inspect(run, STAGES[:1] if before_only else STAGES, report)
    path = output / ("before.json" if before_only else "metrics.json")
    baseline = output / "before.json"
    if baseline.is_file():
        first = json.loads(baseline.read_text())
        if first["integrity"] == "PASS":
            for name, original in first["images"].items():
                current = report["images"].get(name, {})
                if current.get("file_sha256") != original["file_sha256"]:
                    report["errors"].append(f"Frozen capture changed: {name}")
            if before_only:
                path = output / "before_recheck.json"
    report["integrity"] = "FAIL" if report["errors"] else "PASS"
    path.write_text(
        json.dumps(report, ensure_ascii=False, indent=2, allow_nan=False) + "\n"
    )
    if not before_only and not report["errors"]:
        order = {
            f"{level}/{camera}": STAGES[:: secrets.choice((-1, 1))]
            for level in LEVELS
            for camera in CAMERAS
        }
        for level in LEVELS:
            extra = sorted(
                k.split("/", 1)[1]
                for k in report["pair_mae_rgb8"]
                if k.startswith(level + "/") and "_" in k.split("/", 1)[1]
            )
            for kind, stems in (("Lit", CAMERAS), ("Diagnostics", extra)):
                for start in range(0, len(stems), 4):
                    for blind in (True, False):
                        compose(
                            run,
                            report,
                            order,
                            level,
                            f"{kind}_{start // 4 + 1:02}",
                            stems[start : start + 4],
                            blind,
                        )
        (output / "key.json").write_text(json.dumps(order, indent=2) + "\n")
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run_dir", type=Path)
    parser.add_argument("--before-only", action="store_true")
    parser.add_argument(
        "--verify-views",
        action="store_true",
        help="Require all editor metadata and diagnostics",
    )
    args = parser.parse_args()
    if args.verify_views:
        print(
            "Verified views",
            check_views(args.run_dir, STAGES[:1] if args.before_only else STAGES),
        )
    result = build(args.run_dir, args.before_only)
    print(
        "PNG integrity",
        result["integrity"],
        "frames",
        len(result["images"]),
        "warnings",
        len(result["warnings"]),
    )
    for message in result["errors"] + result["warnings"]:
        print(message)
    raise SystemExit(int(bool(result["errors"])))
