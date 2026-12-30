// SPDX-License-Identifier: GPL-3.0-or-later
// Build a small, freestanding arithmetic test both the phone CPU and our
// interpreter can run without a stack or a system call.
.text
.p2align 4
.global orchard_integer_test, orchard_integer_end
.hidden orchard_integer_test, orchard_integer_end
.type orchard_integer_test, %function
orchard_integer_test:
    umull x2, w0, w1
    smaddl x3, w1, w0, x2
    umulh x4, x0, x1
    adds x5, x3, x4
    csel x6, x5, x2, cs
    ror x7, x0, #27
    eor x8, x6, x7, lsl #3
    bfi x8, x1, #11, #14
    sbfx x9, x0, #5, #9
    ubfx x10, x6, #17, #20
    cmp x0, x1
    cinc x9, x9, lt
    lsr x11, x8, x9
    add x11, x11, w1, sxtw
    and x12, x11, #0xf0f0f0f0f0f0f0f0
    add x10, x10, x12
    udiv x13, x0, x1
    clz x14, x8
    madd x9, x9, x14, x13
    rev x8, x8
    tbz x1, #48, 1f
    neg x10, x10
1:  eor x0, x8, x9
    add x0, x0, x10
    ret
orchard_integer_end:
.size orchard_integer_test, . - orchard_integer_test
