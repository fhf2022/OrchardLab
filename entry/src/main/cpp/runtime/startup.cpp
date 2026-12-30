// SPDX-License-Identifier: GPL-3.0-or-later
#include "startup.h"
#include "a64.h"
#include "commpage.h"
#include "vm.h"
#include "gen/trap_names.inc"
#include "trap.h"
#include "ipc.h"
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
    const uint64_t loader;
    std::unordered_map<uint64_t, Page> data;
    std::unordered_map<uint64_t, unsigned> permissions;
    Page comm{};
    uint64_t last = 0;
    unsigned stores = 0, clocks = 0;
    uint32_t reply = 0;
    unsigned entropyCalls = 0;
    uint64_t tsd = 0;
    bool stackRead = false, enabled = false;

    explicit Memory(const Boot& boot) : boot(boot), loader(boot.pc - boot.loader.image.entry) {
        // Fields used by the early clock request. The interpreted counter
        // already has the 24 MHz guest frequency and needs no offset.
        comm[0x25] = 14;
        comm[0x90] = 1;
    }
    Bytes fetch(uint64_t address) const override {
        if (address < loader || !boot.loader.image.contains(address - loader, 5)) return {};
        return boot.memory.view(address, 4, 5);
    }
    bool allowed(uint64_t page, unsigned bit) const {
        auto p = permissions.find(page);
        return p == permissions.end() || (p->second & bit);
    }
    // The interpreter changes only the protection map of private guest data.
    bool protect(uint64_t* x) {
        if (x[0] != idroid::ipc::kTaskName || !x[2] || x[2] > 16 * 1024 * 1024 ||
            x[1] > kSharedRegionBase || (x[4] & ~0x13ull) || x[3] != 0) return false;
        const auto begin = x[1] & ~(kPage - 1);
        const auto end = (x[1] + x[2] + kPage - 1) & ~(kPage - 1);
        for (auto page = begin; page < end; page += kPage)
            if (!boot.memory.view(page, kPage, 3)) return false;
        for (auto page = begin; page < end; page += kPage)
            permissions[page] = x[4] & 3;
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
            if (it == data.end()) {
                auto raw = boot.memory.view(page, kPage, 3);
                if (!raw || data.size() >= 256) return false;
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
        return address == 0 || bool(boot.memory.view(address, 1));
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
        auto bsd = [&](uint64_t result, bool error = false) {
            x[0] = result;
            if (error) flags |= 1u << 29;
            else flags &= ~(1u << 29);
            return true;
        };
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
        if (number == -int(idroid::gen::M_mach_reply_port) && reply) return false;
        if (number == idroid::gen::B_thread_selfid || number == idroid::gen::B_crossarch_trap ||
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
                reply = x[0];
                uint32_t type = 0;
                if (!reply || idroid::ipc::port_type(reply, &type) || !(type & idroid::ipc::TYPE_RECEIVE))
                    return false;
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

void Startup::run(const Boot& boot, const Chains& loader)
{
    Memory memory(boot);
    a64::Cpu cpu{memory, boot.pc, boot.sp};
    cpu.run(500000);
    firstSteps = cpu.steps;
    task = cpu.services && int32_t(cpu.x[16]) == -int(idroid::gen::M_task_self_trap);
    auto last = memory.last;
    for (const auto& site : loader.sites) {
        uint64_t location = site.location + memory.loader, value = 0;
        if (memory.read(location, &value, 8)) snapshot.emplace_back(location, value);
    }
    if (idroid::ipc::current_task() != -1 || idroid::shm::try_init()) return;
    idroid::ipc::init(1);
    memory.enabled = true;
    if (task && memory.service(cpu.x, cpu.flags) && cpu.x[0] == idroid::ipc::kTaskName) {
        dispatched = true;
        cpu.reason = "unsupported";
        cpu.run(500000);
        last = memory.last;
    }
    if (cpu.services && int32_t(cpu.x[16]) == idroid::gen::B_shared_region_check_np)
        ++cacheQueries;
    protectedPages = memory.permissions.size();
    entropyCalls = memory.entropyCalls;
    reply = memory.reply != 0;
    const bool destroyed = !memory.reply ||
        idroid::ipc::port_destroy(idroid::ipc::current_task(), memory.reply) == 0;
    detached = idroid::ipc::detach_single_task() && idroid::shm::release_arena() == 0 && destroyed;
    steps = cpu.steps;
    calls = cpu.calls;
    returns = cpu.returns;
    services = cpu.services;
    stores = memory.stores;
    tookStack = memory.stackRead;
    char status[160];
    snprintf(status, sizeof status, "%s @%llx data=%llx · %u ops · %u calls · %u returns · %u stores · %u clocks",
             cpu.reason, static_cast<unsigned long long>(cpu.stopped - memory.loader),
             static_cast<unsigned long long>(last), steps, calls, returns, stores, memory.clocks);
    stop = status;
}
}
