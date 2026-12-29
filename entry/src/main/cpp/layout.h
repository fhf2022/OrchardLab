// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

namespace orchard {
inline constexpr uintptr_t stackTop = 0x170000000ull;
struct Region {
    uintptr_t base;
    size_t size;
    const char* key;
    const char* label;
};
std::span<const Region> regions();
int testReservation(const Region& region);
struct LayoutResult {
    unsigned segments = 0;
    bool rejectedInvalid = false;
    bool rejectedOverlap = false;
    bool loaded = false;
    bool bsdTime = false;
    bool machTime = false;
    bool bounds = false;
    bool bsdFrame = false;
    bool indirectFrame = false;
    bool machFrame = false;
    bool errorFrame = false;
    size_t matchedBytes = 0;
    bool nativeResult = false;
    bool stackArgs = false;
    bool stackLimits = false;
    size_t serviceBytes = 0;
    unsigned serviceStatus = 0;
    bool serviceData = false;
    bool serviceGuard = false;
    int error = 0;
};
LayoutResult inspectLayout();
bool matchesNative(std::span<const uint8_t> code, const uint8_t* begin, const uint8_t* end, uintptr_t entry);
void testDirect(LayoutResult& result, std::span<const uint8_t> code);

struct SparseResult {
    unsigned availableGiB = 0;
    unsigned longestGiB = 0;
    bool excluded = false;
    bool allocated = false;
    bool released = false;
    int error = 0;
};
SparseResult inspectSparse();

struct WorkerResult {
    bool arena = false;
    bool ports = false;
    bool rightsReleased = false;
    unsigned messages = 0;
    unsigned retries = 0;
    bool recycled = false;
    bool released = false;
    unsigned started = 0;
    unsigned replies = 0;
    bool isolated = false;
    bool reaped = false;
    int error = 0;
};
WorkerResult testWorkers(bool earlyExit);

struct CompactResult {
    bool reserved = false;
    bool layout = false;
    bool large = false;
    bool released = false;
    WorkerResult workers;
    bool disconnect = false;
    int error = 0;
};
CompactResult inspectCompact();
}
