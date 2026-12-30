// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "relocation.h"

namespace orchard::runtime {
struct SlideStats {
    uint64_t pages = 0, nonempty = 0, pointers = 0, authenticated = 0, tagged = 0;
    uint64_t outside = 0, selectedPages = 0, selectedPointers = 0, selectedAuth = 0;
    uint64_t selectedOutside = 0;
};

class Slides {
    const Cache& cache;
    std::vector<uint8_t> pageFlags;
    bool select(const Image& image);
    bool validate(const SlideTable& region) const;
    bool scan(const SlideTable& table);
public:
    SlideStats stats;
    explicit Slides(const Cache& cache) : cache(cache) {}
    bool materialize(Relocations& pages) const;
    bool inspect(const Resolver& graph, const Image& dyld);
};
}
