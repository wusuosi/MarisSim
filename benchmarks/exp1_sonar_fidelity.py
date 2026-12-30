#!/usr/bin/env python3
"""Exp 1: Quantitative Sonar Sim-to-Real Fidelity Benchmark.

Compares:
  - Real Oculus M1200d captures:
      * DFKI DeeperSense Zenodo 10373154 (DFKI Basin HF, Neu-Ulm Basin HF, Hemmoor Lake LF)
      * Lab Pool Oculus M1200d Tu-160 dataset (真实数据/plane220261111, auto-parsed from .conf & _kept.csv)
  - HoloOcean Legacy GPUImagingSonar (optional via --skip-legacy)
  - MarisSim OptiX FLS (ELEMENT_HQ M=64 LF/HF, and Lab-matched LF)

Outputs (into --out-dir, default outputs/runs/exp1_<id>):
  - exp1_metrics.json
  - fig1_sonar_fidelity_comparison.png
"""

from __future__ import annotations

import argparse
import csv
import json
import os
from pathlib import Path
import re
import sys
import uuid

os.environ.setdefault("MPLBACKEND", "Agg")
os.environ.setdefault("DISPLAY", ":1")

import matplotlib.pyplot as plt
import numpy as np
from PIL import Image

REPO_ROOT = Path(__file__).resolve().parents[2]
MARIS_ROOT = REPO_ROOT / "MarisSim"
sys.path.insert(0, str(MARIS_ROOT / "python"))

from marissim import MarisEnv, PolarFanProjector  # noqa: E402


SEM_NAMES = {
    50: "Sand",
    100: "Concrete",
    101: "Steel",
    103: "Rock",
    106: "Rubber",
    107: "Wood",
}

LAB_LABEL = "Real Lab Pool M1200d (Tu-160)"


def rgb_to_luma(img_rgb: np.ndarray) -> np.ndarray:
    arr = img_rgb.astype(np.float32) / 255.0
    return np.clip(
        0.30 * arr[..., 0] + 0.45 * arr[..., 1] + 0.25 * arr[..., 2] + 0.35 * np.max(arr, axis=-1),
        0.0,
        1.0,
    ) / 1.35


def extract_real_fan_polar(img_rgb: np.ndarray, hfov_deg: float, n_r: int = 512, n_b: int = 512) -> tuple[np.ndarray, np.ndarray]:
    h, w, _ = img_rgb.shape
    luma = rgb_to_luma(img_rgb)
    mask = np.max(img_rgb, axis=-1) > 8
    ys, xs = np.where(mask)
    apex_x = 0.5 * w
    apex_y = float(np.max(ys)) + 2.0
    max_r_px = float(np.max(np.hypot(xs - apex_x, apex_y - ys))) * 0.96
    min_r_px = max_r_px * 0.06

    half_rad = np.deg2rad(hfov_deg * 0.5)
    rs = np.linspace(min_r_px, max_r_px, n_r, dtype=np.float32)
    azs = np.linspace(half_rad, -half_rad, n_b, dtype=np.float32)
    rr, aa = np.meshgrid(rs, azs, indexing="ij")

    px = np.clip((apex_x - rr * np.sin(aa)).astype(np.int32), 0, w - 1)
    py = np.clip((apex_y - rr * np.cos(aa)).astype(np.int32), 0, h - 1)
    return luma[py, px], mask[py, px]


def parse_lab_conf(conf_path: Path) -> dict:
    """Parse sonar_pa block from HOCON-style plane220261111.conf."""
    defaults = {
        "h": 377,
        "w": 512,
        "r_min": 0.0,
        "r_max": 1.4951902739909404,
        "theta_min": -65.0,
        "theta_max": 65.0,
        "hfov_deg": 130.0,
        "conf_path": str(conf_path) if conf_path.is_file() else None,
    }
    if not conf_path.is_file():
        return defaults
    text = conf_path.read_text(encoding="utf-8", errors="ignore")
    m_block = re.search(r"sonar_pa\s*\{([^}]*)\}", text, flags=re.DOTALL)
    block = m_block.group(1) if m_block else text
    for key in ("h", "w", "r_min", "r_max", "theta_min", "theta_max"):
        m = re.search(rf"\b{key}\s*=\s*([-+]?[0-9]*\.?[0-9]+(?:[eE][-+]?[0-9]+)?)", block)
        if m:
            val = float(m.group(1))
            defaults[key] = int(round(val)) if key in ("h", "w") else val
    defaults["hfov_deg"] = float(defaults["theta_max"] - defaults["theta_min"])
    return defaults


