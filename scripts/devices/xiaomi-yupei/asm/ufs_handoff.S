// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
// Baseline: OS4.0.12.0.XPZCNXM | Driver: UFSDxe.efi | Offset/RVA: 0x20F10 (156 bytes)
// Guard two callbacks (hooked from 0x13DA8 and 0x14040) with different pointer
// fields and error exits. The context and both referenced addresses must be
// 8-byte aligned / fall within the reviewed [0xBD930000, 0xD4E00000) range.
.text
.macro check_range reg, reject
    cmp     \reg, x10
    b.lo    \reject
    cmp     \reg, x11
    b.hs    \reject
.endm
.macro check_context entry, field, reject, resume
.global \entry
\entry:
    tst     x0, #7
    b.ne    \reject
    mov     x10, #0xbd930000
    mov     x11, #0xd4e00000
    check_range x0, \reject
    ldr     x8, [x0, #8]
    check_range x8, \reject
    ldr     x9, [x0, #\field]
    check_range x9, \reject
    b       \resume
.endm

    check_context ufs_handoff_ctx24, 24, ufs_ctx24_reject, ufs_ctx24_resume
    .word 0
    check_context ufs_handoff_ctx32, 32, ufs_ctx32_reject, ufs_ctx32_resume
