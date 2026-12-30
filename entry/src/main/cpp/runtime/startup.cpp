// SPDX-License-Identifier: GPL-3.0-or-later
#include "startup.h"
#include "startup_bus.h"
#include "gen/trap_names.inc"
#include "ipc.h"
#include "proc.h"
#include "shm.h"

namespace orchard::runtime {
using namespace idroid::vm;
size_t Startup::matches(const Space& space) const
{
    size_t result = 0;
    for (auto [address, expected] : snapshot) {
        auto value = space.view(address, 8);
        if (value && value.u64(0) == expected) ++result;
    }
    return result;
}

void Startup::run(const Boot& boot, const Chains& loader, const Cache& cache, const Chains& program)
{
    StartupBus memory(boot, cache);
    a64::Cpu cpu{memory, boot.pc, boot.sp};
    cpu.run(500000);
    firstSteps = cpu.steps;
    task = cpu.services && int32_t(cpu.x[16]) == -int(idroid::gen::M_task_self_trap);
    for (const auto& site : loader.sites) {
        uint64_t location = site.location + memory.loader, value = 0;
        if (memory.read(location, &value, 8)) snapshot.emplace_back(location, value);
    }
    if (idroid::ipc::current_task() != -1 || idroid::shm::try_init()) return;
    idroid::ipc::init(1);
    const bool process = idroid::proc::begin_embedded();
    memory.enabled = process;
    if (task && memory.service(cpu.x, cpu.flags) && cpu.x[0] == idroid::ipc::kTaskName) {
        dispatched = true;
        cpu.reason = "unsupported";
        // An authenticated call to a cached helper may occur earlier. Require
        // the actual restart address and Apple dyldStartup.s argument layout.
        cpu.run(2000000, cache.entry);
    }
    cacheEntry = cpu.pc == cache.entry && cpu.stopped == cache.entry && cpu.sp == boot.sp &&
        cpu.x[0] == boot.sp && cpu.x[1] == memory.loader && cpu.x[2] == kSharedRegionBase;
    if (cacheEntry) {
        restartSteps = cpu.steps;
        memory.restarted = true;
        cpu.run(3000000);
        cacheSteps = cpu.steps - restartSteps;
    }
    allocated = memory.allocations;
    released = memory.releases;
    unload = cacheEntry && cacheSteps && !strcmp(cpu.reason, "service") &&
        int32_t(cpu.x[16]) == idroid::gen::B_munmap && cpu.x[0] == memory.loader &&
        cpu.x[1] && boot.memory.view(cpu.x[0], cpu.x[1], 5);
    stop = unload ? std::to_string(cacheSteps) + " A64 · munmap" : cpu.reason;
    if (unload) {
        memory.retiring = true;
        if (memory.service(cpu.x, cpu.flags)) {
            cpu.reason = "unsupported";
            cpu.run(60000000);
        }
    }
    if (!strcmp(cpu.reason, "service") && int32_t(cpu.x[16]) == idroid::gen::B_mprotect && cpu.x[2] == 1 &&
        memory.restarted && boot.program.image.contains(cpu.x[0], 3)) {
        for (const auto& site : program.sites) {
            uint64_t value = 0;
            if (!memory.read(site.location, &value, sizeof value)) break;
            launchValues.push_back(value);
        }
        bindSteps = cpu.steps;
        memory.sealing = true;
        const auto start = cpu.x[0], length = cpu.x[1];
        if (memory.service(cpu.x, cpu.flags) && !cpu.x[0] && length == 2 * kPage) {
            uint8_t byte = 0;
            sealed = memory.read(start, &byte, 1) && !memory.write(start, &byte, 1) &&
                memory.read(start + length - 1, &byte, 1) && !memory.write(start + length - 1, &byte, 1);
        }
    }
    cacheQueries = memory.queries;
    cacheReads = memory.cacheReads;
    fileID = memory.fileID && memory.dynamicRead && memory.loaderRead;
    imageInfo = memory.imageInfo && memory.cachePages;
    protectedPages = memory.protectedCount;
    entropyCalls = memory.entropyCalls;
    reply = memory.replyCount;
    bool destroyed = true;
    for (auto port : memory.replies)
        if (port && idroid::ipc::port_destroy(idroid::ipc::current_task(), port)) destroyed = false;
    for (auto port : memory.constructed)
        if (port && idroid::ipc::port_destroy(idroid::ipc::current_task(), port)) destroyed = false;
    const bool closed = process && idroid::proc::end_embedded();
    detached = idroid::ipc::detach_single_task() && idroid::shm::release_arena() == 0 && destroyed && closed;
    steps = cpu.steps;
    calls = cpu.calls;
    returns = cpu.returns;
    services = cpu.services;
    stores = memory.stores;
    tookStack = memory.stackRead;
    retired = memory.retired;
    retiredPages = memory.removed.size();
    isolated = memory.confirmRetired();
    processInfo = memory.created && memory.sandboxChecks && memory.policyQueries;
    config = memory.queriesByName && memory.queriesById && memory.staging.clear();
    firstFile = memory.nullOpens == 3 && memory.nullCloses >= 3 && memory.redirected == 7;
    volumes = memory.rootQueries && memory.rootOpens && memory.mountQueries &&
        boot.program.device != cache.device;
    launchFile = memory.programViews && memory.fileReads && memory.fileReleases &&
        memory.programPaths && memory.programStats && memory.views.empty();
    using Node = StartupBus::Node;
    fileGuard = memory.lookup("/dev/null") == Node::Null && memory.lookup("/../sbin/launchd") == Node::Empty &&
        memory.lookup("/data/storage/el2") == Node::Empty && memory.lookup("/missing") == Node::Empty;
}
}
