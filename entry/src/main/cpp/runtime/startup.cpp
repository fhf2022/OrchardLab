// SPDX-License-Identifier: GPL-3.0-or-later
#include "startup.h"
#include "a64.h"
#include "commpage.h"
#include "vm.h"
#include "gen/trap_names.inc"
#include "trap.h"
#include "ipc.h"
#include "proc.h"
#include "shm.h"
#include "darwin.h"
#include <sys/random.h>
#include <array>
#include <cstdio>
#include <unordered_map>

namespace orchard::runtime {
using namespace idroid::vm;
namespace {
using Page = std::array<uint8_t, kPage>;
struct Memory final : a64::Bus {
    const Boot& boot;
    const Cache& cache;
    const uint64_t loader;
    std::unordered_map<uint64_t, Page> data;
    std::unordered_map<uint64_t, unsigned> permissions;
    Page comm{};
    static constexpr uint64_t heapLimit = kAllocHint + 16 * 1024 * 1024;
    static constexpr size_t maxPages = 1024;
    uint64_t next = kAllocHint;
    unsigned allocations = 0, releases = 0, protectedCount = 0, cachePages = 0;
    bool imageInfo = false;
    bool fileID = false, dynamicRead = false, loaderRead = false;
    uint64_t last = 0;
    bool restarted = false;
    unsigned stores = 0, clocks = 0;
    std::array<uint32_t, 8> replies{};
    unsigned replyCount = 0;
    unsigned entropyCalls = 0, queries = 0, cacheReads = 0;
    uint64_t tsd = 0;
    bool stackRead = false, enabled = false;