def load_lab_frame_list(lab_dir: Path, kept_csv: Path | None) -> tuple[list[Path], str]:
    """Return sorted lab PNG paths, preferring *_kept.csv curated frames when available."""
    if kept_csv is not None and kept_csv.is_file():
        kept_files: list[Path] = []
        with kept_csv.open("r", encoding="utf-8", newline="") as f:
            reader = csv.DictReader(f)
            for row in reader:
                name = (row.get("source_image") or "").strip()
                if not name:
                    continue
                p = lab_dir / name
                if p.is_file():
                    kept_files.append(p)
        if kept_files:
            return kept_files, f"kept_csv:{kept_csv.name}"
    all_files = sorted(lab_dir.glob("*.png"))
    return all_files, "all_pngs"


def compute_polar_metrics(polar: np.ndarray, pmask: np.ndarray | None = None) -> dict:
    if pmask is None:
        pmask = np.ones_like(polar, dtype=bool)
    vals = np.clip(polar[pmask].astype(np.float64), 0.0, 1.0)

    r0, r1 = int(0.65 * polar.shape[0]), int(0.88 * polar.shape[0])
    b0, b1 = int(0.20 * polar.shape[1]), int(0.80 * polar.shape[1])
    bg = np.clip(polar[r0:r1, b0:b1].astype(np.float64), 0.0, 1.0)
    bg_m = pmask[r0:r1, b0:b1]
    bg_valid = bg[bg_m & (bg > 0.005)]
    bg_cv = float(np.std(bg_valid) / max(1e-6, float(np.mean(bg_valid)))) if bg_valid.size > 20 else 0.0

    def mean_acf(patch: np.ndarray, axis: int) -> np.ndarray:
        arr = patch if axis == 1 else patch.T
        acc = np.zeros(33, dtype=np.float64)
        cnt = 0
        for row in arr:
            if np.std(row) < 1e-5:
                continue
            x = row - np.mean(row)
            c = np.correlate(x, x, mode="same")
            mid = len(c) // 2
            if c[mid] > 1e-12:
                acc += c[mid - 16 : mid + 17] / c[mid]
                cnt += 1
        return acc / max(1, cnt)

    def fwhm(acf: np.ndarray) -> float:
        mid = len(acf) // 2
        pk = acf[mid]
        if pk <= 0:
            return 0.0
        half = 0.5 * pk
        l, r = mid, mid
        while l > 0 and acf[l] > half:
            l -= 1
        while r < len(acf) - 1 and acf[r] > half:
            r += 1
        return float(r - l)

    acf_az = mean_acf(bg, axis=1)
    acf_rg = mean_acf(bg, axis=0)

    hist, edges = np.histogram(vals, bins=64, range=(0.0, 1.0), density=True)
    pdf = hist / max(1e-12, np.sum(hist))
    return {
        "mean": float(np.mean(vals)),
        "p50": float(np.percentile(vals, 50)),
        "p90": float(np.percentile(vals, 90)),
        "p99": float(np.percentile(vals, 99)),
        "bg_cv": bg_cv,
        "az_fwhm_bins": fwhm(acf_az),
        "rg_fwhm_bins": fwhm(acf_rg),
        "acf_az": acf_az.tolist(),
        "acf_rg": acf_rg.tolist(),
        "pdf": pdf.tolist(),
        "hist_x": (0.5 * (edges[:-1] + edges[1:])).tolist(),
    }


