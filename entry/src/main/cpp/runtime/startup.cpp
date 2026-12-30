// SPDX-License-Identifier: GPL-3.0-or-later
#include "startup.h"
#include "a64.h"
#include "commpage.h"
#include "vm.h"
#include "gen/trap_names.inc"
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
    Page comm{};
    uint64_t last = 0;
    unsigned stores = 0, clocks = 0;
    bool stackRead = false;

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
    bool read(uint64_t addr, void* out, size_t length) override {
        auto dst = static_cast<uint8_t*>(out);
        while (length) {
            last = addr;
            const auto page = addr & ~(kPage - 1), offset = addr - page;
            const auto n = std::min<size_t>(length, kPage - offset);
            auto it = data.find(page);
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
    steps = cpu.steps;
    calls = cpu.calls;
    returns = cpu.returns;
    services = cpu.services;
    stores = memory.stores;
    tookStack = memory.stackRead;
    task = cpu.services && int32_t(cpu.x[16]) == -int(idroid::gen::M_task_self_trap);
    auto last = memory.last;
    for (const auto& site : loader.sites) {
        uint64_t location = site.location + memory.loader, value = 0;
        if (memory.read(location, &value, 8)) snapshot.emplace_back(location, value);
    }
    char status[160];
    snprintf(status, sizeof status, "%s @%llx data=%llx · %u ops · %u calls · %u returns · %u stores · %u clocks",
             cpu.reason, static_cast<unsigned long long>(cpu.stopped - memory.loader),
             static_cast<unsigned long long>(last), steps, calls, returns, stores, memory.clocks);
    stop = status;
}
}
