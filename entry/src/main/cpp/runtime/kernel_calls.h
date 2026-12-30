// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "image.h"
#include <array>

namespace orchard::runtime {
struct KernelExports {
    Bytes pid, write;
    std::array<Bytes, 12> words{};
    bool bind(const Space& space, const Image& library, uint64_t getpid, uint64_t output);
};

// Single-threaded, process-private state for just the exported PID cache word.
struct KernelState {
    uint64_t cell = 0;
    uint32_t cached = 0;
    uint32_t steps = 0, traps = 0, hits = 0;
    int pid(const KernelExports& functions, int (*callback)());
    long write(const KernelExports& functions, int fd, const void* data, unsigned long size,
               long (*callback)(int, const void*, unsigned long));
};
}
