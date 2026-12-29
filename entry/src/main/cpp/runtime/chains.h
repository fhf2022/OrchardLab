// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "image.h"

namespace orchard::runtime {
struct Import {
    std::string_view name;
    uint32_t library;
    bool weak;
    int64_t addend;
};

// A description of a fixup, never a callable pointer. Keep the complete
// encoding, including authentication attributes, on all authenticated sites.
struct Site {
    uint64_t location, raw, target;
    int64_t addend;
    bool bind, authenticated;
};
struct Chains {
    std::vector<Import> imports;
    std::vector<Site> sites;
    uint32_t binds = 0, authenticated = 0;
    bool read(const Image& image);
private:
    bool page(const Image& image, uint64_t address, unsigned pageSize, unsigned offset, unsigned format);
};
}
