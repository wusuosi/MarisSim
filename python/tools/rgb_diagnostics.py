#!/usr/bin/env python3
"""Summarize existing RGB images without altering or interpreting their provenance."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from PIL import Image


def image_metrics(image: np.ndarray) -> dict:
    """Compute display-encoded RGB statistics; this is not a radiometric measurement."""
    if image.ndim != 3 or image.shape[2] != 3 or image.dtype != np.uint8 or not image.size:
        raise ValueError('Expected a non-empty H×W×3 uint8 RGB image')
    rgb = image.astype(np.float32)
    luma = (0.2126 * rgb[..., 0] + 0.7152 * rgb[..., 1] + 0.0722 * rgb[..., 2]) / 255.0
    p05, p50, p95 = np.percentile(luma, [5, 50, 95])
    return {
        'width': int(image.shape[1]), 'height': int(image.shape[0]),
        'mean_rgb': [float(x) for x in rgb.mean(axis=(0, 1))],
        'std_rgb': [float(x) for x in rgb.std(axis=(0, 1))],
        'luma_p05': float(p05), 'luma_p50': float(p50), 'luma_p95': float(p95),
        'luma_p95_p05_contrast': float((p95 - p05) / max(p95 + p05, 1e-12)),
        'clipped_low_fraction': float(np.any(image == 0, axis=2).mean()),
        'clipped_high_fraction': float(np.any(image == 255, axis=2).mean()),
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('images', nargs='+', type=Path)
    args = parser.parse_args()
    rows = []
    for path in args.images:
        with Image.open(path) as source:
            rgb = np.asarray(source.convert('RGB'))
        rows.append({'file': str(path.resolve()), 'sha256': hashlib.sha256(path.read_bytes()).hexdigest(),
                     'metrics': image_metrics(rgb)})
    print(json.dumps({'method': 'display-encoded RGB; luma is not linear radiance', 'images': rows}, indent=2))

if __name__ == '__main__':
    main()
