// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include "cache.h"
#include "../layout.h"
#include "vm.h"
#include <cerrno>

namespace orchard::runtime {
using namespace idroid::vm;
using std::to_string;
std::vector<std::string> inspect()
{
    File directory(AT_FDCWD, runtimeDir, true);
    if (directory.fd < 0) {
        if (errno == ENOENT) return {"info|runtime|absent"};
        return {"fail|runtime|directory errno=" + to_string(errno)};
    }
    Cache cache;
    if (!cache.load(directory.fd)) {
        return {"fail|runtime|" + cache.step + (cache.error ? " errno=" + to_string(cache.error) : "")};
    }
    std::vector<std::string> report;
    auto check = [&](std::string name, bool ok, std::string message) {
        report.push_back((ok ? "ok|" : "fail|") + name + "|" + message);
    };
    check("runtime", cache.parts == 82, "24B156 · " + to_string(cache.parts) + " files");
    check("cachemap", cache.mappings == 107 && cache.holes == 42 &&
        cache.memory.count() == cache.mappings + cache.holes + 1,
        to_string(cache.mappings) + " maps · " + to_string(cache.holes) + " guards");
    check("cacheindex", cache.images.size() == 4766 && !cache.lookup("/missing"),
        to_string(cache.images.size()) + " Mach-O");
    Space collision;
    check("cacheguard", collision.map(cache.dyld & ~(kPage - 1), kPage, 0) == EEXIST &&
        !cache.memory.view(kSharedRegionBase - 1, 1) && !cache.memory.view(cache.dynamic - 1, 2) &&
        !cache.memory.view(kSharedRegionBase + cache.size, 1) && !cache.memory.view(UINT64_MAX, 8) &&
        cache.memory.view(cache.dynamic, kPage).u64(0) == 0, "EEXIST · 4 bounds");
    cache.images.clear();
    check("cachefree", cache.memory.clear() &&
        !testReservation({kSharedRegionBase, cache.size, "", ""}),
        to_string(cache.size / 1024) + " KiB");
    return report;
}
}
