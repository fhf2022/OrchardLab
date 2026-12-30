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
    static constexpr uint64_t slot = 0x20000;
    std::array<uint64_t, 2> words{};
    bool read(uint64_t addr, void* dst, size_t size) override {
        if (addr != slot || size > sizeof words) return false;
        memcpy(dst, words.data(), size);
        return true;
    }
    bool write(uint64_t addr, const void* src, size_t size) override {
        if (addr != slot || size > sizeof words) return false;
        memcpy(words.data(), src, size);
        return true;
    }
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

unsigned checkMemoryOps()
{
    TestBus bus;
    const auto run = [&](std::initializer_list<uint32_t> ops, uint64_t first, uint64_t second, uint64_t at = TestBus::slot) {
        bus.words = {first, second};
        bus.code = {reinterpret_cast<const uint8_t*>(ops.begin()), ops.size() * 4};
        Cpu cpu{bus, TestBus::base, 0};
        cpu.x[0] = 10;
        cpu.x[1] = 20;
        cpu.x[2] = 30;
        cpu.x[3] = 40;
        cpu.x[4] = at;
        cpu.run(16);
        return cpu;
    };
    // Encoded from local ARM64 test snippets. Check exclusive reservation,
    // invalidation, pair width, comparison failure, alignment and lane overlap.
    unsigned n = 0;
    auto one = run({0x885f7c80, 0x88037c82, 0x88057c82}, 10, 20);
    n += one.steps == 3 && one.x[0] == 10 && !one.x[3] && one.x[5] == 1 && bus.words[0] == 30;
    auto clear = run({0xc85ffc80, 0xd5033f5f, 0xc803fc82}, 4, 7);
    n += clear.steps == 3 && clear.x[0] == 4 && clear.x[3] == 1 && bus.words[0] == 4;
    auto pair = run({0x48207c82}, 10, 20);
    n += pair.x[0] == 10 && pair.x[1] == 20 && bus.words[0] == 30 && bus.words[1] == 40;
    auto mismatch = run({0x48207c82}, 10, 21);
    n += mismatch.x[0] == 10 && mismatch.x[1] == 21 && bus.words[0] == 10 && bus.words[1] == 21;
    auto narrow = run({0x08207c82}, 10 | (20ull << 32), 5);
    n += narrow.x[1] == 20 && bus.words[0] == (30 | (40ull << 32)) && bus.words[1] == 5;
    auto unaligned = run({0x48207c82}, 10, 20, TestBus::slot + 4);
    n += unaligned.steps == 1 && bus.words[0] == 10 && bus.words[1] == 20 && unaligned.returns == 0 &&
        std::string_view(unaligned.reason) == "unsupported";
    auto vector = run({0x4f004522, 0x0ea12843, 0x6e180463}, 0, 0);
    const std::array<uint32_t, 4> expect{9u << 16, 9u << 16, 9u << 16, 9u << 16};
    n += vector.steps == 3 && !memcmp(vector.v[3].data(), expect.data(), 16);
    return n;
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
