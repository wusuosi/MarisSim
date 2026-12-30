#!/usr/bin/env python3
"""Check the index, local outputs or commits about to be published."""

import argparse
import os
from pathlib import Path
import subprocess
import sys

from manage_outputs import VERSION, local_link

ROOT = Path(__file__).resolve().parents[1]
DIRECTORIES = set(".githooks assets benchmarks configs docs python runtime scripts tests third_party unreal".split())
FILES = {".gitignore", ".gitmodules", "LICENSE", "README.md", "requirements.txt"}
LOCAL = {"README.local.md", "ROADMAP.md", "SIMULATION_SPEC.md", ".git", ".agents", "AGENTS.md", ".venv", ".ruff_cache", ".pytest_cache",
         "__pycache__", "acoustic_core", "environments", "outputs", "真实数据"}
PROTECTED = {"agents.md", ".agents", "environments", "outputs", "真实数据", "data",
             "datasets", "dataset", "__pycache__", "binaries", "intermediate", "saved",
             "deriveddatacache", "target", "build", ".venv"}
ARTIFACTS = set("""
.npz .npy .pt .pth .ckpt .safetensors .onnx .bin .bag .pcd .ply .obj .fbx .glb
.mp4 .avi .mov .mkv .wav .png .jpg .jpeg .webp .exr .tif .tiff .bmp .gif
.log .pyc .so .o .a .ptx .zip .gz .tar .7z .rar .pdf .parquet .h5 .csv
""".split())


def private_markdown(name):
    return name != "README.md" and name.lower().endswith((".md", ".mdx", ".markdown"))


def blocked(name):
    path = Path(name)
    top = path.parts[0]
    if len(path.parts) == 1:
        return name not in FILES
    if top not in DIRECTORIES or any(p.casefold() in PROTECTED for p in path.parts):
        return True
    if top == "assets":
        return path.suffix.lower() not in {".gif", ".png", ".jpg", ".jpeg"}
    if top == "docs" or private_markdown(name):
        return True
    if name in {"configs/sim2real/play2_camera.csv", "configs/sim2real/play5_camera.csv"}:
        return False
    if path.match("unreal/Plugins/*/Resources/UI/thumb_*") and path.suffix in {".png", ".jpg"}:
        return False
    return path.suffix.lower() in ARTIFACTS


def index_errors(staged):
    args = (["diff", "--cached", "--name-only", "--diff-filter=ACMRT", "-z"]
            if staged else ["ls-files", "-z"])
    raw = subprocess.check_output(["git", *args], cwd=ROOT)
    if not raw:
        return
    # Also catch forced additions under ignored heavy asset and build paths.
    result = subprocess.run(["git", "check-ignore", "--no-index", "--stdin", "-z"],
                            cwd=ROOT, input=raw, stdout=subprocess.PIPE)
    if result.returncode not in (0, 1):
        raise SystemExit(result.returncode)
    ignored = set(result.stdout.split(b"\0"))
    for encoded in raw.rstrip(b"\0").split(b"\0"):
        name = os.fsdecode(encoded)
        if encoded in ignored or blocked(name):
            yield f"unregistered or local-only Git path: {name!r}"


def push_errors(remote, updates):
    """Check each outgoing snapshot, including files deleted before the tip."""
    checked = set()
    for update in updates:
        _, new, dest, old = update.split()
        if not new.strip("0"):  # Deleting a ref sends no commits.
            continue
        exclude = ["^" + old] if old.strip("0") else ["--not", "--remotes=" + remote]
        commits = subprocess.check_output(
            ["git", "rev-list", new, *exclude], cwd=ROOT, text=True
        ).splitlines()
        # Also inspect the target of a new tag pointing at an existing commit.
        for commit in [new, *commits]:
            if commit in checked:
                continue
            checked.add(commit)
            files = subprocess.check_output(
                ["git", "ls-tree", "-rz", "--name-only", commit], cwd=ROOT
            )
            for path in files.split(b"\0"):
                name = os.fsdecode(path)
                if private_markdown(name):
                    yield f"{dest} would publish {name!r} in {commit[:12]}. Only root README.md is public."
                    return


def output_errors():
    outputs = ROOT / "outputs"
    if outputs.is_symlink() or (outputs.exists() and not outputs.is_dir()):
        yield "outputs must be a real directory"
    elif outputs.exists():
        for child in outputs.iterdir():
            if child.is_symlink() or not child.is_dir() or (
                child.name not in {"runs", "benchmarks", "baselines"} and not VERSION.fullmatch(child.name)
            ):
                yield f"unexpected output entry: {child.name!r}"
            elif child.name == "baselines" or VERSION.fullmatch(child.name):
                # Never follow directory links into another baseline or archive.
                for base, dirs, files in os.walk(child):
                    for name in dirs + files:
                        path = Path(base) / name
                        if path.is_symlink():
                            try:
                                if local_link(child, path, path.readlink()):
                                    continue
                            except (OSError, RuntimeError):
                                pass
                            yield f"broken or external baseline link: {path}"
            elif child.name == "runs":
                for run in child.iterdir():
                    if run.is_symlink() or not run.is_dir():
                        yield f"expected a run directory: {run.name!r}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--staged", action="store_true", help="Check staged changes only")
    parser.add_argument("--all", action="store_true", help="Check index, worktree root and outputs")
    parser.add_argument("--outputs", action="store_true", help="Check local output layout")
    parser.add_argument("--pre-push", metavar="REMOTE", help="Check outgoing refs from Git on stdin")
    args = parser.parse_args()
    if not any(vars(args).values()):
        parser.error("choose --staged, --all, --outputs or --pre-push")
    errors = []
    if args.pre_push:
        errors.extend(push_errors(args.pre_push, sys.stdin))
    if args.staged or args.all:
        errors.extend(index_errors(not args.all))
    if args.all:
        for entry in ROOT.iterdir():
            if entry.name not in DIRECTORIES | FILES | LOCAL:
                errors.append(f"unregistered root entry: {entry.name!r}")
    if args.outputs or args.all:
        errors.extend(output_errors())
    for error in errors:
        print(f"BLOCKED: {error}", file=sys.stderr)
    if errors:
        return 1
    print("Repository hygiene OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