def analyze_lab_dataset(
    lab_dir: Path,
    conf_path: Path | None,
    kept_csv: Path | None,
    max_frames: int,
    range_override_m: float | None,
    hfov_override_deg: float | None,
) -> tuple[dict, dict, np.ndarray]:
    """Load real Lab Pool M1200d polar PNGs, compute aggregated stats and representative fan image."""
    conf = parse_lab_conf(conf_path) if conf_path else parse_lab_conf(lab_dir.parent / f"{lab_dir.name}.conf")
    r_min_m = max(0.05, float(conf["r_min"]))
    r_max_m = float(range_override_m) if range_override_m is not None else float(conf["r_max"])
    hfov_deg = float(hfov_override_deg) if hfov_override_deg is not None else float(conf["hfov_deg"])

    files, source_mode = load_lab_frame_list(lab_dir, kept_csv)
    if not files:
        raise FileNotFoundError(f"No PNG files found in {lab_dir}")

    count = min(len(files), max_frames if max_frames > 0 else len(files))
    idx = np.linspace(0, len(files) - 1, count, dtype=int)
    selected = [files[int(i)] for i in idx]

    per_frame: list[dict] = []
    profiles: list[np.ndarray] = []
    best_score = -1.0
    rep_path = selected[0]
    rep_polar: np.ndarray | None = None
    shape: tuple[int, int] | None = None

    for path in selected:
        raw = np.asarray(Image.open(path))
        if raw.ndim != 2 or raw.dtype != np.uint8:
            raise ValueError(f"Expected 2D uint8 grayscale PNG: {path} ({raw.shape}, {raw.dtype})")
        if shape is not None and raw.shape != shape:
            raise ValueError(f"Inconsistent shape {raw.shape} vs {shape} at {path}")
        shape = (int(raw.shape[0]), int(raw.shape[1]))
        polar = raw.astype(np.float32) / 255.0
        m = compute_polar_metrics(polar)
        per_frame.append(m)
        profiles.append(polar.mean(axis=1))
        score = m["p99"] - m["p50"]
        if score > best_score:
            best_score = score
            rep_path = path
            rep_polar = polar.copy()

    assert shape is not None and rep_polar is not None
    scalar_keys = ("mean", "p50", "p90", "p99", "bg_cv", "az_fwhm_bins", "rg_fwhm_bins")
    aggregate = {k: float(np.mean([m[k] for m in per_frame])) for k in scalar_keys}
    for vec_k in ("acf_az", "acf_rg", "pdf", "hist_x"):
        aggregate[vec_k] = np.mean([m[vec_k] for m in per_frame], axis=0).tolist()
    per_frame_std = {k: float(np.std([m[k] for m in per_frame])) for k in scalar_keys}

    profile_arr = np.asarray(profiles, dtype=np.float64)
    ranges = np.linspace(r_min_m, r_max_m, shape[0])
    slopes = [float(np.polyfit(ranges, 20.0 * np.log10(np.maximum(v, 1.0 / 255.0)), 1)[0]) for v in profile_arr]

    lab_meta = {
        "dir": str(lab_dir),
        "conf_path": conf["conf_path"],
        "frame_source": source_mode,
        "total_frames_pool": len(files),
        "sampled_frames": count,
        "native_shape": [shape[0], shape[1]],
        "orientation": "rows=range (near->far), cols=bearing",
        "r_min_m": float(conf["r_min"]),
        "r_max_m": r_max_m,
        "hfov_deg": hfov_deg,
        "representative_frame": rep_path.name,
        "per_frame_std": per_frame_std,
        "attenuation_db_per_m_mean": float(np.mean(slopes)),
        "attenuation_db_per_m_std": float(np.std(slopes)),
    }

    proj_lab = PolarFanProjector(shape[0], shape[1], hfov_deg, r_min_m, r_max_m, out_h=340, out_w=560)
    rep_fan = proj_lab.project_rgb(rep_polar)
    return aggregate, lab_meta, rep_fan


def pdf_distances(p: list[float], q: list[float]) -> tuple[float, float]:
    pa = np.asarray(p, dtype=np.float64) + 1e-12
    qa = np.asarray(q, dtype=np.float64) + 1e-12
    pa /= np.sum(pa)
    qa /= np.sum(qa)
    cdf_p = np.cumsum(pa)
    cdf_q = np.cumsum(qa)
    w1 = float(np.sum(np.abs(cdf_p - cdf_q)) / len(pa))
    m = 0.5 * (pa + qa)
    js = float(0.5 * np.sum(pa * np.log2(pa / m)) + 0.5 * np.sum(qa * np.log2(qa / m)))
    return w1, js


def capture_holoocean_legacy_baseline() -> np.ndarray | None:
    """Read-only capture from OceanGym legacy GPUImagingSonar inside CalibrationPool."""
    og_src = REPO_ROOT / "OceanGym" / "engine" / "Tools" / "HoloOceanClient" / "src"
    og_deps = REPO_ROOT / "OceanGym" / "engine" / "Tools" / "python-deps"
    run_ed = REPO_ROOT / "OceanGym" / "engine" / "Tools" / "run-editor-ue59.sh"
    if not run_ed.is_file():
        return None
    sys.path.insert(0, str(og_src))
    sys.path.insert(0, str(og_deps))
    import holoocean  # noqa: E402

    cfg = {
        "name": f"legacy_eval_{uuid.uuid4().hex[:6]}",
        "world": "ExampleLevel",
        "package_name": "TestWorlds",
        "main_agent": "auv0",
        "ticks_per_sec": 30,
        "frames_per_sec": False,
        "window_width": 640,
        "window_height": 480,
        "agents": [
            {
                "agent_name": "auv0",
                "agent_type": "HoveringAUV",
                "sensors": [
                    {
                        "sensor_type": "GPUImagingSonar",
                        "sensor_name": "Legacy_GPU_FLS",
                        "socket": "Origin",
                        "location": [0.25, 0.0, -0.02],
                        "rotation": [0.0, 0.0, 0.0],
                        "configuration": {
                            "RangeMin": 0.1,
                            "RangeMax": 15.0,
                            "RangeBins": 512,
                            "AzimuthBins": 512,
                            "Azimuth": 130.0,
                            "Elevation": 20.0,
                            "AddSigma": 0.05,
                            "MultSigma": 0.12,
                        },
                    }
                ],
                "control_scheme": 0,
                "location": [-4.2, 0.0, -2.5],
                "rotation": [0.0, 0.0, 0.0],
            }
        ],
    }
    env = holoocean.environments.HoloOceanEnvironment(
        scenario=cfg,
        binary_path=str(run_ed),
        show_viewport=False,
        verbose=False,
        uuid=cfg["name"],
    )
    with env:
        env.send_world_command("SpawnCalibrationPool")
        for _ in range(10):
            env.agents["auv0"].teleport(location=[-4.2, 0.0, -2.5], rotation=[0.0, 0.0, 0.0])
            st = env.tick()
        polar = np.asarray(st["Legacy_GPU_FLS"], dtype=np.float32)
        if polar.ndim == 3:
            polar = polar[0]
        return np.clip(polar, 0.0, 1.0).copy()


