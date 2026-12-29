// SPDX-License-Identifier: GPL-3.0-or-later
// Built with the compiler's pac-ret+b-key option. This freestanding pair
// makes no system calls and has no external references.
#ifndef __arm64e__
#error This fixture requires Apple's arm64e target ABI
#endif
typedef unsigned long Word;
static __attribute__((noinline)) Word checked(const volatile Word* pair);

Word orchard_abi(const volatile Word* pair)
{
    Word value = checked(pair);
    return value == pair[0] + pair[1] ? value + 1 : 0;
}

static __attribute__((noinline)) Word checked(const volatile Word* pair)
{
    return pair[0] + pair[1];
}
