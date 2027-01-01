#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
"""Run battery regressions on a host with cc, clang or zig. No firmware or ADB needed."""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
LIB = ROOT / "src_overlay/Platforms/QcomModulePkg/Library"
SHIM = ROOT / "tools/fastboot_ui_sim/shim/include"


def function(file, signature):
    source = (LIB / "BootLib" / file).read_text(encoding="utf-8")
    start = source.index("\n" + signature) + 1
    return source[start:source.index("\n}", start) + 2] + "\n"


def fixture():
    result = function("PablUiModel.c", "VOID\nPablUiFormatBatteryInfo (")
    result += function("UpdateCmdLine.c", "STATIC EFI_STATUS\nTargetCheckBatteryStatus (")
    result += function("UpdateCmdLine.c", "BOOLEAN\nTargetBatterySocOk (")
    # Keep only the decision block; never include a command handler or transport.
    src = (LIB / "FastbootLib/FastbootCmds.c").read_text(encoding="utf-8")
    pos = src.index("\nAcceptCmd (IN UINT64 Size, IN CHAR8 *Data)")
    flag = src.index("STATIC BOOLEAN IsFirstEraseFlash", pos)
    start = src.index("  if (FixedPcdGetBool (EnableBatteryVoltageCheck))", flag)
    end = src.index("\n  for (cmd = cmdlist;", start)
    result += "static void CheckBeforeDispatch(const char *Data) {\nUINT32 BatteryVoltage = 0;\n"
    result += src[flag:src.index(";", flag) + 1] + "\n" + src[start:end] + "\n}\n"
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC", "cc"), help="Compiler executable path")
    cc = parser.parse_args().cc
    compiler = [cc, "cc"] if Path(cc).stem.lower() == "zig" else [cc]
    token = "gQcomTokenSpaceGuid.PcdPablBatteryFallbackMv"
    profiles = ROOT / "src_overlay/Platforms"
    enabled = [p for p in profiles.glob("*/Device/*/PcdsFixedAtBuild.dsc.inc")
               if token in p.read_text(encoding="utf-8")]
    if len(enabled) != 1 or enabled[0].parent.name != "xiaomi-yupei":
        raise ValueError("Unexpected battery opt-in profiles")
    if token + "|3500\n" not in enabled[0].read_text(encoding="utf-8"):
        raise ValueError("Expected .12 unverified voltage")
    if token + "|0|UINT32|" not in (LIB.parent / "QcomModulePkg.dec").read_text(encoding="utf-8"):
        raise ValueError("Changed default battery policy")
    with tempfile.TemporaryDirectory() as temp:
        out = Path(temp)
        (out / "battery_functions.inc").write_text(fixture(), encoding="utf-8")
        exe = out / ("battery.exe" if os.name == "nt" else "battery")
        for mode, flags in ((3500, []), (0, []), (3500, ["-DYUPEI_VADC"])):
            subprocess.run([*compiler, "-std=c11", "-I", SHIM, "-I", LIB / "BootLib", "-I", out,
                            "-I", LIB.parent / "Include", *flags, f"-DTEST_FALLBACK_MV={mode}",
                            HERE / "battery.c", "-o", exe], check=True)
            subprocess.run([exe], check=True, timeout=15)


if __name__ == "__main__":
    main()
