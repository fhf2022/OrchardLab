// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "layout.h"
#include "vm.h"
#include <string_view>

namespace orchard::direct {
struct Call {
    uint64_t x0, x1, x16, flags;
};
struct Reply {
    uint64_t first[2], second[2];
    uint32_t ratio[2];
    uint8_t guard[24];
};
static_assert(sizeof(Call) == 32 && sizeof(Reply) == 64);
// The upper page holds only broker scratch, separated from the guest stack
// by an inaccessible page. The original guard remains at the lower end.
inline constexpr uintptr_t stackLow = stackTop - (8ull << 20);
inline constexpr uintptr_t stackHigh = stackTop - 2 * idroid::vm::kPage;
inline constexpr uintptr_t output = stackTop - idroid::vm::kPage + 256;
extern "C" unsigned orchard_services(void*, void (*)(Call*));
void serve(Call* call);

inline constexpr int32_t brokerPid = 100;
inline constexpr int32_t guestPid(unsigned i) { return brokerPid + 1 + i; }

struct Line { char data[96]; }; // bounded to the guest printf buffer
struct Console {
    int channel[2] = {-1, -1};
    int value = -1;
    bool open();
    bool receive(int task, Call& call, const Line& line, std::string_view expected = {},
                 std::string* transcript = nullptr);
    bool matches(int expected);
    ~Console();
    Console() = default;
    Console(const Console&) = delete;
};

struct ProcessSession {
    struct Binding { int task = -1; int32_t host = -1; };
    Binding clients[2];
    bool active = false;
    bool open();
    bool bind(unsigned i, int task, int32_t host);
    bool identity(unsigned i, Call& call);
    bool remove(unsigned i);
    bool close();
};

struct ReplyPorts {
    struct Endpoint {
        int task = -1;
        uint32_t receive = 0;
        uint32_t send = 0;
    };
    int broker = -1;
    Endpoint endpoints[2];
    uint32_t initial = 0;
    unsigned retries = 0;
    bool open();
    bool deliver(unsigned index, unsigned sequence, Call& call, Reply& reply);
    bool retire(unsigned index);
    bool close();
};
} // namespace orchard::direct
