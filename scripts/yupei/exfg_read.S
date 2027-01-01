// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
// .12 EXFG at 0x1c94. I2CDxe at 0x2898..0x28a0 stores the transfer length
// minus the register index length in the UINT32 pointed to by argument x6.
// Reuse the per-attempt debug-print area. Keep the original six-attempt limit,
// terminal error status and the stock success path at 0x1ce0.
.text
.Lentry:
    cbnz    w0, .Lretry
    ldr     w8, [sp, #8]
    cmp     w8, #2
    b.eq    .Lentry + (0x1ce0 - 0x1c94)
.Lretry:
    str     wzr, [sp, #8]
    // Fall through to the stock decrement and retry at 0x1ca8.
