// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
// yupei OS4.0.12: called solely from the stock VADC immediate conversion
// and EOC acknowledgement functions. Keep ordinary PMIC writes disabled.
// w0 bus, w1 SID, w2 register, w3 length, x4 bytes. No caller-supplied data
// from USB. Fail closed unless the PMK8550 ADC SDAM transaction matches.
.text
.Lstart:
    cbnz    w0, .Lbad
    cbnz    w1, .Lbad
    cbz     x4, .Lbad
    lsr     w8, w2, #8
    cmp     w8, #0x90
    b.ne    .Lbad
    and     w8, w2, #0xff
    cmp     w8, #0x4f
    b.eq    .Lselect
    cmp     w8, #0x52
    b.eq    .Lparams
    cmp     w3, #1
    b.ne    .Lbad
    ldrb    w9, [x4]
    cmp     w8, #0x50
    b.eq    .Lclear
    cmp     w8, #0x4b
    b.eq    .Lone
    cmp     w8, #0xe5
    b.ne    .Lbad
.Lone:
    cmp     w9, #1
    b.ne    .Lbad
    b       .Lsend
.Lclear:
    cbnz    w9, .Lbad
    b       .Lsend
.Lselect:
    cmp     w3, #3
    b.ne    .Lbad
    // In the .12 request function x20 still points at the channel plan.
    ldr     w9, [x20]
    cmp     w9, #0x8f
    b.ne    .Lbad
    ldrb    w9, [x4]
    cmp     w9, #7
    b.ne    .Lbad
    ldrb    w9, [x4, #1]
    cmp     w9, #0x80
    b.ne    .Lbad
    ldrb    w9, [x4, #2]
    b       .Lone
.Lparams:
    cmp     w3, #5
    b.ne    .Lbad
    ldrb    w9, [x4, #2]
    cmp     w9, #0x8f
    b.ne    .Lbad
    ldrb    w9, [x4, #4]
    cbnz    w9, .Lbad
.Lsend:
    mov     w5, w3
    mov     w3, w2
    mov     w2, #1
    // Reuse .12's SPMI protocol dispatch and propagate all errors.
    stp     x29, x30, [sp, #-16]!
    mov     x29, sp
    b       .Lstart + (0x208d8 - 0x35d00)
.Lbad:
    mov     w0, #1
    ret
