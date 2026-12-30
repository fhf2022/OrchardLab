// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "resolver.h"

namespace orchard::runtime {
// Local, data-only pages. No callable native pointer is exported to ArkTS.
struct Relocations {
    uint64_t updated = 0, authenticated = 0, deferred = 0;
    bool signedCode = false, signedData = false;
    bool apply(const Cache& cache, const Space& staged, const Image& image, uint64_t slide,
               const Chains& chains, const Resolution& bindings);
    bool cachePage(const Cache& cache, uint64_t page, uint16_t start);
};
}
