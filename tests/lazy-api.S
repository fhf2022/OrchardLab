// SPDX-License-Identifier: GPL-3.0-or-later
// ld64.lld's __stub_helper passes the lazy stream offset and image cookie on
// the guest stack. Only the two prevalidated records of our signed hello
// image are accepted. Use caller-saved registers, preserving x0..x7 and LR.
.set api_lazy_offset, 80
.set api_lazy_hits, 96
.p2align 2
.global orchard_lazy_bind, orchard_lazy_pid, orchard_lazy_write
.hidden orchard_lazy_bind, orchard_lazy_pid, orchard_lazy_write
.type orchard_lazy_bind, %function
orchard_lazy_bind:
    ldp x16, x17, [sp], #16
    adrp x9, orchard_lazy_table
    add x9, x9, :lo12:orchard_lazy_table
    add x10, x9, #16
    cmp x17, x10
    b.ne .Lbad_bind
    ldp x10, x11, [x28, #api_lazy_offset]
    cmp x16, x10
    b.eq .Lbind_first
    cmp x16, x11
    b.ne .Lbad_bind
    adr x12, orchard_lazy_write
    str x12, [x9, #8]
    b .Lbound
.Lbind_first:
    adr x12, orchard_lazy_pid
    str x12, [x9]
.Lbound:
    ldr x10, [x28, #api_lazy_hits]
    add x10, x10, #1
    str x10, [x28, #api_lazy_hits]
    br x12
.Lbad_bind:
    mov x0, #-1
    ret
.size orchard_lazy_bind, . - orchard_lazy_bind

.type orchard_lazy_pid, %function
orchard_lazy_pid:
    ldr x16, [x28]
    b .Lhost_call
.size orchard_lazy_pid, . - orchard_lazy_pid
.type orchard_lazy_write, %function
orchard_lazy_write:
    ldr x16, [x28, #8]
    b .Lhost_call
.size orchard_lazy_write, . - orchard_lazy_write
