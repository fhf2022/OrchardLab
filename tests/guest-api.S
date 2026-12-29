// SPDX-License-Identifier: GPL-3.0-or-later
// Our own build-time ELF adapters immediately follow the unchanged __text.
// The launcher supplies five functions in the order found in __stubs. The
// original Mach-O stubs are data only and remain untouched in the image.
.Limport0:
    ldr x16, [x28]
    br x16
    nop
.Limport1:
    ldr x16, [x28, #8]
    br x16
    nop
.Limport2:
    ldr x16, [x28, #16]
    br x16
    nop
.Limport3:
    ldr x16, [x28, #24]
    br x16
    nop
.Limport4:
    ldr x16, [x28, #32]
    br x16
    nop
.if (. - .Limport0) != 60
.error "Import adapter size mismatch"
.endif
