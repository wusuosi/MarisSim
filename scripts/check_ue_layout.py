#!/usr/bin/env python3
"""Check MarisSim UE 5.9 asset layout and plugin boundaries."""

import argparse
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
UNREAL_DIR = ROOT / "unreal"
HOST_CONTENT = UNREAL_DIR / "Content"
PLUGINS_DIR = UNREAL_DIR / "Plugins"

ALLOWED_HOST_TOP_DIRS = {"Collections", "Developers"}
LEGACY_WARN_DIRS = {"ManifoldComparison"}


def check_layout(strict: bool = False) -> int:
    errors: list[str] = []
    warnings: list[str] = []

    if HOST_CONTENT.is_dir():
        for p in sorted(HOST_CONTENT.rglob("*")):
            if not p.is_file() or p.suffix not in {".uasset", ".umap"}:
                continue
            rel = p.relative_to(HOST_CONTENT)
            top = rel.parts[0]
            if top in ALLOWED_HOST_TOP_DIRS:
                continue
            if top in LEGACY_WARN_DIRS and not strict:
                warnings.append(f"Legacy host asset (pending cleanup): unreal/Content/{rel}")
                continue
            errors.append(
                f"Disallowed asset in host unreal/Content/: unreal/Content/{rel} "
                "(move shared assets to MarisAssets_Common or scene assets to MarisEnv_<Name>)"
            )

    if PLUGINS_DIR.is_dir():
        for plugin in sorted(PLUGINS_DIR.iterdir()):
            if not plugin.is_dir():
                continue
            name = plugin.name
            if name.startswith("MarisEnv_"):
                if not (plugin / f"{name}.uplugin").is_file():
                    errors.append(f"Missing .uplugin in {plugin.relative_to(ROOT)}")
                if not (plugin / "level_manifest.json").is_file():
                    warnings.append(f"Missing level_manifest.json in {plugin.relative_to(ROOT)}")

    for w in warnings:
        print(f"[WARN] {w}")
    for e in errors:
        print(f"[FAIL] {e}", file=sys.stderr)

    if errors:
        print(f"\nUE layout check FAILED with {len(errors)} error(s).", file=sys.stderr)
        return 1

    print(f"UE layout check PASSED ({len(warnings)} legacy warning(s)).")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Validate MarisSim UE asset layout.")
    parser.add_argument("--strict", action="store_true", help="Treat legacy ManifoldComparison assets as errors.")
    args = parser.parse_args()
    return check_layout(strict=args.strict)


if __name__ == "__main__":
    raise SystemExit(main())
