/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Preserve the guest linker's PC-relative distances in the signed ELF.
   A separate, non-executable data segment holds the two private tables. */
SECTIONS {
    .orchard_program ALIGN(0x4000) : { KEEP(*(.orchard_program)) }
    .orchard_tables (ADDR(.orchard_program) + 0x4000) (NOLOAD) : { KEEP(*(.orchard_tables)) }
}
INSERT AFTER .bss;
