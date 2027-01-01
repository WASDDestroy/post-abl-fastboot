#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
"""Compile isolated yupei libraries against Mu/CLO headers. No link, firmware or device."""
import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PLATFORMS = ROOT / "src_overlay/Platforms"
DEVICE = PLATFORMS / "PakalaPkg/Device/xiaomi-yupei"
QCOM = PLATFORMS / "QcomModulePkg"
PROBE = """#include <Uefi.h>
#include "PablBatteryCheck.h"
_Static_assert(FixedPcdGet32(PcdPablBatteryFallbackMv) == 3500U, "yupei fallback");
_Static_assert(FixedPcdGetBool(EnableBatteryVoltageCheck), "battery check disabled");
_Static_assert(FixedPcdGet64(PcdSystemMemorySize) == 0x200000000ULL, "RAM baseline");
_Static_assert(FixedPcdGet32(PcdMipiFrameBufferWidth) == 3200U, "framebuffer width");
_Static_assert(FixedPcdGet32(PcdMipiFrameBufferHeight) == 2136U, "framebuffer height");
_Static_assert(CHARGER_EX_REVISION == 0x10003, "review ChargerEx revision");
_Static_assert(sizeof(EFI_CHARGER_EX_FLASH_INFO) == 12, "flash info size");
_Static_assert(OFFSET_OF(EFI_CHARGER_EX_FLASH_INFO, bCanFlash) == 0, "permission");
_Static_assert(OFFSET_OF(EFI_CHARGER_EX_FLASH_INFO, BattCurrVoltage) == 4, "voltage");
_Static_assert(OFFSET_OF(EFI_CHARGER_EX_FLASH_INFO, BattRequiredVoltage) == 8, "threshold");
PABL_BATTERY_RESULT EFIAPI Probe(EFI_CHARGER_EX_FLASH_INFO *Info) {
  return PablCheckBattery(Info);
}
"""


DSC = """[Defines]
  PLATFORM_NAME = YupeiCheck
  PLATFORM_GUID = 8C8BB563-9AE4-49BF-B295-13B76DAA9115
  PLATFORM_VERSION = 0.1
  DSC_SPECIFICATION = 0x00010005
  OUTPUT_DIRECTORY = Build
  SUPPORTED_ARCHITECTURES = AARCH64
  BUILD_TARGETS = RELEASE
  SKUID_IDENTIFIER = DEFAULT

[Components]
  Library/PlatformMemoryMapLib/PlatformMemoryMapLib.inf
  Library/PlatformConfigurationMapLib/PlatformConfigurationMapLib.inf
  ChargerCheck/ChargerCheck.inf

!include PcdsFixedAtBuild.dsc.inc
"""

INF = """[Defines]
  INF_VERSION = 0x00010005
  BASE_NAME = ChargerCheck
  FILE_GUID = CDBBFB8E-8203-49AA-9BF5-DB3429EF5E26
  MODULE_TYPE = BASE
  VERSION_STRING = 1.0
  LIBRARY_CLASS = ChargerCheck

[Sources]
  ChargerCheck.c
  PablBatteryCheck.h

[Packages]
  MdePkg/MdePkg.dec
  ArmPkg/ArmPkg.dec
  MdeModulePkg/MdeModulePkg.dec
  AndromedaPkg/AndromedaPkg.dec
  QcomModulePkg/QcomModulePkg.dec

[Protocols]
  gChargerExProtocolGuid

[FixedPcd]
  gQcomTokenSpaceGuid.EnableBatteryVoltageCheck
  gArmTokenSpaceGuid.PcdSystemMemorySize
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferWidth
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferHeight
  gQcomTokenSpaceGuid.PcdPablBatteryFallbackMv
"""


def check(work, tmp):
    mu = work / "mu_aloha_platforms"
    core = mu / "MU_BASECORE"
    tools = core / "BaseTools"
    conf = tmp / "Conf"
    conf.mkdir()
    for name in ("target", "tools_def", "build_rule"):
        shutil.copyfile(tools / f"Conf/{name}.template", conf / f"{name}.txt")

    # Stage the overlay DEC and headers over Mu in the disposable workspace.
    andro = tmp / "AndromedaPkg"
    shutil.copytree(mu / "Platforms/AndromedaPkg/Include", andro / "Include")
    shutil.copytree(PLATFORMS / "AndromedaPkg/Include", andro / "Include", dirs_exist_ok=True)
    shutil.copyfile(PLATFORMS / "AndromedaPkg/AndromedaPkg.dec", andro / "AndromedaPkg.dec")
    shutil.copytree(DEVICE / "Library", tmp / "Library")
    pkg = tmp / "QcomModulePkg"
    shutil.copytree(work / "clo_abl_edk2/QcomModulePkg/Include", pkg / "Include")
    # Only the CLO protocol include tree is staged. Keep all GUID/PCD declarations.
    dec = (QCOM / "QcomModulePkg.dec").read_text(encoding="utf-8")
    start = dec.index("[Includes.common]")
    end = dec.index("[Guids.common]", start)
    dec = dec[:start] + "[Includes.common]\n  Include\n\n" + dec[end:]
    (pkg / "QcomModulePkg.dec").write_text(dec, encoding="utf-8")
    probe = tmp / "ChargerCheck"
    probe.mkdir()
    shutil.copyfile(QCOM / "Library/BootLib/PablBatteryCheck.h", probe / "PablBatteryCheck.h")
    (probe / "ChargerCheck.inf").write_text(INF, encoding="ascii")
    (probe / "ChargerCheck.c").write_text(PROBE, encoding="ascii")
    pcd = DEVICE / "PcdsFixedAtBuild.dsc.inc"
    shutil.copyfile(pcd, tmp / pcd.name)
    (tmp / "Check.dsc").write_text(DSC, encoding="ascii")

    env = dict(os.environ, WORKSPACE=str(tmp), EDK_TOOLS_PATH=str(tools), CONF_PATH=str(conf),
               PACKAGES_PATH=f"{core}:{mu}/Platforms", PYTHON_COMMAND=sys.executable,
               PYTHONPATH=str(tools / "Source/Python"), PYTHONDONTWRITEBYTECODE="1",
               PATH=f"{tools}/Source/C/bin:{tools}/BinWrappers/PosixLike:{os.environ['PATH']}")
    subprocess.run([sys.executable, tools / "Source/Python/build/build.py", "-p", "Check.dsc",
                    "-a", "AARCH64", "-t", "CLANGPDB", "-b", "RELEASE", "-n", "2"],
                   cwd=tmp, env=env, check=True)
    out = tmp / "Build/RELEASE_CLANGPDB/AARCH64"
    for name in ("PlatformMemoryMapLib", "PlatformConfigurationMapLib", "ChargerCheck"):
        libs = list(out.rglob(f"OUTPUT/{name}.lib"))
        if len(libs) != 1 or not libs[0].stat().st_size:
            raise RuntimeError(f"Missing or ambiguous output for {name}")
        print(f"PASS {name} (AARCH64 RELEASE CLANGPDB)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work", type=Path, default=os.environ.get("WORK_DIR", "~/edkii_tb522_work"))
    work = parser.parse_args().work.expanduser().resolve()
    if re.match(r"^/mnt/[a-zA-Z]/", str(work)):
        parser.error("Use the WSL ext4 workspace")
    with tempfile.TemporaryDirectory(dir=work, prefix="yupei-check-") as tmp:
        check(work, Path(tmp))


if __name__ == "__main__":
    main()
