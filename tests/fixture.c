// SPDX-License-Identifier: GPL-3.0-or-later
// Built independently for iOS (read-only test data) and HarmonyOS (signed HAP).
typedef unsigned long Word;

#ifdef __APPLE__
const unsigned orchard_tag = 0x4f524348;
volatile unsigned orchard_seed = 29;
volatile unsigned orchard_blank[4096];
#else
__attribute__((section("orchard_entry"), noinline))
#endif
Word orchard_main(const volatile Word* time, const volatile unsigned* ratio, Word carry, Word error)
{
    if (!time[0] || time[1] >= 1000000) return 1;
    if (carry != 1 || error != 14) return 2;
    if (!ratio[0] || !ratio[1]) return 3;
    return ((Word)ratio[0] << 32) | ratio[1];
}