def load_zenodo_real_references() -> tuple[dict[str, dict], dict[str, np.ndarray]]:
    real_env = os.environ.get("MARIS_REAL_M1200D_DIR")
    if real_env:
        real_dir = Path(real_env)
    else:
        # Reference photos are local benchmark data, independent of the library checkout.
        examples = Path("zenodo_10373154/extracted/examples")
        real_dir = MARIS_ROOT / "真实数据" / examples
        if not real_dir.is_dir():
            # Older workspaces downloaded the dataset into a sibling repository.
            real_dir = REPO_ROOT / "ocean-acoustic-fls" / "calibration" / "real_m1200d_samples" / examples

    real_specs = [
        ("Real DFKI Basin (HF 60 deg)", real_dir / "dfki_basin-sonar-oculus-1644235935.092462540.jpg", 60.0),
        ("Real Neu-Ulm Basin (HF 60 deg)", real_dir / "neu_ulm_basin-sonar-oculus-1656410283.048890114.jpg", 60.0),
        ("Real Hemmoor Lake (LF 130 deg)", real_dir / "hemmoor_lake-sonar-oculus-1650985273.870143414.jpg", 130.0),
    ]
    real_results: dict[str, dict] = {}
    real_imgs: dict[str, np.ndarray] = {}
    for label, path, fov in real_specs:
        if not path.is_file():
            continue
        img = np.array(Image.open(path).convert("RGB"))
        pol, mask = extract_real_fan_polar(img, fov)
        real_results[label] = compute_polar_metrics(pol, mask)
        real_imgs[label] = img
    return real_results, real_imgs


def render_comparison_figure(
    out_path: Path,
    top_panels: list[tuple[np.ndarray, str]],
    pdf_series: list[tuple[str, list[float], str, str]],
    acf_series: list[tuple[str, list[float], str, str]],
    hist_x: list[float],
    mat_p95: dict[str, float],
    subtitle: str | None = None,
) -> None:
    n_top = max(1, len(top_panels))
    fig = plt.figure(figsize=(4.0 * n_top, 9.2), facecolor="#0d1117")
    gs = fig.add_gridspec(2, n_top, height_ratios=[1.15, 1.0], hspace=0.30, wspace=0.22)

    for idx, (img, title) in enumerate(top_panels):
        ax = fig.add_subplot(gs[0, idx])
        ax.imshow(img)
        ax.set_title(title, color="#f0f6fc", fontsize=9.5, pad=6)
        ax.axis("off")

    # Bottom row spans across n_top columns cleanly
    if n_top >= 4:
        c_pdf = slice(0, n_top - 2)
        c_acf = n_top - 2
        c_mat = n_top - 1
    elif n_top == 3:
        c_pdf, c_acf, c_mat = 0, 1, 2
    else:
        c_pdf, c_acf, c_mat = 0, n_top - 1, None

    ax_pdf = fig.add_subplot(gs[1, c_pdf], facecolor="#161b22")
    x = np.asarray(hist_x)
    for label, pdf, color, ls in pdf_series:
        ax_pdf.plot(x, pdf, color=color, ls=ls, lw=2.1, label=label)
    ax_pdf.set_title("Normalized Polar Intensity PDF (Sim-to-Real Alignment)", color="#f0f6fc", fontsize=10)
    ax_pdf.set_xlabel("Normalized Intensity", color="#c9d1d9")
    ax_pdf.set_ylabel("Probability Mass", color="#c9d1d9")
    ax_pdf.tick_params(colors="#c9d1d9")
    ax_pdf.grid(alpha=0.2)
    ax_pdf.legend(fontsize=8, facecolor="#0d1117", edgecolor="#30363d", labelcolor="#f0f6fc")

    ax_acf = fig.add_subplot(gs[1, c_acf], facecolor="#161b22")
    lags = np.arange(-16, 17)
    for label, acf, color, ls in acf_series:
        ax_acf.plot(lags, acf, color=color, ls=ls, lw=2.1, label=label)
    ax_acf.set_title("Azimuth Speckle Autocorrelation", color="#f0f6fc", fontsize=10)
    ax_acf.set_xlabel("Lag (beams)", color="#c9d1d9")
    ax_acf.tick_params(colors="#c9d1d9")
    ax_acf.grid(alpha=0.2)
    ax_acf.legend(fontsize=8, facecolor="#0d1117", edgecolor="#30363d", labelcolor="#f0f6fc")

    if c_mat is not None and mat_p95:
        ax_mat = fig.add_subplot(gs[1, c_mat], facecolor="#161b22")
        order = sorted(mat_p95.keys(), key=lambda k: mat_p95[k], reverse=True)
        vals = [mat_p95[k] for k in order]
        colors = ["#58a6ff", "#bc8cff", "#8b949e", "#d29922", "#f0883e", "#f85149"][: len(order)]
        ax_mat.bar(range(len(order)), vals, color=colors)
        ax_mat.set_xticks(range(len(order)))
        ax_mat.set_xticklabels(order, rotation=28, ha="right", color="#c9d1d9", fontsize=8.5)
        ax_mat.set_ylabel("p95 Echo Amplitude", color="#c9d1d9")
        ax_mat.set_title("Material Acoustic Impedance Sep.", color="#f0f6fc", fontsize=10)
        ax_mat.tick_params(colors="#c9d1d9")
        ax_mat.set_ylim(0.0, 1.08)
        ax_mat.grid(axis="y", alpha=0.2)

    title = "MarisSim Exp 1: Real Oculus M1200d (Zenodo + Lab Pool) vs. MarisSim OptiX FLS"
    if subtitle:
        title += f"\n{subtitle}"
    fig.suptitle(title, color="#f0f6fc", fontsize=12.0)
    fig.savefig(out_path, dpi=150, bbox_inches="tight", facecolor=fig.get_facecolor())
    plt.close(fig)


