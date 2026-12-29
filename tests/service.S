// SPDX-License-Identifier: GPL-3.0-or-later
// A freestanding ARM64 client, assembled for both targets. Only the ELF copy runs.
// x0 is the start of a 64-byte reply area. x1 is the signed host callback.
#ifdef __APPLE__
.section __TEXT,__orchard,regular,pure_instructions
.globl _orchard_services
.p2align 2
_orchard_services:
#else
.section orchard_services_text,"ax",@progbits
.globl orchard_services
.hidden orchard_services
.type orchard_services,%function
.p2align 2
orchard_services:
#endif
    stp x29, x30, [sp, #-48]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    mov x19, x0
    mov x20, x1
    mov x21, sp

    // Darwin gettimeofday, direct. A successful BSD call must clear carry.
    mov w22, #1
    mov x16, #116
    mov x1, #0
    cmp xzr, xzr
    bl 8f
    b.cs 9f
    cbnz x0, 9f
    cbnz x1, 9f

    // Indirect BSD call through x16=0.
    mov w22, #2
    mov x16, #0
    mov x0, #116
    add x1, x19, #16
    cmp xzr, xzr
    bl 8f
    b.cs 9f
    cbnz x0, 9f

    // Mach timebase, with a negative service number.
    mov w22, #3
    mov x16, #-89
    add x0, x19, #32
    mov x1, #0
    bl 8f
    cbnz x0, 9f

    // A 16-byte result would overrun the end of the reply area by 8 bytes.
    mov w22, #4
    mov x16, #116
    add x0, x19, #56
    cmp xzr, x19
    bl 8f
    b.cc 9f
    cmp x0, #14
    b.ne 9f

    // This test service is deliberately absent from the host's allowlist.
    mov w22, #5
    mov x16, #32767
    mov x0, x19
    cmp xzr, x19
    bl 8f
    b.cc 9f
    cmp x0, #78
    b.ne 9f
    mov w22, #6
    cmp sp, x21
    b.ne 9f
    mov w22, #0
9:
    mov w0, w22
    ldp x21, x22, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #48
    ret

    // Pass the actual Darwin argument registers and condition flags to the host.
8:
    stp x29, x30, [sp, #-48]!
    mov x29, sp
    mrs x9, nzcv
    stp x0, x1, [sp, #16]
    stp x16, x9, [sp, #32]
    add x0, sp, #16
    blr x20
    ldp x0, x1, [sp, #16]
    ldp x16, x9, [sp, #32]
    msr nzcv, x9
    ldp x29, x30, [sp], #48
    ret
#ifndef __APPLE__
.size orchard_services, .-orchard_services
.section .note.GNU-stack,"",@progbits
#endif
