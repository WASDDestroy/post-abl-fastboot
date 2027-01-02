// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
// Baseline: OS4.0.12.0.XPZCNXM | Driver: EXFG.efi | Offset/RVA: 0x01C94 (20 bytes)
// I2CDxe at 0x2898..0x28a0 stores the transfer length minus the register index
// length in the UINT32 pointed to by argument x6. Reuse the per-attempt
// debug-print stack slot, keep the original six-attempt limit and terminal
// error status, and branch to exfg_read_ok (0x1ce0) only when two bytes read.
.text
.global exfg_read_check
exfg_read_check:
    cbnz    w0, .Lretry
    ldr     w8, [sp, #8]
    cmp     w8, #2
    b.eq    exfg_read_ok
.Lretry:
    str     wzr, [sp, #8]
    // Fall through to the stock decrement and retry at 0x1ca8.