def main() -> int:
    default_lab_dir = Path(os.environ.get("MARIS_LAB_M1200D_DIR", str(MARIS_ROOT / "真实数据" / "plane220261111")))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", type=Path, default=MARIS_ROOT / "outputs/runs" / f"exp1_{uuid.uuid4().hex[:12]}")
    parser.add_argument("--lab-real-dir", type=Path, default=default_lab_dir)
    parser.add_argument("--lab-conf", type=Path, default=None, help="Path to plane220261111.conf (auto-detected if omitted)")
    parser.add_argument("--lab-kept-csv", type=Path, default=None, help="Path to *_kept.csv (auto-detected if omitted)")
    parser.add_argument("--lab-max-frames", type=int, default=200, help="Uniformly sampled frames from lab dataset (0=all)")
    parser.add_argument("--lab-range-m", type=float, default=None, help="Override r_max from .conf (meters)")
    parser.add_argument("--lab-hfov-deg", type=float, default=None, help="Override HFOV from .conf (degrees)")
    parser.add_argument("--skip-legacy", action="store_true", help="Skip HoloOcean legacy OceanGym capture")
    parser.add_argument("--reuse-sim-json", type=Path, default=None, help="Offline mode: reuse existing exp1_metrics.json")
    args = parser.parse_args()

    out_dir = args.out_dir if args.out_dir.is_absolute() else (MARIS_ROOT / args.out_dir)
    runs = MARIS_ROOT / "outputs/runs"
    if not out_dir.resolve().is_relative_to(runs) or out_dir.resolve() == runs:
        parser.error("choose a run directory under outputs/runs/")
    out_dir.mkdir(parents=True, exist_ok=True)

    # 1. Load real Oculus M1200d references (Zenodo + Lab Pool)
    real_results, real_imgs = load_zenodo_real_references()

    lab_metrics: dict | None = None
    lab_meta: dict | None = None
    lab_fan_img: np.ndarray | None = None
    if args.lab_real_dir.is_dir():
        conf_path = args.lab_conf or (args.lab_real_dir.parent / f"{args.lab_real_dir.name}.conf")
        kept_csv = args.lab_kept_csv or (args.lab_real_dir.parent / f"{args.lab_real_dir.name}_kept.csv")
        lab_metrics, lab_meta, lab_fan_img = analyze_lab_dataset(
            args.lab_real_dir,
            conf_path=conf_path if conf_path.is_file() else None,
            kept_csv=kept_csv if kept_csv.is_file() else None,
            max_frames=args.lab_max_frames,
            range_override_m=args.lab_range_m,
            hfov_override_deg=args.lab_hfov_deg,
        )
        real_results[LAB_LABEL] = lab_metrics

    # 2. Offline reuse or Live simulation capture
    if args.reuse_sim_json is not None:
        base = json.loads(args.reuse_sim_json.read_text(encoding="utf-8"))
        report = dict(base)
        report.setdefault("real_reference", {})
        if lab_metrics is not None and lab_meta is not None:
            report["real_reference"][LAB_LABEL] = {
                k: v for k, v in lab_metrics.items() if k not in ("acf_az", "acf_rg", "pdf", "hist_x")
            }
            report["lab_pool_analysis"] = lab_meta
            for m in report.get("sim_comparison", {}).values():
                if "pdf" in m:
                    m["w1_vs_lab_pool"], m["js_vs_lab_pool"] = pdf_distances(m["pdf"], lab_metrics["pdf"])
                else:
                    m["w1_vs_lab_pool"] = None
                    m["js_vs_lab_pool"] = None
        (out_dir / "exp1_metrics.json").write_text(json.dumps(report, indent=2), encoding="utf-8")

        top_panels = []
        if lab_fan_img is not None and lab_meta is not None:
            top_panels.append((lab_fan_img, f"{LAB_LABEL}\n(LF {lab_meta['hfov_deg']:.0f}°, r={lab_meta['r_max_m']:.2f}m, CV={lab_metrics['bg_cv']:.2f})"))
        if "Real DFKI Basin (HF 60 deg)" in real_imgs:
            top_panels.append((real_imgs["Real DFKI Basin (HF 60 deg)"], "Real Oculus M1200d\n(DFKI Basin, HF 60°)"))
        if "Real Hemmoor Lake (LF 130 deg)" in real_imgs:
            top_panels.append((real_imgs["Real Hemmoor Lake (LF 130 deg)"], "Real Oculus M1200d\n(Hemmoor Lake, LF 130°)"))

        pdf_series = []
        acf_series = []
        hist_x = lab_metrics["hist_x"] if lab_metrics else real_results["Real DFKI Basin (HF 60 deg)"]["hist_x"]
        if lab_metrics is not None:
            pdf_series.append((f"Real Lab Pool (CV={lab_metrics['bg_cv']:.2f})", lab_metrics["pdf"], "#ffa657", "-"))
            acf_series.append((f"Real Lab Pool ({lab_metrics['az_fwhm_bins']:.1f}b)", lab_metrics["acf_az"], "#ffa657", "-"))
        if "Real DFKI Basin (HF 60 deg)" in real_results:
            rd = real_results["Real DFKI Basin (HF 60 deg)"]
            pdf_series.append(("Real DFKI HF", rd["pdf"], "#58a6ff", "-"))
            acf_series.append((f"Real DFKI ({rd['az_fwhm_bins']:.1f}b)", rd["acf_az"], "#58a6ff", "-"))
        if "Real Hemmoor Lake (LF 130 deg)" in real_results:
            rh = real_results["Real Hemmoor Lake (LF 130 deg)"]
            pdf_series.append(("Real Hemmoor LF", rh["pdf"], "#3fb950", "-"))
            acf_series.append((f"Real Hemmoor ({rh['az_fwhm_bins']:.1f}b)", rh["acf_az"], "#3fb950", "-"))

        fig_path = out_dir / "fig1_sonar_fidelity_comparison.png"
        render_comparison_figure(
            fig_path,
            top_panels=top_panels,
            pdf_series=pdf_series,
            acf_series=acf_series,
            hist_x=hist_x,
            mat_p95=report.get("material_p95", {}),
            subtitle="Offline mode (reused historical sim JSON without sim PDFs)",
        )
        print(json.dumps(report, indent=2))
        print(f"Saved {fig_path}")
        return 0

    # Live simulation path
    legacy_polar: np.ndarray | None = None
    legacy_metrics: dict | None = None
    if not args.skip_legacy:
        legacy_polar = capture_holoocean_legacy_baseline()
        assert legacy_polar is not None, "Failed capturing HoloOcean legacy GPUImagingSonar"
        legacy_metrics = compute_polar_metrics(legacy_polar)

    lab_sim_range_m = lab_meta["r_max_m"] if lab_meta is not None else 7.0
    # Keep minimum practical simulation range >= 3.0m in CalibrationPool if conf r_max is very short (1.5m),
    # while also capturing exact conf r_max if desired.
    sensors = [
        {
            "type": "OptiXFLSSonar",
            "id": "fls_elem_lf",
            "offset_m": [0.25, 0.0, -0.02],
            "mode": "LF",
            "backend": "ELEMENT_HQ",
            "num_elements": 64,
            "range_max_m": 15.0,
            "output_gt": True,
            "output_decomp": True,
            "output_range_normal": True,
        },
        {
            "type": "OptiXFLSSonar",
            "id": "fls_elem_hf",
            "offset_m": [0.25, 0.0, -0.02],
            "mode": "HF",
            "backend": "ELEMENT_HQ",
            "num_elements": 64,
            "range_max_m": 10.0,
        },
        {
            "type": "OptiXFLSSonar",
            "id": "fls_elem_lab_lf",
            "offset_m": [0.25, 0.0, -0.02],
            "mode": "LF",
            "backend": "ELEMENT_HQ",
            "num_elements": 64,
            "range_max_m": max(7.0, lab_sim_range_m),
        },
    ]

    with MarisEnv(ue_map="/UEAcousticBridge/Maps/CalibrationPool") as env:
        env.spawn_vehicle(
            "rov0",
            "vehicles/bluerov2_heavy_8t.json",
            pose=[-4.2, 0.0, -2.5, 0.0, 0.0, 0.0],
            sensors=sensors,
        )
        for _ in range(6):
            env.step()

        clarity_reverb = {}
        st_clear = None
        for clarity in ("PoolClear", "TurbidEstuary", "SiltStorm"):
            env.set_water_clarity(clarity)
            st = env.step()["agents"]["rov0"]
            clarity_reverb[clarity] = float(np.mean(st["fls_elem_lf"][4]))
            if clarity == "PoolClear":
                st_clear = st
        assert st_clear is not None
        elem_lf_polar = st_clear["fls_elem_lf"][0].copy()
        elem_lf_sem = st_clear["fls_elem_lf"][1].copy()
        elem_hf_polar = st_clear["fls_elem_hf"][0].copy()
        elem_lab_polar = st_clear["fls_elem_lab_lf"][0].copy()

    elem_lf_metrics = compute_polar_metrics(elem_lf_polar)
    elem_hf_metrics = compute_polar_metrics(elem_hf_polar)
    elem_lab_metrics = compute_polar_metrics(elem_lab_polar)

    mat_p95 = {}
    for sid, name in SEM_NAMES.items():
        vals = elem_lf_polar[elem_lf_sem == sid]
        if vals.size > 0:
            mat_p95[name] = float(np.percentile(vals, 95))

    ref_dfki = real_results["Real DFKI Basin (HF 60 deg)"]
    ref_hemmoor = real_results["Real Hemmoor Lake (LF 130 deg)"]

    sim_candidates: dict[str, dict] = {}
    if legacy_metrics is not None:
        sim_candidates["HoloOcean_Legacy_Octree"] = legacy_metrics
    sim_candidates.update(
        {
            "MarisSim_ELEMENT_HQ_M64_LF": elem_lf_metrics,
            "MarisSim_ELEMENT_HQ_M64_HF": elem_hf_metrics,
            "MarisSim_ELEMENT_HQ_M64_LF_7m": elem_lab_metrics,
        }
    )

    dist_summary = {}
    for k, m in sim_candidates.items():
        w1_d, js_d = pdf_distances(ref_dfki["pdf"], m["pdf"])
        w1_h, js_h = pdf_distances(ref_hemmoor["pdf"], m["pdf"])
        entry = {
            "w1_vs_dfki": w1_d,
            "js_vs_dfki": js_d,
            "w1_vs_hemmoor": w1_h,
            "js_vs_hemmoor": js_h,
            "w1_mean": 0.5 * (w1_d + w1_h),
            "js_mean": 0.5 * (js_d + js_h),
            "bg_cv": m["bg_cv"],
            "az_fwhm_bins": m["az_fwhm_bins"],
            "rg_fwhm_bins": m["rg_fwhm_bins"],
            "rayleigh_cv_err": abs(m["bg_cv"] - 0.5227),
        }
        if lab_metrics is not None:
            w1_l, js_l = pdf_distances(lab_metrics["pdf"], m["pdf"])
            entry["w1_vs_lab_pool"] = w1_l
            entry["js_vs_lab_pool"] = js_l
            entry["w1_mean_all3"] = (w1_d + w1_h + w1_l) / 3.0
            entry["js_mean_all3"] = (js_d + js_h + js_l) / 3.0
        dist_summary[k] = entry

    report: dict = {
        "real_reference": {
            k: {kk: vv for kk, vv in v.items() if kk not in ("acf_az", "acf_rg", "pdf", "hist_x")}
            for k, v in real_results.items()
        },
        "sim_comparison": dist_summary,
        "material_p95": mat_p95,
        "clarity_reverb_mean": clarity_reverb,
    }
    if lab_meta is not None:
        report["lab_pool_analysis"] = lab_meta

    (out_dir / "exp1_metrics.json").write_text(json.dumps(report, indent=2), encoding="utf-8")

    # Build dark-theme publication comparison figure
    proj_lf = PolarFanProjector(512, 512, 130.0, 0.1, 15.0, out_h=340, out_w=560)
    proj_hf = PolarFanProjector(512, 512, 60.0, 0.1, 10.0, out_h=340, out_w=380)
    proj_lab_sim = PolarFanProjector(512, 512, 130.0, 0.1, max(7.0, lab_sim_range_m), out_h=340, out_w=560)

    top_panels: list[tuple[np.ndarray, str]] = []
    if lab_fan_img is not None and lab_meta is not None and lab_metrics is not None:
        top_panels.append(
            (
                lab_fan_img,
                f"Real Lab Pool M1200d (Tu-160)\n(LF {lab_meta['hfov_deg']:.0f}°, r={lab_meta['r_max_m']:.2f}m, CV={lab_metrics['bg_cv']:.2f})",
            )
        )
    if "Real DFKI Basin (HF 60 deg)" in real_imgs:
        top_panels.append((real_imgs["Real DFKI Basin (HF 60 deg)"], "Real Oculus M1200d\n(DFKI Basin, HF 60°)"))
    if legacy_polar is not None and legacy_metrics is not None:
        top_panels.append(
            (
                proj_lf.project_rgb(legacy_polar),
                f"HoloOcean Legacy Octree\n(CV={legacy_metrics['bg_cv']:.2f}, W1={dist_summary['HoloOcean_Legacy_Octree']['w1_mean']:.3f})",
            )
        )
    top_panels.append(
        (
            proj_lab_sim.project_rgb(elem_lab_polar),
            f"MarisSim ELEMENT_HQ (LF 7m)\n(CV={elem_lab_metrics['bg_cv']:.2f}, W1_lab={dist_summary['MarisSim_ELEMENT_HQ_M64_LF_7m'].get('w1_vs_lab_pool', 0.0):.3f})",
        )
    )
    top_panels.append(
        (
            proj_lf.project_rgb(elem_lf_polar),
            f"MarisSim ELEMENT_HQ (LF 15m)\n(CV={elem_lf_metrics['bg_cv']:.2f}, W1_lab={dist_summary['MarisSim_ELEMENT_HQ_M64_LF'].get('w1_vs_lab_pool', 0.0):.3f})",
        )
    )
    top_panels.append(
        (
            proj_hf.project_rgb(elem_hf_polar),
            f"MarisSim ELEMENT_HQ (HF 10m)\n(CV={elem_hf_metrics['bg_cv']:.2f}, W1_lab={dist_summary['MarisSim_ELEMENT_HQ_M64_HF'].get('w1_vs_lab_pool', 0.0):.3f})",
        )
    )

    pdf_series = [
        ("Real M1200d (DFKI HF)", ref_dfki["pdf"], "#58a6ff", "-"),
        ("Real M1200d (Hemmoor LF)", ref_hemmoor["pdf"], "#3fb950", "-"),
    ]
    acf_series = [
        (f"Real DFKI ({ref_dfki['az_fwhm_bins']:.1f}b)", ref_dfki["acf_az"], "#58a6ff", "-"),
    ]
    if lab_metrics is not None:
        pdf_series.insert(0, (f"Real Lab Pool M1200d (CV={lab_metrics['bg_cv']:.2f})", lab_metrics["pdf"], "#ff7b72", "-"))
        acf_series.insert(0, (f"Real Lab Pool ({lab_metrics['az_fwhm_bins']:.1f}b)", lab_metrics["acf_az"], "#ff7b72", "-"))
    if legacy_metrics is not None:
        pdf_series.append(("HoloOcean Legacy", legacy_metrics["pdf"], "#8b949e", ":"))
        acf_series.append((f"Legacy ({legacy_metrics['az_fwhm_bins']:.1f}b)", legacy_metrics["acf_az"], "#8b949e", ":"))
    pdf_series.extend(
        [
            ("MarisSim ELEMENT_HQ LF 7m", elem_lab_metrics["pdf"], "#ffa657", "--"),
            ("MarisSim ELEMENT_HQ LF 15m", elem_lf_metrics["pdf"], "#f0883e", "-."),
            ("MarisSim ELEMENT_HQ HF 10m", elem_hf_metrics["pdf"], "#d2a8ff", ":"),
        ]
    )
    acf_series.extend(
        [
            (f"MarisSim LF 7m ({elem_lab_metrics['az_fwhm_bins']:.1f}b)", elem_lab_metrics["acf_az"], "#ffa657", "--"),
            (f"MarisSim LF 15m ({elem_lf_metrics['az_fwhm_bins']:.1f}b)", elem_lf_metrics["acf_az"], "#f0883e", "-."),
        ]
    )

    fig_path = out_dir / "fig1_sonar_fidelity_comparison.png"
    render_comparison_figure(
        fig_path,
        top_panels=top_panels,
        pdf_series=pdf_series,
        acf_series=acf_series,
        hist_x=ref_dfki["hist_x"],
        mat_p95=mat_p95,
    )

    print("=== Exp 1 Sonar Sim-to-Real Metrics ===")
    print(json.dumps(report, indent=2))
    print(f"Saved {fig_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
