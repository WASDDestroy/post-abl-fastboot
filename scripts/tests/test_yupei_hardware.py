"""Offline Pad 8 NOSB image tests against the pinned .12 firmware."""
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import yupei_hardware as hw
import verify_rebuilt_images as vi


class Profile(unittest.TestCase):
    def test_analysis_only_build_disabled(self):
        cfg = hw.device_config.load_device_spec(hw.SPEC)
        cfg["analysis_only"] = True
        with self.assertRaisesRegex(ValueError, "Build disabled"):
            hw.device_config.emit_shell_env(cfg)

    def test_source_digest_checked_before_patch(self):
        with self.assertRaisesRegex(hw.ex.BaselineMismatchError, "source SHA-256"):
            hw.ex.apply_strict_configured_patches(
                "PmicDxe", b"changed", [["0x0", "00"]], "0" * 64, hw.VERSION,
                expected_source_sha256=hw.SOURCES["PmicDxe"])

    def test_reviewed_sites(self):
        plan = hw.profile(hw.device_config.load_device_spec(hw.SPEC))
        self.assertEqual(sum(map(len, plan["dxe_binary_patches"].values())), 25)
        for name, sites in hw.SITES.items():
            patches = plan["dxe_binary_patches"][name]
            self.assertEqual([int(offset, 16) for offset, _ in patches], [site[0] for site in sites])
            for (pc, _, action, _), (_, code) in zip(sites, patches):
                with self.subTest(driver=name, offset=pc):
                    self.assertEqual(hw.encode(pc, action), bytes.fromhex(code))

    def test_unreviewed_binary_patch_rejected(self):
        cfg = hw.device_config.load_device_spec(hw.SPEC)
        cfg["verify"]["dxe_binary_patches"] = {"ClockDxe": [{}]}
        with patch.object(hw.device_config, "load_device_spec", return_value=cfg):
            with self.assertRaisesRegex(ValueError, "unreviewed Post-ABL profile"):
                hw.stock_manifest()

    def test_missing_or_duplicate(self):
        record = {"guid": "g", "sections": [{"type": 16, "data": b"PE"}]}
        with self.assertRaisesRegex(ValueError, "duplicate GUID"):
            hw.section([record, record], "g", 16)
        with self.assertRaisesRegex(ValueError, "one section"):
            hw.section([record], "g", 19)
        record["sections"] *= 2
        with self.assertRaisesRegex(ValueError, "one section"):
            hw.section([record], "g", 16)


@unittest.skipUnless(hw.CACHE.is_dir(), "extract the .12 cache first")
class Staging(unittest.TestCase):
    def test_extra_or_modified_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp) / "device"
            shutil.copytree(hw.CACHE, tree)
            hw.check_tree(tree)
            extra = tree / "Binaries/Extra.efi"
            extra.write_bytes(b"extra")
            with self.assertRaisesRegex(ValueError, "unexpected staged"):
                hw.check_tree(tree)
            extra.unlink()
            next(tree.rglob("ClockDxe.efi")).write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError, "unreviewed staged"):
                hw.check_tree(tree)


IMAGE = Path(os.environ.get("YUPEI_IMAGE", hw.ex.ROOT / "output/target/product" / hw.SPEC
                            / "nosb_debug/images/uefi_yupei_nosb_v4.img"))


@unittest.skipUnless(IMAGE.is_file(), "build the .12 NOSB image first")
class FinalImage(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.manifest = hw.stock_manifest()
        # Re-read the same verified binaries for each mutation on a local
        # filesystem. Thousands of small reads over WSL/DrvFS are expensive.
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cache = Path(tmp.name) / "cache"
        shutil.copytree(hw.CACHE, cache)
        cache_patch = patch.object(hw, "CACHE", cache)
        cache_patch.start()
        cls.addClassCleanup(cache_patch.stop)
        cls.boot = vi.parse_bootimg(IMAGE)
        cls.outer, cls.inner, _ = vi.extract_inner_fv(cls.boot["payload"][112:])

    def setUp(self):
        cache = patch.object(hw, "stock_manifest", return_value=self.manifest)
        cache.start()
        self.addCleanup(cache.stop)

    def test_only_reviewed_deltas(self):
        result = hw.verify_image(self.boot, self.outer, self.inner)
        self.assertEqual(result["total_driver_count"], 63)
        self.assertEqual(result["stock_driver_count"], 55)
        self.assertEqual(result["modified_driver_count"], 8)
        self.assertEqual(result["post_abl_sites"], 25)
        self.assertTrue(result["charger_unchanged"])
        self.assertEqual(result["depex_count"], 53)
        self.assertEqual(result["raw_resources"], 73)
        self.assertFalse(result["hardware_validated"])

    def test_each_driver_and_dependency(self):
        checked = {16: 0, 19: 0}
        for name, guid, _ in self.manifest["dxe_specs"]:
            entry = next(f for f in self.inner["files"] if f["guid"] == guid)
            for sec in entry["sections"]:
                kind = sec["type"]
                if kind not in checked:
                    continue
                checked[kind] += 1
                issue = "unexpected PE" if kind == 16 else "DEPEX"
                data = sec["data"]
                with self.subTest(driver=name, kind=kind), patch.dict(sec, data=data[:-1] + bytes([data[-1] ^ 1])):
                    with self.assertRaisesRegex(ValueError, name + " " + issue):
                        hw.audit(self.outer, self.inner)
        self.assertEqual(checked, {16: 63, 19: 53})

    def test_bad_apriori(self):
        f = next(f for f in self.inner["files"] if f["guid"] == hw.APRIORI)
        with patch.dict(f["sections"][0], data=bytes(85 * 16)):
            with self.assertRaisesRegex(ValueError, "APRIORI"):
                hw.audit(self.outer, self.inner)


if __name__ == "__main__":
    unittest.main()
