// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

extern "C" int orchard_guest_main(int, const char* const*, const char* const*, const char* const*);
struct GuestFrame;
extern "C" int orchard_hello_main(int, char**);
extern "C" int orchard_draw(GuestFrame*, int, const void*);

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

namespace runtime { struct KernelExports; }
struct KernelStats {
    unsigned steps = 0, traps = 0, hits = 0;
};
struct WorkerResult {
    KernelStats kernel;
    bool arena = false;
    bool ports = false;
    bool processes = false;
    bool unbound = false;
    unsigned identities = 0;
    unsigned stackCalls = 0;
    unsigned lines = 0;
    bool rightsReleased = false;
    unsigned messages = 0;
    unsigned retries = 0;
    unsigned imports = 0;
    unsigned frames = 0;
    bool surfaces = false;
    bool seeds = false;
    bool handoff = false;
    bool surfacesReleased = false;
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
enum class GuestImport { Clock, Scale, Pid, Parent, Write, Frame, Draw };
inline constexpr unsigned importCount = 7;
inline constexpr unsigned helloImports = 2;
// Five brokered calls, one framebuffer and one drawing library import per entry.
inline constexpr unsigned brokerCalls = importCount - 2;
inline constexpr unsigned streamRounds = 16;
struct HelloSession {
    const char* apple[2];
    std::string transcript;
    const char* path(unsigned i) const { return apple[i] + sizeof("executable_path=") - 1; }
};
struct LazyCheck {
    KernelStats kernel;
    bool present = false, metadata = false, providers = false, invalid = false, isolated = false;
};
struct GuestLaunch {
    const char* inputs[3][2]{};
    size_t codeBytes = 0;
    size_t libraryBytes = 0;
    GuestImport imports[importCount]{};
    bool interactive = false;
    HelloSession* hello = nullptr;
    const runtime::KernelExports* functions = nullptr;
    bool lazy = false;
    uintptr_t offsets[helloImports]{};
    unsigned rounds = 1;
};
bool bindHello(std::span<const uint8_t> file, uint64_t codeStart, uint64_t codeEnd,
               GuestImport (&imports)[importCount]);
size_t verifyDrawingLibrary(std::span<const uint8_t> file, bool testErrors);
bool bindImports(std::span<const uint8_t> file, uint64_t codeEnd, GuestImport (&imports)[importCount]);
bool testImportErrors(std::span<const uint8_t> file, uint64_t codeEnd);
WorkerResult runWorkers(bool earlyExit, const GuestLaunch& launch, GuestFrame* frame = nullptr);
bool helloReport(const char* name, std::string& text, LazyCheck* check = nullptr);
int runSum(const char* left, const char* right, GuestFrame* frame = nullptr);

struct CompactResult {
    bool reserved = false;
    bool layout = false;
    bool large = false;
    bool released = false;
    size_t guestBytes = 0;
    size_t libraryBytes = 0;
    bool bindChecks = false;
    GuestImport imports[importCount]{};
    WorkerResult workers;
    bool disconnect = false;
    bool stream = false;
    size_t helloBytes = 0;
    int error = 0;
};
CompactResult inspectCompact();
}
