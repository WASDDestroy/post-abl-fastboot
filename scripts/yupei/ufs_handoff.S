// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
// .12 UFSDxe, two callbacks with different pointer fields and error exits.
// The caller and both referenced addresses must fall in the reviewed range.
.text
.Lstart:
.macro check_range reg, reject
    cmp     \reg, x10
    b.lo    .Lstart + (\reject - 0x20f10)
    cmp     \reg, x11
    b.hs    .Lstart + (\reject - 0x20f10)
.endm
.macro check_context field, reject, resume
    tst     x0, #7
    b.ne    .Lstart + (\reject - 0x20f10)
    mov     x10, #0xbd930000
    mov     x11, #0xd4e00000
    check_range x0, \reject
    ldr     x8, [x0, #8]
    check_range x8, \reject
    ldr     x9, [x0, #\field]
    check_range x9, \reject
    b       .Lstart + (\resume - 0x20f10)
.endm

    check_context 24, 0x13e8c, 0x13dac
    .word 0
    check_context 32, 0x13fb0, 0x14044
