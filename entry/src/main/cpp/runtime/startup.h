// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "boot.h"
#include "chains.h"

namespace orchard::runtime {
struct Startup {
    unsigned steps = 0, calls = 0, returns = 0, services = 0, stores = 0;
    bool tookStack = false;
    std::string stop;
    bool task = false, dispatched = false, reply = false, detached = false;
    unsigned firstSteps = 0, protectedPages = 0, entropyCalls = 0, cacheQueries = 0;
    std::vector<std::pair<uint64_t, uint64_t>> snapshot;
    void run(const Boot& boot, const Chains& loader);
    size_t matches(const Space& space) const;
};
}
