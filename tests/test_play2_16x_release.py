"""Release identity, packet integrity and separation from the previous 16x fixture."""
import hashlib
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "python")]
from marissim.sonar.paths import CORE

sys.path.insert(0, str(CORE / "bindings/python"))
from sim2real.tu160_sim2real.release import frozen
from sim2real.tu160_sim2real.replay import granular
from sim2real.tu160_sim2real.release import native_bundle
from sim2real.tu160_sim2real.release import release
from sim2real.tu160_sim2real.replay import subdelay as replay
from sim2real.tu160_sim2real.tracks.domain import sha


class ReleaseTests(unittest.TestCase):
    def test_frozen_identity(self):
        d = json.loads((ROOT / "configs/sim2real/tu160.json").read_text())
        self.assertEqual(d, release.descriptor())
        self.assertEqual(d["status"], "FROZEN_USER_DESIGNATED")
        self.assertEqual(d["technical_assessment"], "NOT_ALL_PASSED")
        self.assertEqual((d["tag"], d["core_tag"]), ("v15", "marissim/v15"))
        self.assertEqual(d["previous"]["tag"], "v13.5")
        self.assertRegex(d["inventory_sha256"], r"^[0-9a-f]{64}$")
        self.assertEqual(d["profile_sha256"], sha(granular.PLAN))
        self.assertEqual(d["profile_sha256"], frozen.PROFILE)
        self.assertEqual(set(d["splits"]), set(frozen.SPLITS))
        for split, count in zip(frozen.SPLITS, [541, 175, 2098]):
            s = d["splits"][split]
            self.assertEqual(s["frames"], count)
            for key in ("native_fixture_sha256", "input_lock", "channels_sha256", "display_sha256", "extra_sha256"):
                self.assertRegex(s[key], r"^[0-9a-f]{64}$")
            ids = replay.base.SPLITS[split][1]
            self.assertEqual(s["reset_ids"], [i for i, reset in zip(ids, frozen.resets(ids)) if reset])
        for key in ("frames", "reset_ids", "display_sha256", "channels_sha256"):
            self.assertEqual(d["splits"]["fit"][key], granular.load()["reference"][key])

    def test_wrong_profile_and_domain_fail_before_export(self):
        for profile, domain in [("granular", "legacy"), ("unknown", "extended")]:
            with self.assertRaises(ValueError):
                native_bundle.source_inputs("fit", domain, None, profile)
        with patch.object(frozen, "PROFILE", "0" * 64), self.assertRaises(ValueError):
            frozen.setup()
        with patch.object(frozen, "inputs", return_value={"split": "transfer"}):
            with self.assertRaises(ValueError):
                release.verify_inputs("transfer", {"input_lock": release.digest({"split": "fit"})})

    def test_inventory_rejects_changed_missing_extra_and_redirected_files(self):
        with TemporaryDirectory() as tmp:
            folder = Path(tmp).resolve()
            record = folder / "capture.json"
            record.write_text("original")
            index = folder / "SHA256SUMS"
            index.write_text(sha(record) + "  capture.json\n")
            digest = sha(index)
            self.assertEqual(release.verify_inventory(folder, digest), 1)
            record.write_text("changed")
            with self.assertRaises(ValueError):
                release.verify_inventory(folder, digest)
            record.unlink()
            with self.assertRaises(ValueError):
                release.verify_inventory(folder, digest)
            record.write_text("original")
            extra = folder / "shadow"
            extra.write_text("original")
            with self.assertRaises(ValueError):
                release.verify_inventory(folder, digest)
            extra.unlink()
            extra.symlink_to(record)
            with self.assertRaises(ValueError):
                release.verify_inventory(folder, digest)

    def test_ping_identity_raw_orientation_and_gain(self):
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder / "frames").mkdir()
            raw = dict(raw_id=4, time_s=1.25, next_ping=1, reset=True, seed=42)
            data = {k: np.zeros(shape, dtype=dtype) for k, (dtype, shape) in release.LAYOUT.items()}
            a = data["noisy_display"]
            a[0, 0] = 255
            pose = np.eye(4)
            packet, image = folder / "frames/0004.npz", folder / "0004.png"
            np.savez(packet, **raw, **data, pose=pose)
            row = dict(**raw, sha256=frozen.hashes(data), file_hash=sha(packet))
            Image.fromarray(a[::-1]).save(image)
            np.testing.assert_array_equal(release.verify_packet(folder, row, pose, raw), a)
            with self.assertRaises(ValueError):
                release.verify_packet(folder, row, pose, raw | {"next_ping": 2})
            with self.assertRaises(ValueError):
                release.verify_packet(folder, row, pose * 2, raw)
            with self.assertRaises(ValueError):
                release.verify_packet(folder, row | {"sha256": row["sha256"] | {"noisy_gain": "wrong"}}, pose, raw)
            Image.fromarray(a).save(image)
            with self.assertRaises(ValueError):
                release.verify_packet(folder, row, pose, raw)

            Image.fromarray(a[::-1]).save(image)
            for variant in [data["free_gain"].view(np.uint32), data["free_gain"].reshape(1, 352)]:
                np.savez(packet, **(data | {"free_gain": variant}), **raw, pose=pose)
                with self.assertRaisesRegex(ValueError, "layout"):
                    release.verify_packet(folder, row | {"file_hash": sha(packet)}, pose, raw)

    def test_inherited_ue_inputs_are_pinned_before_export(self):
        with patch.object(frozen, "inputs", return_value={"changed": "inherited settings"}):
            with self.assertRaisesRegex(ValueError, "changed source"):
                native_bundle.source_inputs("test", "extended", [105], "granular")

    @unittest.skipUnless((CORE / "build/acoustic_pair.json").is_file() and replay.fixture.MESH.is_file()
                         and replay.base.DECODER.is_file(), "requires laboratory geometry and paired runtime")
    def test_bundle_uses_the_selected_effective_configuration(self):
        with TemporaryDirectory() as tmp:
            for profile in (None, "granular"):
                bundle = native_bundle.verify(native_bundle.export(
                    Path(tmp) / str(profile), split="transfer", frames=[5], profile=profile))
                self.assertEqual(bundle.get("profile"), profile)
                self.assertEqual([r["raw_id"] for r in bundle["timeline"]], [4, 5])
                self.assertEqual([r["reset"] for r in bundle["timeline"]], [True, False])
                self.assertEqual([r["selected"] for r in bundle["timeline"]], [False, True])
                (_, _, cfg, adv, _), inputs = native_bundle.source_inputs("transfer", "extended", [5], profile)
                self.assertEqual(inputs, bundle["input_manifest"])
                self.assertAlmostEqual(bundle["receiver"]["gamma"], cfg.receiver.gamma, places=5)
                self.assertEqual(bundle["advanced"]["base"]["kaiser_beta"], adv.kaiser_beta)
                if profile:
                    self.assertEqual(inputs["calibration"], "fit")
                    self.assertEqual(inputs["split"], "transfer")
                    self.assertEqual(inputs["coverage"]["missing"], 0)
                    for key in ("timeline", "receiver"):
                        changed = json.loads(json.dumps(bundle))
                        del changed["bundle_id"]
                        if key == "timeline":
                            changed["timeline"][1]["reset"] = True
                        else:
                            changed["receiver"]["gamma"] += 0.1
                        raw = json.dumps(changed, sort_keys=True, separators=(",", ":"), allow_nan=False).encode()
                        changed["bundle_id"] = hashlib.sha256(raw).hexdigest()
                        path = Path(tmp) / profile / "altered.json"
                        path.write_text(json.dumps(changed))
                        with self.assertRaisesRegex(ValueError, "Changed granular"):
                            native_bundle.verify(path)
