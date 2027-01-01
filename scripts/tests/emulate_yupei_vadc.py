#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
"""Replay the pinned .12 PMIC VBATT sequence against an in-memory SPMI recorder."""
import hashlib
import struct
import sys
from pathlib import Path
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn import arm64_const as arm

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import device_config
import yupei_hardware as hw

X = [getattr(arm, f"UC_ARM64_REG_X{i}") for i in range(31)]


def check(image, base):
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(base, 0x60000)
    cpu.mem_write(base, image)
    arena = base + 0x50000
    end, service, handle = arena + 0x80, arena + 0x100, arena + 0x200
    ctx, plan, ticks = arena + 0x300, arena + 0x400, arena + 0x500
    cpu.mem_write(base + 0x3da38, struct.pack("<Q", handle))
    cpu.mem_write(handle + 16, struct.pack("<Q", service))
    cpu.mem_write(ctx + 4, struct.pack("<HHB", 0, 0x90, 0))
    cpu.mem_write(plan, struct.pack("<6I", 0x8f, 2, 2, 0, 0, 7))
    writes = []
    fail = False

    def intercept(uc, addr, size, userdata):
        if addr == base + 0x2edb0:  # mock SDAM ready
            uc.reg_write(X[0], 0)
        elif addr == service:
            ptr, bus, sid, priority, reg, data, length = [uc.reg_read(r) for r in X[:7]]
            assert (ptr, bus, sid, priority) == (handle, 0, 0, 1)
            writes.append((reg, bytes(uc.mem_read(data, length))))
            uc.reg_write(X[0], 14 if fail else 0)
        else:
            return
        uc.reg_write(arm.UC_ARM64_REG_PC, uc.reg_read(X[30]))

    cpu.hook_add(UC_HOOK_CODE, intercept)

    def call(offset, *args):
        cpu.reg_write(arm.UC_ARM64_REG_SP, arena + 0x9000)
        cpu.reg_write(X[30], end)
        for reg, arg in zip(X, args):
            cpu.reg_write(reg, arg)
        cpu.emu_start(base + offset, end, count=1000)
        assert cpu.reg_read(arm.UC_ARM64_REG_PC) == end
        assert cpu.reg_read(arm.UC_ARM64_REG_SP) == arena + 0x9000
        return cpu.reg_read(X[0])

    assert not call(0x2ef8c, ctx, plan, ticks)
    assert not call(0x2ed24, ctx, 0)
    assert writes == [(0x904f, bytes.fromhex("078001")), (0x9052, bytes.fromhex("28808f0000")),
                      (0x90e5, b"\x01"), (0x904b, b"\x01"), (0x9050, b"\x00"),
                      (0x90e5, b"\x01")], writes
    writes.clear()
    for offset, data in [(4, b"\x01"), (6, b"\x91"), (8, b"\x01")]:
        saved = bytes(cpu.mem_read(ctx + offset, 1))
        cpu.mem_write(ctx + offset, data)
        assert call(0x2ef8c, ctx, plan, ticks)
        cpu.mem_write(ctx + offset, saved)
    for offset, number in [(0, 0x8e), (20, 6)]:
        saved = bytes(cpu.mem_read(plan + offset, 1))
        cpu.mem_write(plan + offset, bytes([number]))
        assert call(0x2ef8c, ctx, plan, ticks)
        cpu.mem_write(plan + offset, saved)
    assert not writes
    fail = True
    assert call(0x2ef8c, ctx, plan, ticks) and len(writes) == 1
    assert not call(0x208d0) and len(writes) == 1  # ordinary write guard


if __name__ == "__main__":
    pm = Path(sys.argv[1]).read_bytes()
    plan = hw.profile(device_config.load_device_spec(hw.SPEC))
    assert hashlib.sha256(pm).hexdigest() == plan["patched_dxe_sha256"]["PmicDxe"]
    for address in (0x10000000, 0x105a30000):
        check(pm, address)
    print("PASS .12 VBATT conversion, EOC, scope, error propagation at two bases")
