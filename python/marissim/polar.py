"""Fast vectorized Polar -> Cartesian fan projection with Oculus-style colormaps for MarisSim."""

from __future__ import annotations

import numpy as np


def build_oculus_copper_lut() -> np.ndarray:
    """Authentic Oculus ViewPoint 'Copper' palette: black -> bronze -> copper -> orange -> gold-white."""
    v = np.linspace(0.0, 1.0, 256, dtype=np.float32)
    r = np.zeros_like(v)
    g = np.zeros_like(v)
    b = np.zeros_like(v)

    m1 = v < 0.22
    t1 = v[m1] / 0.22
    r[m1], g[m1], b[m1] = 0.18 * t1, 0.09 * t1, 0.04 * t1

    m2 = (v >= 0.22) & (v < 0.52)
    t2 = (v[m2] - 0.22) / 0.30
    r[m2], g[m2], b[m2] = 0.18 + 0.50 * t2, 0.09 + 0.26 * t2, 0.04 + 0.08 * t2

    m3 = (v >= 0.52) & (v < 0.82)
    t3 = (v[m3] - 0.52) / 0.30
    r[m3], g[m3], b[m3] = 0.68 + 0.30 * t3, 0.35 + 0.37 * t3, 0.12 + 0.20 * t3

    m4 = v >= 0.82
    t4 = (v[m4] - 0.82) / 0.18
    r[m4], g[m4], b[m4] = 0.98 + 0.02 * t4, 0.72 + 0.26 * t4, 0.32 + 0.58 * t4

    lut = np.stack([r, g, b], axis=-1)
    return (np.clip(lut, 0.0, 1.0) * 255.0).astype(np.uint8)


def build_oculus_inferno_lut() -> np.ndarray:
    v = np.linspace(0.0, 1.0, 256, dtype=np.float32)
    r = np.zeros_like(v)
    g = np.zeros_like(v)
    b = np.zeros_like(v)

    m1 = v < 0.25
    t1 = v[m1] / 0.25
    r[m1], g[m1], b[m1] = 0.26 * t1, 0.03 * t1, 0.42 * t1

    m2 = (v >= 0.25) & (v < 0.55)
    t2 = (v[m2] - 0.25) / 0.30
    r[m2], g[m2], b[m2] = 0.26 + 0.54 * t2, 0.03 + 0.16 * t2, 0.42 - 0.04 * t2

    m3 = (v >= 0.55) & (v < 0.82)
    t3 = (v[m3] - 0.55) / 0.27
    r[m3], g[m3], b[m3] = 0.80 + 0.19 * t3, 0.19 + 0.45 * t3, 0.38 - 0.28 * t3

    m4 = v >= 0.82
    t4 = (v[m4] - 0.82) / 0.18
    r[m4], g[m4], b[m4] = 0.99, 0.64 + 0.34 * t4, 0.10 + 0.65 * t4

    lut = np.stack([r, g, b], axis=-1)
    return (np.clip(lut, 0.0, 1.0) * 255.0).astype(np.uint8)


class PolarFanProjector:
    """Vectorized Polar (num_range_bins, num_beams) -> Cartesian sonar fan LUT."""

    def __init__(
        self,
        num_bins: int = 512,
        num_beams: int = 512,
        fov_deg: float = 130.0,
        range_min: float = 0.1,
        range_max: float = 15.0,
        out_h: int = 360,
        out_w: int = 620,
        palette: str = "copper",
    ) -> None:
        self.num_bins = num_bins
        self.num_beams = num_beams
        self.fov_deg = fov_deg
        self.range_min = range_min
        self.range_max = range_max
        self.out_h = out_h
        self.out_w = out_w
        self.lut = build_oculus_inferno_lut() if palette == "inferno" else build_oculus_copper_lut()

        half_fov = np.deg2rad(fov_deg * 0.5)
        max_x = range_max * np.sin(half_fov) * 1.03
        y_m = np.linspace(range_max * 1.02, 0.0, out_h, dtype=np.float32)[:, None]
        x_m = np.linspace(-max_x, max_x, out_w, dtype=np.float32)[None, :]

        r = np.sqrt(x_m * x_m + y_m * y_m)
        az = np.arctan2(x_m, np.maximum(y_m, 1e-6))

        self.mask = (r >= range_min) & (r <= range_max) & (np.abs(az) <= half_fov)
        r_idx = ((r - range_min) / max(1e-6, (range_max - range_min)) * (num_bins - 1)).astype(np.int32)
        b_idx = ((az + half_fov) / max(1e-6, 2.0 * half_fov) * (num_beams - 1)).astype(np.int32)
        self.ri = np.clip(r_idx[self.mask], 0, num_bins - 1)
        self.bi = np.clip(b_idx[self.mask], 0, num_beams - 1)

    def project_gray(self, polar: np.ndarray) -> np.ndarray:
        out = np.zeros((self.out_h, self.out_w), dtype=np.float32)
        out[self.mask] = np.clip(polar[self.ri, self.bi], 0.0, 1.0)
        return out

    def project_rgb(self, polar: np.ndarray) -> np.ndarray:
        gray = self.project_gray(polar)
        idx = np.clip((gray * 255.0).astype(np.uint8), 0, 255)
        rgb = np.zeros((self.out_h, self.out_w, 3), dtype=np.uint8)
        rgb[self.mask] = self.lut[idx[self.mask]]
        return rgb

    def project_semantic(self, sem_polar: np.ndarray) -> np.ndarray:
        out = np.zeros((self.out_h, self.out_w), dtype=np.uint8)
        out[self.mask] = np.clip(sem_polar[self.ri, self.bi], 0, 255).astype(np.uint8)
        return out
