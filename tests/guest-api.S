// SPDX-License-Identifier: GPL-3.0-or-later
// Our own build-time ELF adapters immediately follow the unchanged __text.
// The launcher supplies five functions in the order found in __stubs. The
// original Mach-O stubs are data only and remain untouched in the image.
.Limport0:
    ldr x16, [x28]
    b .Lhost_call
    nop
.Limport1:
    ldr x16, [x28, #8]
    b .Lhost_call
    nop
.Limport2:
    ldr x16, [x28, #16]
    b .Lhost_call
    nop
.Limport3:
    ldr x16, [x28, #24]
    b .Lhost_call
    nop
.Limport4:
    ldr x16, [x28, #32]
    b .Lhost_call
    nop
.if (. - .Limport0) != 60
.error "Import adapter size mismatch"
.endif

// Run the signed services on the original host stack. The guest has only
// register arguments here. Keep its SP and return address across the call.
.Lhost_call:
    mov x9, sp
    str x9, [x28, #48]
    ldr x10, [x28, #40]
    mov sp, x10
    stp x9, x30, [sp, #-16]!
    blr x16
    ldp x9, x30, [sp], #16
    mov sp, x9
    ret
