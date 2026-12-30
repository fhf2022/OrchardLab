// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "mapping.h"
#include <unordered_map>

namespace orchard::runtime {
struct SlideTable {
    uint64_t address;
    uint64_t bytes;
    uint64_t flags;
    std::vector<uint8_t> info;
};

struct Cache {
    static constexpr char guestPath[] =
        "/System/Cryptexes/OS/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e";
    Space memory;
    uint64_t inode = 0, fileSize = 0;
    uint32_t device = 0;
    std::unordered_map<std::string_view, uint64_t> images;
    std::vector<SlideTable> slides;
    std::vector<Bytes> stubs;
    uint64_t size = 0, dynamic = 0, bytes = 0, dyld = 0, entry = 0;
    uint32_t parts = 0, mappings = 0, holes = 0;
    int error = 0;
    std::string step;
    bool load(const RuntimeRoot& root);
    uint64_t lookup(std::string_view name) const;
private:
    uint64_t cursor = 0;
    Bytes paths;
    std::vector<uint64_t> ordinals;
    bool loadFile(int dir, const std::string& name, Bytes record);
    bool index(Bytes header);
};
}
