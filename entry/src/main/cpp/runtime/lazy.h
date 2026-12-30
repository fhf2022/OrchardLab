// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "cache.h"
#include "kernel_calls.h"
#include "../layout.h"

namespace orchard::runtime {
class LazyGuest {
    Cache cache;
    KernelExports functions;
    uintptr_t helpers[helloImports]{};
    bool active = false;
public:
    LazyGuest() = default;
    LazyGuest(const LazyGuest&) = delete;
    ~LazyGuest();
    bool prepare(const RuntimeRoot& directory, GuestLaunch& launch, LazyCheck& check);
    bool unchanged() const;
};
}
