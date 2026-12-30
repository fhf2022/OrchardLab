// SPDX-License-Identifier: GPL-3.0-or-later
#include "kernel_calls.h"
#include "gen/trap_names.inc"

namespace orchard::runtime {
bool KernelExports::bind(const Space& space, const Image& library, uint64_t getpid, uint64_t output)
{
    if (getpid == output || (getpid | output) & 3 || !library.contains(getpid, 5) ||
        !library.contains(output, 5)) return false;
    pid = space.view(getpid, 128, 5);
    write = space.view(output, 128, 5);
    size_t count = 0;
    for (auto& segment : library.segments) {
        if (!(segment.prot & 2) || !segment.size) continue;
        auto bytes = space.view(segment.address, segment.size, 3);
        if (!bytes) continue;
        if (count >= words.size()) return false;
        words[count++] = bytes;
    }
    return count && pid && write;
}

namespace {
// Small A64 user-mode interpreter for the two cached BSD wrappers. It reads
// only the resolved export windows and one library-owned word. An SVC is an
// event for the existing iDroid broker, never an instruction on the host.
struct Call {
    KernelState& state;
    const KernelExports& functions;
    Bytes code;
    uint64_t x[32]{};
    bool lessOrEqual = false, compared = false, success = false, exclusive = false;
    int (*getPid)() = nullptr;
    long (*output)(int, const void*, unsigned long) = nullptr;
    uint64_t args[3]{};

    bool cell(uint64_t addr) {
        if (!getPid || (addr & 3)) return false;
        if (state.cell) return state.cell == addr;
        for (const auto& region : functions.words) {
            auto base = reinterpret_cast<uintptr_t>(region.data);
            if (addr < base || !region.contains(addr - base, 4)) continue;
            state.cell = addr;
            state.cached = region.u32(addr - base);
            return true;
        }
        return false;
    }

    bool trap() {
        if (success) return false;
        if (getPid && x[16] == idroid::gen::B_getpid) {
            const int value = getPid();
            if (value <= 0) return false;
            x[0] = static_cast<unsigned>(value);
        } else if (output && x[16] == idroid::gen::B_write &&
                   x[0] == args[0] && x[1] == args[1] && x[2] == args[2]) {
            const long n = output(static_cast<int>(args[0]), reinterpret_cast<const void*>(args[1]), args[2]);
            if (n <= 0) return false;
            x[0] = static_cast<uint64_t>(n);
        } else return false;
        success = true;
        ++state.traps;
        return true;
    }

    bool run() {
        for (unsigned pc = 0, n = 0; n < 64; ++n) {
            if (!code.contains(pc, 4)) return false;
            uint32_t op = code.u32(pc);
            const unsigned rd = op & 31, rn = (op >> 5) & 31, rm = (op >> 16) & 31;
            const uint32_t imm = (op >> 10) & 4095;
            const uint64_t address = reinterpret_cast<uintptr_t>(code.data + pc);
            const auto next = pc + 4;
            ++state.steps;
            x[31] = 0;
            if (op == 0xd65f03c0) { // RET
                if (getPid && !success && state.cell && state.cached && x[0] == state.cached) {
                    ++state.hits;
                    return true;
                }
                return success;
            }
            if (op == 0xd4001001) { // SVC #0x80
                if (!trap()) return false;
            } else if ((op & 0x9f000000) == 0x90000000) { // ADRP
                int64_t page = (((op >> 5) & 0x7ffff) << 2) | ((op >> 29) & 3);
                if (page >= (1 << 20)) page -= 1 << 21;
                x[rd] = (address & ~4095ull) + page * 4096;
            } else if ((op & 0xffc00000) == 0x91000000) { // ADD Xd, Xn, immediate
                if (rn == 31 || rd == 31) return false;
                x[rd] = x[rn] + imm;
            } else if ((op & 0x7f800000) == 0x52800000) { // MOVZ
                const unsigned shift = ((op >> 21) & 3) * 16;
                if (!(op >> 31) && shift >= 32) return false;
                x[rd] = uint64_t((op >> 5) & 65535) << shift;
            } else if ((op & 0x7fe0ffe0) == 0x2a0003e0) { // MOV register
                x[rd] = op >> 31 ? x[rm] : uint32_t(x[rm]);
            } else if ((op & 0xffc00000) == 0xb9400000) { // LDR Wt
                if (!cell(x[rn] + 4 * imm)) return false;
                x[rd] = state.cached;
            } else if ((op & 0xffc0001f) == 0x7100001f) { // CMP Wn, immediate
                lessOrEqual = int32_t(x[rn]) <= int32_t(imm);
                compared = true;
            } else if ((op & 0xff000010) == 0x54000000 || (op & 0xff000000) == 0x35000000) {
                bool take;
                if ((op & 0xff000000) == 0x35000000) take = uint32_t(x[rd]) != 0;
                else if ((op & 15) == 13 && compared) take = lessOrEqual;
                else if ((op & 15) == 3 && success) take = true; // B.LO after an accepted call
                else return false;
                const unsigned delta = (op >> 5) & 0x7ffff;
                if (take) {
                    if (!delta || delta >= 0x40000) return false;
                    pc += delta * 4;
                    continue;
                }
            } else if ((op & 0xfffffc00) == 0x885f7c00) { // LDXR Wt
                if (!cell(x[rn])) return false;
                exclusive = true;
                x[rd] = state.cached;
            } else if ((op & 0xffe0fc00) == 0x88007c00) { // STXR Ws, Wt
                if (!exclusive || !success || !cell(x[rn]) || x[rd] != x[0]) return false;
                state.cached = uint32_t(x[rd]);
                x[rm] = 0;
                exclusive = false;
            } else return false;
            pc = next;
        }
        return false;
    }
};
}

int KernelState::pid(const KernelExports& code, int (*callback)())
{
    Call call{*this, code, code.pid};
    call.getPid = callback;
    return call.run() ? static_cast<int>(call.x[0]) : -1;
}

long KernelState::write(const KernelExports& code, int fd, const void* data, unsigned long size,
                        long (*callback)(int, const void*, unsigned long))
{
    Call call{*this, code, code.write};
    call.output = callback;
    call.args[0] = call.x[0] = fd;
    call.args[1] = call.x[1] = reinterpret_cast<uintptr_t>(data);
    call.args[2] = call.x[2] = size;
    return call.run() ? static_cast<long>(call.x[0]) : -1;
}
}
