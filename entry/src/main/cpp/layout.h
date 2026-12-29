// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

namespace orchard {
struct Region {
    uintptr_t base;
    size_t size;
    const char* key;
    const char* label;
};
std::span<const Region> regions();
int testReservation(const Region& region);
struct LayoutResult {
    unsigned segments = 0;
    bool rejectedInvalid = false;
    bool rejectedOverlap = false;
    bool loaded = false;
    bool bsdTime = false;
    bool machTime = false;
    bool bounds = false;
    bool bsdFrame = false;
    bool indirectFrame = false;
    bool machFrame = false;
    bool errorFrame = false;
    int error = 0;
};
LayoutResult inspectLayout();
}
