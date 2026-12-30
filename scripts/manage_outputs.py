#!/usr/bin/env python3
"""Create runs, promote individual runs, or retire an explicitly named version."""

import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import uuid

ROOT = Path(__file__).resolve().parents[1]
OUTPUTS = ROOT / "outputs"
ARCHIVE = Path("/data/MarisSim_Archive")
VERSION = re.compile(r"(?:lookdev-)?v[0-9]+(?:\.[0-9]+)*")


def version(value):
    if not VERSION.fullmatch(value):
        raise ValueError("Expected a version such as v13.2 or lookdev-v1.0")
    return value


def directory(path):
    if path.resolve() != path or (path.exists() and not path.is_dir()):
        raise ValueError(f"Expected a real directory: {path}")
    return path


def run_path(name):
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]*", name):
        raise ValueError("Run ID must be a single name")
    return directory(OUTPUTS / "runs" / name)


def local_link(root, path, target):
    # A link can resolve inside the run only because it leaves and re-enters
    # through its old name. Such a link would break after a rename.
    if target.is_absolute():
        return False
    cursor = path.parent
    for part in target.parts:
        cursor = (cursor / part).resolve(strict=True)
        if not cursor.is_relative_to(root):
            return False
    return True


def manifest(root):
    """Only self-contained trees can be moved without dangling references."""
    tree = {}
    for base, dirs, files in os.walk(root, onerror=raise_error):
        for name in dirs + files:
            path = Path(base) / name
            info = path.lstat()
            key = path.relative_to(root)
            if path.is_symlink():
                target = path.readlink()
                if not local_link(root, path, target):
                    raise ValueError(f"Materialize external link first: {path}")
                tree[key] = ("link", str(target))
            elif stat.S_ISDIR(info.st_mode):
                tree[key] = ("dir",)
            elif stat.S_ISREG(info.st_mode) and info.st_nlink == 1:
                with path.open("rb") as stream:
                    tree[key] = ("file", hashlib.file_digest(stream, "sha256").hexdigest())
            else:
                raise ValueError(f"Resolve hard link or special file first: {path}")
    return tree


def raise_error(error):
    raise error


def move(src, dst, *, dry_run=False, tag=None):
    directory(src)
    directory(dst)
    if not src.is_dir():
        raise FileNotFoundError(src)
    if dst.exists():
        raise FileExistsError(dst)
    print(f"{src} -> {dst}")
    if dry_run:
        return
    if tag is not None:
        ref = "refs/tags/" + tag
        subprocess.run(["git", "check-ref-format", ref], cwd=ROOT, check=True)
        if subprocess.check_output(["git", "cat-file", "-t", ref], cwd=ROOT).strip() != b"tag":
            raise ValueError("Create an annotated release tag first")
        subprocess.run(["git", "rev-parse", "--verify", "--quiet", ref + "^{commit}"],
                       cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
    if dst.is_relative_to(ARCHIVE) and not ARCHIVE.parent.is_mount():
        raise ValueError(f"Archive volume is not mounted: {ARCHIVE.parent}")
    expected = manifest(src)
    dst.parent.mkdir(parents=True, exist_ok=True)
    if src.stat().st_dev == dst.parent.stat().st_dev:
        src.rename(dst)
        return
    # Stage on the target filesystem. Never remove the source on a failed copy.
    with tempfile.TemporaryDirectory(dir=dst.parent, prefix=".copy-") as tmp:
        staged = Path(tmp) / "tree"
        shutil.copytree(src, staged, symlinks=True)
        if manifest(staged) != expected or manifest(src) != expected:
            raise ValueError("Source changed or copy failed verification")
        if dst.exists() or dst.is_symlink():
            raise FileExistsError(dst)
        staged.rename(dst)
    subprocess.run(["sync", "-f", str(dst)], check=True)
    shutil.rmtree(src)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    cmds = parser.add_subparsers(dest="action", required=True)
    new = cmds.add_parser("new", help="Print the path of a new empty run")
    new.add_argument("id", nargs="?", default="run-" + uuid.uuid4().hex[:12])
    finish = cmds.add_parser("finish", help="Close one stopped run")
    finish.add_argument("id")
    target = finish.add_mutually_exclusive_group(required=True)
    target.add_argument("--baseline", metavar="VERSION")
    target.add_argument("--history", metavar="VERSION")
    finish.add_argument("--dry-run", action="store_true")
    archive = cmds.add_parser("archive", help="Retire an entire version after tagging")
    archive.add_argument("version", nargs="?")
    archive.add_argument("--tag", help="Annotated release tag (default archive/<version>)")
    archive.add_argument("--dry-run", action="store_true")
    args = parser.parse_args()
    try:
        if args.action == "new":
            path = run_path(args.id)
            path.mkdir(parents=True)
            print(path)
        elif args.action == "finish":
            src = run_path(args.id)
            parent = (OUTPUTS / version(args.baseline) if args.baseline is not None
                      else ARCHIVE / "outputs" / version(args.history))
            move(src, parent / args.id, dry_run=args.dry_run)
        elif args.version is None:
            if not args.dry_run:
                parser.error("archive requires an explicit version")
            if directory(OUTPUTS).exists():
                for path in sorted(OUTPUTS.iterdir()):
                    if VERSION.fullmatch(path.name):
                        move(path, ARCHIVE / path.name, dry_run=True)
        else:
            name = version(args.version)
            move(OUTPUTS / name, ARCHIVE / name, dry_run=args.dry_run,
                 tag=args.tag or "archive/" + name)
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
