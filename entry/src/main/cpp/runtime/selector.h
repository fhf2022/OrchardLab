// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "resolver.h"

namespace orchard::runtime {
struct Selectors {
    unsigned finished = 0, steps = 0, reads = 0;
    bool run(const Cache& cache, const Resolver& graph, Resolution& list);
};
}
