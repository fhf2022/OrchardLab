// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bytes.h"
#include <array>
#include <string>

namespace orchard::runtime::a64 {
// A closed user-mode bus. There is no pass-through of guest system calls,
// addresses, stack registers, or instructions to the host kernel.
struct Bus {
    virtual Bytes fetch(uint64_t pc) const = 0;
    virtual bool read(uint64_t addr, void* value, size_t size) = 0;
    virtual bool write(uint64_t addr, const void* value, size_t size) = 0;
    virtual bool pointer(uint64_t address) const = 0;
    virtual bool systemRegister(uint32_t op, uint64_t& value) = 0;
    virtual bool service(uint64_t* x, uint32_t& flags) = 0;
};

unsigned compareNative();
unsigned checkMemoryOps();
bool rejectsUnsupported();

struct Cpu {
    Bus& bus;
    uint64_t pc, sp;
    uint64_t x[31]{};
    std::array<std::array<uint8_t, 16>, 32> v{};
    uint32_t flags = 0;
    unsigned steps = 0, calls = 0, returns = 0, services = 0;
    uint64_t stopped = 0, exclusiveAddress = 0;
    unsigned exclusiveBytes = 0, branchType = 0;
    const char* reason = "unsupported";
    bool run(unsigned limit, uint64_t until = 0);
private:
    bool step(uint32_t op);
    bool transfer(uint32_t op);
    bool execute(uint32_t op);
    bool auth(uint32_t op);
    bool regTransfer(unsigned d, uint64_t addr, unsigned size, bool load, bool vector,
                     bool sign = false, bool wide = true);
    bool condition(unsigned cc) const;
    void nz(uint64_t value, bool wide);
    uint64_t sum(uint64_t a, uint64_t b, bool subtract, bool setFlags, bool wide);
    uint64_t get(unsigned i, bool stack = false) const { return i == 31 ? (stack ? sp : 0) : x[i]; }
    void put(unsigned i, uint64_t bits, bool wide = true, bool stack = false) {
        if (!wide) bits = static_cast<uint32_t>(bits);
        if (i != 31) x[i] = bits;
        else if (stack) sp = bits;
    }
    bool fail(const char* label) { reason = label; return false; }
};
}
