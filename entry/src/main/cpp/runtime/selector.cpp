// SPDX-License-Identifier: GPL-3.0-or-later
#include "selector.h"
#include <array>
#include <bit>

namespace orchard::runtime {
namespace {
// Bounded, side-effect free evaluator for straight-line A64 symbol resolvers.
// Instruction classes and fields follow the Arm A-profile ISA reference.
// No arbitrary branches, calls, writes, traps or host instruction fetches.
struct Value {
    uint64_t bits = 0;
    bool valid = false;
    bool signedAddress = false;
    bool plain() const { return valid && !signedAddress; }
};

bool logicalMask32(uint32_t inst, uint32_t& result)
{
    unsigned s = (inst >> 10) & 63, r = (inst >> 16) & 63;
    unsigned length = std::bit_width(~s & 63u);
    if (length < 2) return false;
    unsigned mask = (1u << (length - 1)) - 1;
    if ((s & mask) == mask) return false;
    result = 0;
    for (unsigned bit = 0; bit < 32; ++bit)
        if (((bit + r) & mask) <= (s & mask)) result |= 1u << bit;
    return true;
}

struct Evaluator {
    const Space& space;
    const Image& provider;
    std::array<Value, 32> x{};
    bool zero = false, tested = false;
    unsigned reads = 0, steps = 0;

    bool code(uint64_t address) const {
        return !(address & 3) && provider.contains(address, 5) && space.view(address, 4, 5);
    }
    bool step(uint64_t pc, uint32_t op) {
        const auto d = op & 31, n = (op >> 5) & 31, m = (op >> 16) & 31;
        if ((op & 0xffc0001f) == 0x7200001f) { // TST Wn, bitmask
            uint32_t mask = 0;
            if (!x[n].plain() || !logicalMask32(op, mask)) return false;
            zero = !(x[n].bits & mask);
            tested = true;
            return true;
        }
        if (d == 31) return false;
        if ((op & 0x9f000000) == 0x90000000) { // ADRP
            const int64_t imm = (((op >> 5) & 0x7ffff) << 2) | ((op >> 29) & 3);
            const auto pages = imm >= (1 << 20) ? imm - (1 << 21) : imm;
            x[d] = {(pc & ~4095ull) + pages * 4096, true};
        } else if ((op & 0xff800000) == 0x91000000) { // ADD Xd, Xn, immediate
            if (!x[n].plain() || n == 31) return false;
            uint64_t amount = ((op >> 10) & 4095u) << ((op & (1u << 22)) ? 12 : 0);
            x[d] = {x[n].bits + amount, true};
        } else if ((op & 0xffc00000) == 0x39400000) { // LDRB, unsigned offset
            if (!x[n].plain() || n == 31) return false;
            const auto address = x[n].bits + ((op >> 10) & 4095);
            auto byte = space.view(address, 1);
            if (!byte || !provider.contains(address)) return false;
            x[d] = {byte.data[0], true};
            ++reads;
        } else if ((op & 0xffe0ffe0) == 0xaa0003e0) { // MOV Xd, Xm
            if (!x[m].valid) return false;
            x[d] = x[m];
        } else if ((op & 0xffffffe0) == 0xdac123e0) { // PACIZA
            if (!x[d].plain() || !code(x[d].bits)) return false;
            asm volatile("paciza %0" : "+r"(x[d].bits));
            x[d].signedAddress = true;
        } else if ((op & 0xffe0ec00) == 0x9a800000) { // CSEL EQ / NE
            if (!tested || !x[n].valid || !x[m].valid) return false;
            const bool take = zero != bool(op & 0x1000);
            x[d] = take ? x[n] : x[m];
        } else {
            return false;
        }
        return true;
    }

    bool evaluate(uint64_t start, uint64_t& target) {
        x[31] = {0, true};
        for (unsigned i = 0; i < 64; ++i) {
            uint64_t pc = start + 4 * i;
            if (!code(pc)) return false;
            auto op = space.view(pc, 4, 5).u32(0);
            ++steps;
            if (op == 0xd65f03c0) { // RET, authenticated function-pointer result
                if (!x[0].valid || !x[0].signedAddress) return false;
                auto address = x[0].bits;
                asm volatile("autiza %0" : "+r"(address));
                if (!code(address) || address == start) return false;
                target = address;
                return true;
            }
            if (!step(pc, op)) return false;
        }
        return false;
    }
};
}

bool Selectors::run(const Cache& cache, const Resolver& graph, Resolution& list)
{
    for (auto& symbol : list.symbols) {
        if (!symbol.resolver) continue;
        auto it = graph.libraries().find(symbol.provider);
        if (it == graph.libraries().end()) return false;
        Evaluator cpu{cache.memory, it->second};
        uint64_t target = 0;
        bool ok = cpu.evaluate(symbol.resolver, target);
        steps += cpu.steps;
        reads += cpu.reads;
        if (!ok || target == symbol.address) return false;
        symbol.address = target;
        symbol.resolver = 0;
        ++finished;
    }
    return finished == list.deferred;
}
}
