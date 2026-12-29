// SPDX-License-Identifier: GPL-3.0-or-later
// Our own build-time ELF adapters immediately follow the unchanged __text.
// Generate one 12-byte adapter for every import, in __stubs order.
// The actual Mach-O stubs stay untouched in the read-only image.
.set import_count, 7
.set api_host_sp, import_count * 8
.set api_guest_sp, api_host_sp + 8
.macro signed_stubs count
.set slot, 0
.Lstubs\@:
.rept \count
    ldr x16, [x28, #slot]
    b .Lhost_call
    nop
    .set slot, slot + 8
.endr
.if (. - .Lstubs\@) != 12 * \count
.error "Import adapter size mismatch"
.endif
.endm
signed_stubs import_count

// Run the signed services on the original host stack. The guest has only
// register arguments here. Keep its SP and return address across the call.
.Lhost_call:
    // Imports from the paired guest library stay on the guest stack.
    adr x17, orchard_draw
    cmp x16, x17
    b.eq orchard_draw
    mov x9, sp
    str x9, [x28, #api_guest_sp]
    ldr x10, [x28, #api_host_sp]
    mov sp, x10
    stp x9, x30, [sp, #-16]!
    blr x16
    ldp x9, x30, [sp], #16
    mov sp, x9
    ret
