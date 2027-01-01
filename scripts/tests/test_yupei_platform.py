#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
"""Offline checks of the tracked yupei hardware manifests. No stock files required."""
import json
import sys
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PLATFORMS = ROOT / "src_overlay/Platforms"
PKG = PLATFORMS / "PakalaPkg"
DEVICE = PKG / "Device/xiaomi-yupei"
PREFIX = "$(PACKAGE_NAME)/Device/$(TARGET_DEVICE)/"
FB = "AndromedaPkg/Driver/SimpleFbDxe/SimpleFbDxe.inf"
FONT = "AndromedaPkg/Driver/FontDxe/FontDxe.inf"


def lines(path):
    for line in path.read_text(encoding="utf-8").splitlines():
        clean = line.split("#", 1)[0].strip()
        if clean:
            yield clean


def section(path, heading):
    active = False
    for line in lines(path):
        if line.startswith("["):
            active = line == f"[{heading}]"
        elif active:
            yield line


def infs(path):
    return [line.split()[1] for line in lines(path) if line.startswith("INF ")]


class PlatformTests(unittest.TestCase):
    def test_profile(self):
        cfg = json.loads((ROOT / "config/devices/sm8735/xiaomi-yupei.json").read_text(encoding="utf-8"))
        self.assertEqual((cfg["package"], cfg["device"]), (PKG.name, DEVICE.name))
        expected = {"ClockDxe", "QcomWDogDxe", "UFSDxe", "UsbConfigDxe", "SPMIDxe", "PmicDxe", "EXFG", "ButtonsDxe"}
        self.assertEqual(set(cfg["verify"]["dxe_binary_patches"]), expected)
        self.assertEqual(set(cfg["firmware_extract"]["patched_dxe_sha256"]), expected)
        self.assertEqual(cfg["platform_build_script"], "Platforms/PakalaPkg/PlatformBuildNoSb.py")
        self.assertEqual(set(cfg["firmware_extract"]["source_dxe_sha256"]), expected)
        self.assertIs(cfg["analysis_only"], False)
        self.assertIs(cfg["oem_profile"]["supports_no_avb"], True)
        self.assertIs(cfg["verify"].get("check_bds_linuxloader_only"), True)
        self.assertIs(cfg.get("experimental"), True)

    def test_experimental_profile_isolated_from_default_matrices(self):
        sys.path.insert(0, str(ROOT / "scripts"))
        import device_config

        spec = "sm8735/xiaomi-yupei"
        self.assertNotIn(spec, device_config.list_device_specs())
        self.assertIn(spec, device_config.list_device_specs(include_experimental=True))
        self.assertIn(spec, device_config.list_device_specs(include_analysis=True, include_experimental=True))

    def test_build_dispatcher_routes_yupei_to_final_nosb(self):
        def dispatch(*args):
            return subprocess.run(["bash", "scripts/build.sh", "--dry-run", *args],
                                  cwd=ROOT, capture_output=True, text=True)

        target = ("--target", "sm8735/xiaomi-yupei")
        result = dispatch(*target, "--clean")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertRegex(result.stdout, r"sm8735/xiaomi-yupei\s+CLEAN")
        self.assertNotEqual(dispatch(*target, "--incremental").returncode, 0)
        combined = dispatch("--target", "sm8735/xiaomi-yupei,ota_module", "--clean")
        self.assertEqual(combined.returncode, 0, combined.stderr)
        self.assertRegex(combined.stdout, r"sm8735/xiaomi-yupei\s+CLEAN")
        self.assertRegex(combined.stdout, r"ota_module\s+CLEAN")
        self.assertNotEqual(dispatch("--target", "all_devices,sm8735/xiaomi-yupei", "--clean").returncode, 0)
        default = dispatch("--target", "all_devices")
        self.assertEqual(default.returncode, 0, default.stderr)
        self.assertNotIn("xiaomi-yupei", default.stdout)
        listing = dispatch("--list-targets")
        self.assertEqual(listing.returncode, 0, listing.stderr)
        self.assertIn("sm8735/xiaomi-yupei", listing.stdout)

    def test_platform_includes_and_bindings(self):
        for dsc in (PKG / "Pakala.dsc", PKG / "PakalaNoSb.dsc"):
            with self.subTest(dsc=dsc.name):
                data = list(lines(dsc))
                for inc in ("Defines.dsc.inc", "DXE.dsc.inc", "PcdsFixedAtBuild.dsc.inc"):
                    self.assertEqual(data.count("!include " + PREFIX + inc), 1, inc)
                    self.assertTrue((DEVICE / inc).is_file())
                self.assertLess(data.index("!include QcomPkg/QcomPkg.dsc.inc"),
                                data.index("!include " + PREFIX + "PcdsFixedAtBuild.dsc.inc"))
                self.assertIn(FB, list(section(dsc, "Components.common")))
                libs = list(section(dsc, "LibraryClasses.common"))
                for lib in ("PlatformMemoryMapLib", "PlatformConfigurationMapLib"):
                    path = f"Library/{lib}/{lib}.inf"
                    bindings = [s for s in libs if s.startswith(lib + "|")]
                    self.assertEqual(bindings, [lib + "|" + PREFIX + path])
                    self.assertTrue((DEVICE / path).is_file())
        fdf = list(lines(PKG / "Pakala.fdf"))
        for inc in ("APRIORI.inc", "DXE.inc"):
            self.assertEqual(fdf.count("!include " + PREFIX + inc), 1)
        self.assertEqual(fdf.count("INF " + FB), 1)

    def test_component_lists(self):
        components = list(section(DEVICE / "DXE.dsc.inc", "Components.common"))
        packaged = infs(DEVICE / "DXE.inc")
        order = infs(DEVICE / "APRIORI.inc")
        fdf = list(lines(PKG / "Pakala.fdf"))
        self.assertIn("INF QcomModulePkg/Application/LinuxLoader/LinuxLoader.inf", fdf)
        self.assertEqual(list(section(DEVICE / "DXE.dsc.inc", "BuildOptions.common")),
                         ["*_CLANGPDB_AARCH64_CC_FLAGS = -DYUPEI_VADC"])
        for entries in (components, packaged, order):
            self.assertCountEqual(entries, set(entries))
        self.assertCountEqual(components, packaged)
        self.assertIn(FONT, components)
        self.assertIn(FONT, order)
        self.assertIn(FB, order)
        vendor = PREFIX + "Binaries/QcomPkg/Drivers/"
        self.assertEqual(sum(s.startswith(vendor) for s in components), 63)
        for path in order:
            if path.startswith(PREFIX):
                self.assertIn(path, components)
        # Check the .12 plan, not the firmware's actual dispatch order.
        for chain in (("DALSYSDxe", "HWIODxe", "UFSDxe"),
                      ("PmicGlinkDxe", "QcomChargerDxeLA", "ChargerExDxe"),
                      ("EXFG",), ("PmicDxe",), ("ButtonsDxe",), ("DiskIoDxe",),
                      ("PartitionDxe",), ("UsbfnDwc3Dxe",), ("UsbConfigDxe",), ("UsbDeviceDxe",)):
            paths = [vendor + name + "/" + name + ".inf" for name in chain]
            self.assertEqual([p for p in order if p in paths], paths)

    def test_battery_consumers(self):
        root = PLATFORMS / "QcomModulePkg/Library"
        for lib in ("BootLib", "FastbootLib"):
            path = root / lib / f"{lib}.inf"
            fixed = list(section(path, "FixedPcd"))
            self.assertEqual(fixed.count("gQcomTokenSpaceGuid.PcdPablBatteryFallbackMv"), 1)
            if lib == "BootLib":
                self.assertIn("gChargerExProtocolGuid", list(section(path, "Protocols")))
            else:
                self.assertIn("gQcomTokenSpaceGuid.EnableBatteryVoltageCheck", fixed)

    def test_device_pcd_sections(self):
        pcd = DEVICE / "PcdsFixedAtBuild.dsc.inc"
        fixed = list(section(pcd, "PcdsFixedAtBuild.common"))
        dynamic = list(section(pcd, "PcdsDynamicDefault.common"))
        keys = [line.split("|", 1)[0] for line in lines(pcd) if "|" in line]
        self.assertCountEqual(keys, set(keys))
        self.assertEqual(len(keys), len(fixed) + len(dynamic))
        self.assertIn("gQcomTokenSpaceGuid.PcdPablBatteryFallbackMv|3500", fixed)
        for prefix in ("", "Setup"):
            for name, value in (("VideoHorizontalResolution", 3200), ("VideoVerticalResolution", 2136),
                                ("ConOutColumn", 3200 // 8), ("ConOutRow", 2136 // 19)):
                self.assertIn(f"gEfiMdeModulePkgTokenSpaceGuid.Pcd{prefix}{name}|{value}", dynamic)


if __name__ == "__main__":
    unittest.main()
