#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
"""Exercise the firmware decoder with bounded log buffers and optional local captures."""
import ctypes
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PKG = ROOT / 'src_overlay/Platforms/QcomModulePkg'
HEADER = b'Format: Log Type - Time(microsec) - Message - Optional Info\r\n'
SAMPLE = b'B -    886452 - PM: VBAT: 4192mV IBAT: -238mA T: -2C\r\n'
END = b'UEFI Start     [ 1920]\r\n'


def main(paths):
    with tempfile.TemporaryDirectory() as tmp:
        lib = Path(tmp) / 'parser.so'
        subprocess.run(['cc', '-std=gnu11', '-fshort-wchar', '-shared', '-fPIC',
                        '-I', ROOT / 'tools/fastboot_ui_sim/shim/include',
                        '-I', PKG / 'Include', '-I', PKG / 'Library/BootLib',
                        '-x', 'c', '-', '-o', lib], input=b"""
#define YUPEI_VADC 1
#include <Library/PcdLib.h>
#include <Library/DebugLib.h>
#undef DEBUG
#define DEBUG(expr) ((void)0)
#undef SIM_PCD_PcdPablBatteryFallbackMv
#define SIM_PCD_PcdPablBatteryFallbackMv 3500U
#include "YupeiBootVoltage.c"
UINT32 Decode(const UINT8 *log, UINTN n) { return ParseXblVoltage(log, n); }
""", check=True)
        decode = ctypes.CDLL(str(lib)).Decode
        decode.argtypes = (ctypes.c_char_p, ctypes.c_size_t)
        decode.restype = ctypes.c_uint32
        good = HEADER + SAMPLE + END
        assert decode(good, len(good)) == 4192
        for length in range(len(good)):
            assert not decode(good, length)
        assert not decode(SAMPLE + END, len(SAMPLE + END))
        dump = b'=== Dump occured at test ===\n' + SAMPLE + END
        assert not decode(dump, len(dump))
        for bad in [b'', SAMPLE * 2, b'\0' + SAMPLE, b'x' * 400 + SAMPLE,
                    SAMPLE.replace(b'mV', b'uV'), SAMPLE.replace(b'IBAT', b'TEST'),
                    *(SAMPLE.replace(b'4192', x) for x in
                      (b'3500', b'5001', b'999', b'4294971488', b'0', b'-4010'))]:
            log = HEADER + bad + END
            assert not decode(log, len(log)), (bad, decode(log, len(log)))
        for path in paths:
            log = Path(path).read_bytes()
            assert len(log) == 65536
            # Firmware dump archives can overwrite the XBL format header.
            # A surviving VBAT line in that buffer must never become a sample.
            if log.startswith(b'=== Dump occured at '):
                assert decode(log, len(log)) == 0
                print(Path(path).name, 'dump header rejected')
                continue
            expected = int(re.search(rb'PM: VBAT: (\d+)mV IBAT:', log)[1])
            assert decode(log, len(log)) == expected
            print(Path(path).name, expected, 'mV')
        print('Boot sample decoder passed')


def test_boot_voltage():
    main([])


if __name__ == '__main__':
    main(sys.argv[1:])
