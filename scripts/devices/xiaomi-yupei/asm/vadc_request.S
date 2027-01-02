// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
// Baseline: OS4.0.12.0.XPZCNXM | Driver: PmicDxe.efi | Offset/RVA: 0x35D00 (212 bytes)
// Called solely from the five stock VADC immediate conversion and EOC
// acknowledgement call sites (0x2ED6C, 0x2ED94, 0x2EEC8, 0x2F050, 0x2F074).
// Ordinary PMIC writes remain disabled at 0x208D0.
// w0 bus, w1 SID, w2 register, w3 length, x4 bytes. No caller-supplied data
// from USB. Fail closed unless the PMK8550 ADC SDAM transaction matches.
.text
.global vadc_request
vadc_request:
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
    // Reuse .12's SPMI protocol dispatch (0x208d8) and propagate all errors.
    stp     x29, x30, [sp, #-16]!
    mov     x29, sp
    b       spmi_protocol_dispatch
.Lbad:
    mov     w0, #1
    ret
