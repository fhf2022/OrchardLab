// SPDX-License-Identifier: GPL-3.0-or-later
// Our own build-time ELF adapters immediately follow the unchanged __text.
// The launcher supplies three functions in the order found in __stubs. The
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
.if (. - .Limport0) != 36
.error "Import adapter size mismatch"
.endif
