// SPDX-License-Identifier: GPL-3.0-or-later
#include "a64.h"

extern "C" uint64_t orchard_integer_test(uint64_t, uint64_t);
extern "C" const uint8_t orchard_integer_end[];

namespace orchard::runtime::a64 {
namespace {
struct TestBus final : Bus {
    static constexpr uint64_t base = 0x10000;
    Bytes code{};
    Bytes fetch(uint64_t address) const override {
        return address < base ? Bytes{} : code.slice(address - base, 4);
    }
    bool read(uint64_t, void*, size_t) override { return false; }
    bool write(uint64_t, const void*, size_t) override { return false; }
    bool pointer(uint64_t) const override { return false; }
    bool systemRegister(uint32_t, uint64_t&) override { return false; }
    bool service(uint64_t*, uint32_t&) override { return false; }
};
}

unsigned compareNative()
{
    TestBus bus;
    auto source = reinterpret_cast<const uint8_t*>(&orchard_integer_test);
    bus.code = {source, reinterpret_cast<uintptr_t>(orchard_integer_end) - reinterpret_cast<uintptr_t>(source)};
    auto check = [&](uint64_t a, uint64_t b) {
        Cpu cpu{bus, TestBus::base, 0};
        cpu.x[0] = a;
        cpu.x[1] = b;
        cpu.run(64);
        return cpu.returns == 1 && cpu.stopped == 0 && cpu.x[0] == orchard_integer_test(a, b);
    };
    unsigned matches = 0;
    constexpr uint64_t edge[] = {0, 1, 0x7fffffff, 0x80000000, 0xffffffff, 1ull << 48, 1ull << 63, UINT64_MAX};
    for (auto a : edge) for (auto b : edge) matches += check(a, b);
    uint64_t x = 0xbec547af59;
    for (unsigned i = 0; i < 192; ++i) {
        auto a = x;
        x = x * 6364136223846793005ull + 1;
        matches += check(a, x);
    }
    return matches;
}

bool rejectsUnsupported()
{
    TestBus bus;
    auto stopped = [&](uint32_t instruction, std::string_view reason) {
        bus.code = {reinterpret_cast<uint8_t*>(&instruction), 4};
        Cpu cpu{bus, TestBus::base, 0};
        cpu.run(8);
        return cpu.reason == reason;
    };
    return stopped(0, "unsupported") && stopped(0xd4001001, "service") &&
           stopped(0xf9000020, "store") && stopped(0xf9400020, "load") && stopped(0x14000000, "budget");
}
}
