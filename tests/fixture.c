// SPDX-License-Identifier: GPL-3.0-or-later
// Freestanding layout fixture. Its Mach-O is read as data, never executed.
const unsigned orchard_tag = 0x4f524348;
volatile unsigned orchard_seed = 29;
volatile unsigned orchard_blank[4096];
int orchard_main(void)
{
    return (int)(orchard_seed + orchard_blank[0]);
}
