// SPDX-License-Identifier: GPL-3.0-or-later
// ARM64 adapter for this statically linked iOS fixture. The signed launcher
// passes the two host callbacks in a table held by the reserved x28 register.
.text
.p2align 2
.global _gettimeofday
_gettimeofday:
    ldr x16, [x28]
    br x16
.global _mach_timebase_info
_mach_timebase_info:
    ldr x16, [x28, #8]
    br x16
