// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "cache.h"
#include "image.h"

namespace orchard::runtime {
// Non-executable initial state for the pinned /sbin/launchd and /usr/lib/dyld.
struct Boot {
    Space memory;
    DiskImage program, loader;
    Image inCache;
    std::vector<Image> direct;
    uint64_t pc = 0, sp = 0;
    const char* prepare(int directory, const Cache& cache);
private:
    bool buildStack(const Cache& cache);
};
}
