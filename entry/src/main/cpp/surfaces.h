// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

struct GuestFrame;

namespace orchard {
struct CpuSurface {
    uint32_t id = 0;
    uint32_t port = 0;
    GuestFrame* frame = nullptr;
    bool held = false;
    bool client = false;
    bool writing = false;
    bool open();
    bool complete();
    bool handoff();
    bool close();
};
} // namespace orchard
