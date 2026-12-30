// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bytes.h"
#include <fcntl.h>
#include <unistd.h>
#include <string>
#include <vector>

namespace orchard::runtime {
inline constexpr char runtimeDir[] = "/data/storage/el2/base/haps/entry/files/orchard-runtime/24B156";

struct File {
    int fd;
    uint64_t length = 0, inode = 0;
    explicit File(int parent, const char* name, bool directory = false);
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    ~File() { if (fd >= 0) close(fd); }
    bool read(void* buffer, size_t count, uint64_t offset = 0) const;
};

// Both the interpreter diagnostics and lazy binder must see one root.
struct RuntimeRoot : File {
    bool installed = false;
    int error = 0;
    RuntimeRoot();
};

struct Region {
    uint64_t start, end;
    unsigned guestProt, maximum;
    bool guard;
};

// Fixed, private, non-executable views. Only owned mappings are ever released.
class Space {
    std::vector<Region> ranges;
public:
    Space() = default;
    Space(const Space&) = delete;
    Space& operator=(const Space&) = delete;
    ~Space() { clear(); }
    int map(uint64_t addr, uint64_t size, unsigned guestProt, int fd = -1, uint64_t offset = 0, unsigned maximum = 0);
    bool privateDataPage(uint64_t page) const;
    bool clear();
    Bytes view(uint64_t addr, size_t count, unsigned required = 1) const;
    const std::vector<Region>& regions() const { return ranges; }
    size_t count() const { return ranges.size(); }
};
}
