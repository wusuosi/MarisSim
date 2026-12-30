"""Offline tests with a disposable Git index and isolated output trees."""

import contextlib
import io
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import check_repo_hygiene as hygiene
import manage_outputs as outputs


class Sandbox(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.out = self.root / "outputs"
        self.archive = self.root / "archive"
        for module, name, value in [
            (outputs, "ROOT", self.root), (hygiene, "ROOT", self.root),
            (outputs, "OUTPUTS", self.out), (outputs, "ARCHIVE", self.archive),
        ]:
            swap = patch.object(module, name, value)
            swap.start()
            self.addCleanup(swap.stop)

    def git(self, *args):
        return subprocess.run(["git", *args], cwd=self.root, check=True,
                              stdout=subprocess.PIPE)

    def cli(self, *args):
        with patch.object(sys, "argv", ["manage_outputs.py", *args]), \
                contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            outputs.main()


class GitGuard(Sandbox):
    def setUp(self):
        super().setUp()
        self.git("init", "-q")
        shutil.copy(ROOT / ".gitignore", self.root)
        self.git("add", ".gitignore")

    def test_forced_local_files(self):
        paths = [
            "AGENTS.md", ".agents/private", "environments/staging/item",
            "真实数据/帧.png", "outputs/runs/a/x", "surprise/new", "python/data/foo",
            "ROADMAP.md", "SIMULATION_SPEC.md", "README.local.md", "docs/HISTORY_INDEX.md",
            "configs/sim2real/visual_blind_prompt.md", "python/README.md", "tests/note.MD",
            "scripts/log.MarkDown", "scripts/private.mdx",
            "scripts/result.npz", "tests/run\ntrial.log", "docs/old.md",
            "unreal/Plugins/MarisEnv_Test/Content/Meshes/huge.uasset",
        ]
        for name in paths + ["scripts/example.py", "README.md"]:
            p = self.root / name
            p.parent.mkdir(parents=True, exist_ok=True)
            p.touch()
        for name in paths:
            if Path(name).suffix.lower() in {".md", ".mdx", ".markdown"}:
                self.assertTrue(hygiene.blocked(name))
                self.git("check-ignore", "-q", "--", name)
        self.git("add", "README.md")
        self.git("add", "-f", ".")
        for staged in [True, False]:
            errors = list(hygiene.index_errors(staged))
            self.assertEqual(len(errors), len(paths))
            for name in paths:
                self.assertTrue(any(repr(name) in error for error in errors), name)

    def test_deletion_of_disallowed_path_is_permitted(self):
        (self.root / "AGENTS.md").touch()
        self.git("add", "-f", "AGENTS.md")
        self.git("-c", "user.name=Test", "-c", "user.email=test@example.org",
                 "commit", "-qm", "fixture")
        self.git("rm", "-q", "AGENTS.md")
        self.assertEqual(list(hygiene.index_errors(True)), [])

    def test_push_checks_intermediate_commits_and_allows_cleanup(self):
        def commit():
            self.git("-c", "user.name=Test", "-c", "user.email=test@example.org",
                     "commit", "-qm", "fixture")
            return self.git("rev-parse", "HEAD").stdout.decode().strip()

        (self.root / "README.md").touch()
        self.git("add", "README.md")
        base = commit()
        (self.root / "private.MD").touch()
        self.git("add", "-f", "private.MD")
        internal = commit()
        self.git("rm", "-q", "private.MD")
        clean = commit()
        zeros = "0" * len(base)

        def check(new, old):
            return list(hygiene.push_errors("origin", [f"HEAD {new} refs/heads/main {old}"]))

        self.assertIn(internal[:12], check(clean, base)[0])
        self.assertEqual(check(clean, internal), [])
        self.assertEqual(check(zeros, internal), [])
        self.git("update-ref", "refs/remotes/origin/main", internal)
        self.assertEqual(check(clean, zeros), [])
        self.assertIn("private.MD", check(internal, zeros)[0])

    def test_output_layout(self):
        self.assertEqual(list(hygiene.output_errors()), [])
        for name in ("runs/task", "benchmarks", "v13.2", "lookdev-v1.0"):
            (self.out / name).mkdir(parents=True)
        self.assertEqual(list(hygiene.output_errors()), [])
        (self.out / "runs/stray.log").touch()
        (self.out / "history").mkdir()
        (self.out / "v99").symlink_to(self.out / "benchmarks")
        (self.out / "v13.2/missing").symlink_to("unknown")
        (self.out / "v13.2/old").symlink_to("../benchmarks")
        self.assertEqual(len(list(hygiene.output_errors())), 5)


class Lifecycle(Sandbox):
    def setUp(self):
        super().setUp()
        self.cli("new", "test")
        self.run_dir = self.out / "runs/test"
        (self.run_dir / "data").write_bytes(b"sample")

    def test_dry_run_and_promotion(self):
        self.cli("finish", "test", "--baseline", "v13.2", "--dry-run")
        self.assertFalse((self.out / "v13.2").exists())
        self.cli("finish", "test", "--baseline", "v13.2")
        self.cli("archive", "--dry-run")
        self.assertFalse(self.archive.exists())
        self.assertEqual((self.out / "v13.2/test/data").read_bytes(), b"sample")
        self.cli("new", "test")
        with self.assertRaises(SystemExit):
            self.cli("finish", "test", "--baseline", "v13.2")
        self.assertTrue(self.run_dir.exists())

    def test_invalid_names_and_reserved_roots(self):
        for name in ("", ".", "..", "../benchmarks", "/tmp/leak", "a/b", "test"):
            with self.subTest(name=name), self.assertRaises(SystemExit):
                self.cli("new", name)
        for name in ("benchmarks", "runs", "v1/..", "history"):
            with self.subTest(name=name), self.assertRaises(SystemExit):
                self.cli("archive", name)
        self.assertFalse(self.archive.exists())

    def test_symlink_parent_external_and_hard_links(self):
        (self.out / "v1").symlink_to(self.root)
        with self.assertRaises(SystemExit):
            self.cli("finish", "test", "--baseline", "v1")
        alias = self.run_dir / "alias"
        alias.symlink_to("../../runs")
        with self.assertRaises(SystemExit):
            self.cli("finish", "test", "--baseline", "v2")
        alias.unlink()
        alias.symlink_to("../../runs/test/data")
        self.assertTrue(alias.is_file())
        with self.assertRaises(SystemExit):
            self.cli("finish", "test", "--baseline", "v2")
        alias.unlink()
        os.link(self.run_dir / "data", self.root / "shared")
        with self.assertRaises(SystemExit):
            self.cli("finish", "test", "--baseline", "v2")

    def test_release_gate(self):
        self.git("init", "-q")
        self.git("-c", "user.name=Test", "-c", "user.email=test@example.org",
                 "commit", "--allow-empty", "-qm", "fixture")
        self.cli("finish", "test", "--baseline", "v2")
        self.git("tag", "archive/v2")
        with self.assertRaises(SystemExit):
            self.cli("archive", "v2")
        self.assertTrue((self.out / "v2").is_dir())
        self.git("-c", "user.name=Test", "-c", "user.email=test@example.org",
                 "tag", "-a", "release/v2", "-m", "release")
        with patch.object(Path, "is_mount", return_value=True):
            self.cli("archive", "v2", "--tag", "release/v2")
        self.assertEqual((self.archive / "v2/test/data").read_bytes(), b"sample")

    def test_copy_failure_keeps_source(self):
        if not Path("/dev/shm").is_dir() or Path("/dev/shm").stat().st_dev == self.root.stat().st_dev:
            self.skipTest("requires a second filesystem")
        with tempfile.TemporaryDirectory(dir="/dev/shm") as tmp:
            dst = Path(tmp) / "result"
            with patch.object(shutil, "copytree", side_effect=OSError("disk full")):
                with self.assertRaises(OSError):
                    outputs.move(self.run_dir, dst)
            self.assertTrue(self.run_dir.is_dir())
            self.assertFalse(dst.exists())
            (self.run_dir / "alias").symlink_to("data")
            outputs.move(self.run_dir, dst)
            self.assertFalse(self.run_dir.exists())
            self.assertEqual((dst / "alias").read_bytes(), b"sample")
