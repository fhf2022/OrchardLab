// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>

extern "C" int orchard_guest_main(int, const char* const*, const char* const*, const char* const*);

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
    unsigned imports = 0;
    int values[2] = {-1, -1};
    bool rejectedInput = false;
    bool recycled = false;
    bool released = false;
    unsigned started = 0;
    unsigned replies = 0;
    bool isolated = false;
    bool reaped = false;
    int error = 0;
};
enum class TimeImport { Clock, Scale };
struct GuestLaunch {
    uintptr_t stacks[3]{};
    size_t codeBytes = 0;
    TimeImport imports[2]{};
    bool interactive = false;
};
bool bindTimeImports(std::span<const uint8_t> file, uint64_t codeEnd, TimeImport (&imports)[2]);
bool testImportErrors(std::span<const uint8_t> file, uint64_t codeEnd);
WorkerResult runWorkers(bool earlyExit, const GuestLaunch& launch);
int runSum(const char* left, const char* right);

struct CompactResult {
    bool reserved = false;
    bool layout = false;
    bool large = false;
    bool released = false;
    size_t guestBytes = 0;
    bool bindChecks = false;
    bool scaleFirst = false;
    WorkerResult workers;
    bool disconnect = false;
    int error = 0;
};
CompactResult inspectCompact();
}
