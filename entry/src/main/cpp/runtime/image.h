// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "mapping.h"

namespace orchard::runtime {
struct Dependency {
    std::string_view path;
    bool reexport, weak;
};
struct Segment {
    uint64_t address, size, offset, fileSize;
    unsigned prot;
    bool contains(uint64_t a, uint64_t n) const {
        return a >= address && a - address <= size && n <= size - (a - address);
    }
};

// The owner of the underlying file/cache must outlive its parsed views.
struct Image {
    unsigned type = 0, subtype = 0;
    uint64_t initializer = 0;
    uint64_t base = 0, entry = 0, apiSlot = 0, helperSlot = 0;
    std::string_view installName, linker;
    std::vector<Dependency> libraries;
    std::vector<Segment> segments;
    Bytes uuid, exports, fixups, file;
    Bytes rebases, binds, lazyBinds;
    bool parse(Bytes bytes, const Space* cache = nullptr);
    bool fromCache(const Space& cache, uint64_t address);
    bool contains(uint64_t address, unsigned prot = 1) const;
    Bytes at(uint64_t address, size_t length) const;
    bool stage(Space& space, uint64_t slide) const;
};

struct DiskImage {
    std::vector<uint8_t> data;
    uint64_t inode = 0;
    uint32_t device = 0;
    Image image;
    bool read(int directory, const char* name, unsigned type);
};
}
