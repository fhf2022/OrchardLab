// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "layout.h"
#include "vm.h"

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
inline constexpr uintptr_t output = stackTop - idroid::vm::kPage + 256;
extern "C" unsigned orchard_services(void*, void (*)(Call*));
void serve(Call* call);

struct ReplyPorts {
    int task = -1;
    uint32_t ports[2]{};
    uint32_t initial = 0;
    bool open();
    bool deliver(unsigned index, unsigned sequence, Call& call, Reply& reply) const;
    bool close();
};
} // namespace orchard::direct