    Memory(const Boot& boot, const Cache& cache) : boot(boot), cache(cache), loader(boot.pc - boot.loader.image.entry) {
        // Fields used by the early clock request. The interpreted counter
        // already has the 24 MHz guest frequency and needs no offset.
        comm[0x25] = 14;
        comm[0x90] = 1;
    }
    Bytes fetch(uint64_t address) const override {
        if (imageInfo && boot.inCache.contains(address, 5))
            return cache.memory.view(address, 4, 5);
        if (restarted || address < loader || !boot.loader.image.contains(address - loader, 5)) return {};
        return boot.memory.view(address, 4, 5);
    }
    bool allowed(uint64_t page, unsigned bit) const {
        auto p = permissions.find(page);
        return p == permissions.end() || (p->second & bit);
    }
    // Guest-only anonymous pages. No host VM calls, no executable or fixed mappings.
    bool allocate(uint64_t* x, bool map) {
        const auto flags = map ? x[4] : x[3], mask = map ? x[3] : 0, prot = map ? x[5] : 3;
        if (x[0] != idroid::ipc::kTaskName || (flags & ~0xff000000ull) != 1 ||
            mask >= heapLimit - kAllocHint || (mask & (mask + 1)) || (prot & ~3ull) || !x[2]) return false;
        const auto base = (next + mask) & ~mask;
        if (base >= heapLimit || x[2] > heapLimit - base) return false;
        const auto end = (base + x[2] + kPage - 1) & ~(kPage - 1);
        if (data.size() + (end - base) / kPage >= maxPages || !write(x[1], &base, sizeof base)) return false;
        for (auto page = base; page < end; page += kPage) {
            data.try_emplace(page);
            permissions[page] = prot;
        }
        next = end;
        ++allocations;
        x[0] = 0;
        return true;
    }
    bool release(uint64_t* x) {
        if (x[0] != idroid::ipc::kTaskName || x[1] < kAllocHint || x[1] >= next ||
            !x[2] || x[2] > next - x[1]) return false;
        const auto begin = x[1] & ~(kPage - 1);
        const auto end = (x[1] + x[2] + kPage - 1) & ~(kPage - 1);
        for (auto page = begin; page < end; page += kPage)
            if (!data.contains(page)) return false;
        for (auto page = begin; page < end; page += kPage) {
            data.erase(page);
            permissions.erase(page);
        }
        ++releases;
        x[0] = 0;
        return true;
    }
    bool cacheData(uint64_t page) const {
        return queries && page >= kSharedRegionBase && page < cache.dynamic &&
            cache.memory.privateDataPage(page);
    }
    // The interpreter changes only the protection map of private guest data.
    bool protect(uint64_t* x) {
        if (x[0] != idroid::ipc::kTaskName || !x[2] || x[2] > 16 * 1024 * 1024 ||
            x[1] >= heapLimit || (x[4] & ~0x13ull) || x[3] != 0) return false;
        const auto begin = x[1] & ~(kPage - 1);
        const auto end = (x[1] + x[2] + kPage - 1) & ~(kPage - 1);
        for (auto page = begin; page < end; page += kPage)
            if (!boot.memory.view(page, kPage, 3) && !cacheData(page) &&
                !(page >= kAllocHint && data.contains(page))) return false;
        for (auto page = begin; page < end; page += kPage)
            permissions[page] = x[4] & 3;
        protectedCount += (end - begin) / kPage;
        x[0] = 0;
        return true;
    }
    bool read(uint64_t addr, void* out, size_t length) override {
        auto dst = static_cast<uint8_t*>(out);
        while (length) {
            last = addr;
            const auto page = addr & ~(kPage - 1), offset = addr - page;
            const auto n = std::min<size_t>(length, kPage - offset);
            auto it = data.find(page);
            if (!allowed(page, 1)) return false;
            if (page == kCommpage || page == kCommpageRo) {
                memcpy(dst, comm.data() + offset, n);
            } else if (it != data.end()) {
                memcpy(dst, it->second.data() + offset, n);
            } else {
                auto bytes = boot.memory.view(addr, n);
                if (!bytes && queries) {
                    bytes = cache.memory.view(addr, n);
                    if (bytes) {
                        ++cacheReads;
                        dynamicRead |= page == cache.dynamic;
                        loaderRead |= addr >= cache.dyld && addr < cache.dyld + kPage;
                    }
                }
                if (!bytes) return false;
                memcpy(dst, bytes.data, n);
            }
            if (addr >= boot.sp && addr < boot.sp + 72) stackRead = true;
            length -= n;
            dst += n;
            addr += n;
        }
        return true;
    }
    bool write(uint64_t addr, const void* input, size_t length) override {
        auto src = static_cast<const uint8_t*>(input);
        while (length) {
            last = addr;
            const auto page = addr & ~(kPage - 1), offset = addr - page;
            const auto n = std::min<size_t>(length, kPage - offset);
            auto it = data.find(page);
            if (!allowed(page, 2)) return false;
            if (page >= kSharedRegionBase && page < kAllocHint &&
                (!boot.inCache.contains(addr, 3) || !boot.inCache.contains(addr + n - 1, 3))) return false;
            if (it == data.end()) {
                auto raw = boot.memory.view(page, kPage, 3);
                if (!raw && cacheData(page)) {
                    raw = cache.memory.view(page, kPage, permissions.contains(page) ? 1 : 3);
                    if (raw) ++cachePages;
                }
                if (!raw || data.size() >= maxPages) return false;
                it = data.try_emplace(page).first;
                memcpy(it->second.data(), raw.data, kPage);
            }
            memcpy(it->second.data() + offset, src, n);
            ++stores;
            length -= n;
            src += n;
            addr += n;
        }
        return true;
    }
    bool pointer(uint64_t address) const override {
        return address == 0 || boot.memory.view(address, 1) || (queries && cache.memory.view(address, 1)) ||
            (address >= kAllocHint && data.contains(address & ~(kPage - 1)));
    }
    bool systemRegister(uint32_t op, uint64_t& value) override {
        last = op;
        switch (op) {
            case 0xde83: value = tsd; return true; // TPIDRRO_EL0
            case 0xdf00: value = idroid::commpage::kFrequency; return true;
            case 0xdf01: case 0xdf02: case 0xdf06:
                ++clocks;
                value = idroid::commpage::absolute_time();
                return true;
            default: return false;
        }
    }
    bool service(uint64_t* x, uint32_t& flags) override {
        last = uint32_t(x[16]);
        if (!enabled) return false;
        auto number = int32_t(x[16]);
        if (number == -int(idroid::gen::M__kernelrpc_mach_vm_protect_trap)) return protect(x);
        if (number == -int(idroid::gen::M__kernelrpc_mach_vm_map_trap)) return allocate(x, true);
        if (number == -int(idroid::gen::M__kernelrpc_mach_vm_allocate_trap)) return allocate(x, false);
        if (number == -int(idroid::gen::M__kernelrpc_mach_vm_deallocate_trap)) return release(x);
        auto bsd = [&](uint64_t result, bool error = false) {
            x[0] = result;
            if (error) flags |= 1u << 29;
            else flags &= ~(1u << 29);
            return true;
        };
        if (number == idroid::gen::B_proc_info && x[0] == 15) { // PROC_INFO_CALL_SET_DYLD_IMAGES
            const auto pid = idroid::proc::self_pid();
            uint64_t address = 0, size = 0;
            if (x[1] != uint32_t(pid) || !queries || !x[5] || x[5] > kPage ||
                !boot.inCache.contains(x[4], 3) || !cache.memory.view(x[4], x[5], 3) ||
                !idroid::proc::update_dyld_info(x[4], x[5]) ||
                !idroid::proc::dyld_info_of_pid(pid, &address, &size) || address != x[4] || size != x[5]) return false;
            imageInfo = true;
            return bsd(0);
        }
        if (number == idroid::gen::B_fsgetpath || number == idroid::gen::B_fsgetpath_ext) {
            uint32_t volume[2]{};
            if (!read(x[2], volume, sizeof volume)) return bsd(idroid::darwin::EFAULT_, true);
            const char* path = nullptr;
            if (volume[0] == boot.program.device && x[3] == boot.program.inode) path = "/sbin/launchd";
            if (volume[0] == boot.loader.device && x[3] == boot.loader.inode) path = "/usr/lib/dyld";
            if (volume[0] == cache.device && x[3] == cache.inode) path = Cache::guestPath;
            if (!path) return bsd(idroid::darwin::ENOENT_, true);
            const size_t length = strlen(path) + 1;
            if (length > x[1]) return bsd(idroid::darwin::ENOSPC_, true);
            if (!write(x[0], path, length)) return bsd(idroid::darwin::EFAULT_, true);
            fileID = true;
            return bsd(length);
        }
        if (number == idroid::gen::B_shared_region_check_np) {
            if (x[0] == UINT64_MAX) return bsd(0);
            const uint64_t base = kSharedRegionBase;
            if (!write(x[0], &base, sizeof base)) return bsd(idroid::darwin::EFAULT_, true);
            ++queries;
            return bsd(0);
        }
        if (number == idroid::gen::B_getentropy) {
            std::array<uint8_t, 256> bytes;
            if (x[1] > bytes.size()) return bsd(idroid::darwin::EINVAL_, true);
            if (getrandom(bytes.data(), x[1], 0) != static_cast<ssize_t>(x[1]))
                return bsd(idroid::darwin::EIO_, true);
            if (!write(x[0], bytes.data(), x[1])) return bsd(idroid::darwin::EFAULT_, true);
            ++entropyCalls;
            return bsd(0);
        }
        if (last == 0x80000000 && (x[3] == 2 || x[3] == 3)) {
            if (x[3] == 2 && !pointer(x[0])) return false;
            ucontext_t frame{};
            auto& regs = frame.uc_mcontext;
            regs.regs[0] = x[0];
            regs.regs[3] = x[3];
            regs.regs[16] = last;
            regs.regs[18] = tsd;
            idroid::trap::dispatch_frame({&frame, nullptr});
            tsd = x[18] = regs.regs[18];
            x[0] = regs.regs[0];
            return true;
        }
        if (number == -int(idroid::gen::M__kernelrpc_mach_port_mod_refs_trap)) {
            if (x[0] != idroid::ipc::kTaskName || int32_t(x[3]) != -1) return false;
            if (x[1] == idroid::ipc::kTaskName && !x[2]) {
                x[0] = idroid::ipc::port_mod_refs_task(x[0], x[1], 0, -1);
                return true;
            }
            for (auto& name : replies) {
                if (!name || x[1] != name || x[2] != 1) continue;
                x[0] = idroid::ipc::port_mod_refs_task(x[0], name, 1, -1);
                if (!x[0]) name = 0;
                return true;
            }
            return false;
        }
        if (number == -int(idroid::gen::M_mach_reply_port) && replyCount == replies.size()) return false;
        if (number == idroid::gen::B_getpid || number == idroid::gen::B_thread_selfid || number == idroid::gen::B_crossarch_trap ||
            number == -int(idroid::gen::M_mach_reply_port) ||
            number == -int(idroid::gen::M_task_self_trap) ||
            number == -int(idroid::gen::M_host_self_trap) || number == -3 || number == -4) {
            ucontext_t frame{};
            auto& regs = frame.uc_mcontext;
            regs.regs[16] = uint64_t(int64_t(number));
            regs.pstate = flags;
            idroid::trap::dispatch_frame({&frame, nullptr});
            x[0] = regs.regs[0];
            if (number == -int(idroid::gen::M_mach_reply_port)) {
                const uint32_t reply = x[0];
                uint32_t type = 0;
                if (!reply || idroid::ipc::port_type(reply, &type) || !(type & idroid::ipc::TYPE_RECEIVE))
                    return false;
                replies[replyCount++] = reply;
            }
            flags = static_cast<uint32_t>(regs.pstate);
            return true;
        }
        return false;
    }
};
}

size_t Startup::matches(const Space& space) const
{
    size_t result = 0;
    for (auto [address, expected] : snapshot) {
        auto value = space.view(address, 8);
        if (value && value.u64(0) == expected) ++result;
    }
    return result;
}

void Startup::run(const Boot& boot, const Chains& loader, const Cache& cache)
{
    Memory memory(boot, cache);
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
    cacheQueries = memory.queries;
    cacheReads = memory.cacheReads;
    fileID = memory.fileID && memory.dynamicRead && memory.loaderRead;
    imageInfo = memory.imageInfo && memory.cachePages;
    allocated = memory.allocations;
    released = memory.releases;
    protectedPages = memory.protectedCount;
    entropyCalls = memory.entropyCalls;
    reply = memory.replyCount;
    bool destroyed = true;
    for (auto port : memory.replies)
        if (port && idroid::ipc::port_destroy(idroid::ipc::current_task(), port)) destroyed = false;
    const bool closed = process && idroid::proc::end_embedded();
    detached = idroid::ipc::detach_single_task() && idroid::shm::release_arena() == 0 && destroyed && closed;
    steps = cpu.steps;
    calls = cpu.calls;
    returns = cpu.returns;
    services = cpu.services;
    stores = memory.stores;
    tookStack = memory.stackRead;
    unload = cacheEntry && cacheSteps && !strcmp(cpu.reason, "service") &&
        int32_t(cpu.x[16]) == idroid::gen::B_munmap && cpu.x[0] == memory.loader &&
        cpu.x[1] && boot.memory.view(cpu.x[0], cpu.x[1], 5);
    stop = unload ? std::to_string(cacheSteps) + " A64 · munmap" : cpu.reason;
}
}
