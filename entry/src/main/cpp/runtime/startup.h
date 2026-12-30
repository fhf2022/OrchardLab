// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "boot.h"
#include "chains.h"

namespace orchard::runtime {
class Slides;
class Resolver;
struct Startup {
    unsigned steps = 0, calls = 0, returns = 0, services = 0, stores = 0;
    bool tookStack = false;
    std::string stop;
    bool sealed = false, volumes = false, launchFile = false, fileGuard = false;
    unsigned retired = 0, retiredPages = 0;
    bool isolated = false, processInfo = false, config = false, firstFile = false;
    bool task = false, dispatched = false, detached = false;
    unsigned reply = 0;
    unsigned firstSteps = 0, protectedPages = 0, entropyCalls = 0, cacheQueries = 0;
    std::vector<std::pair<uint64_t, uint64_t>> snapshot;
    unsigned cacheReads = 0;
    bool unload = false, cacheEntry = false, fileID = false, imageInfo = false;
    unsigned restartSteps = 0, cacheSteps = 0, allocated = 0, released = 0;
    void run(const Boot& boot, const Chains& loader, const Cache& cache, const Chains& program, Slides& slides, const Resolver& graph);
    bool systemEntry = false, varsOk = false, argsOk = false;
    bool apiLink = false, kernelEntry = false;
    unsigned initSteps = 0, stubs = 0;
    unsigned initStart = 0;
    bool pageCheck = false;
    unsigned demandPages = 0, demandSites = 0;
    unsigned bindSteps = 0;
    std::vector<uint64_t> launchValues;
    size_t matches(const Space& space) const;
};
}
