// SPDX-License-Identifier: GPL-3.0-or-later
#include "direct.h"
#include "runtime/lazy.h"
#include "commpage.h"
#include "darwin.h"
#include "gen/trap_names.inc"
#include "loader.h"
#include "macho.h"
#include "trap.h"
#include "vm.h"
#include <sys/mman.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <unistd.h>
#include <array>
#include <cerrno>
#include <cstring>
#include <span>

extern "C" const uint8_t orchard_sample[], orchard_end[];
extern "C" const uint8_t guest_image[], guest_image_end[], orchard_guest_end[];
extern "C" const uint8_t hello_image[], hello_image_end[], orchard_hello_end[];
extern "C" const uint8_t draw_image[], draw_image_end[];
extern "C" const uint8_t __start_orchard_entry[], __stop_orchard_entry[];
extern "C" unsigned long orchard_main(const volatile unsigned long*, const volatile unsigned*,
                                       unsigned long, unsigned long);

namespace orchard {
namespace {
using namespace idroid::vm;
using Bytes = std::span<const uint8_t>;

// Match the stack constants in loader.cpp. The shared-cache interval is a sample.
constexpr size_t stack = (8ull << 20) + kPage;
constexpr Region plan[] = {
    {kGuestLo, 16ull << 20, "image", "16 MiB"},
    {stackTop - stack, stack, "stack", "8 MiB + guard"},
    {kSharedRegionBase, 4ull << 30, "cache", "4 GiB sample"},
    {kCommpageRo, kCommpage + kPage - kCommpageRo, "comm", "48 KiB"},
    {kHeapRangeLo, kHeapRangeHi - kHeapRangeLo, "heap", "10 GiB"}
};

// No MAP_FIXED, no executable mappings. A collision always belongs to the host.
struct Reservation {
    void* base = MAP_FAILED;
    size_t size = 0;
    Reservation() = default;
    Reservation(const Reservation&) = delete;
    Reservation& operator=(const Reservation&) = delete;
    ~Reservation() { if (base != MAP_FAILED) munmap(base, size); }

    int acquire(const Region& r) {
        size = r.size;
        void* requested = reinterpret_cast<void*>(r.base);
        base = mmap(requested, size, PROT_NONE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
        if (base == MAP_FAILED) return errno;
        return base == requested ? 0 : EADDRNOTAVAIL;
    }
};

constexpr size_t block = 1ull << 30;
constexpr size_t extent = kGuestHiDefault - kGuestLo;
static_assert(extent % block == 0);

// Start with every page excluded. Only give the allocator blocks we actually own.
// No mapping-changing vm::* API (such as reset/release) is used in the UI process.
struct SparseSpace {
    std::array<Reservation, extent / block> areas;
    ~SparseSpace() { mark(kGuestLo, extent, false); }

    bool owns(uint64_t addr, size_t length) const {
        if (!length || !range_in_guest(addr, length)) return false;
        const size_t first = (addr - kGuestLo) / block;
        const size_t last = (addr - kGuestLo + length - 1) / block;
        if (last >= areas.size()) return false;
        for (size_t i = first; i <= last; ++i) {
            if (areas[i].base != reinterpret_cast<void*>(kGuestLo + i * block)) return false;
        }
        return true;
    }

    bool checkPage(uint64_t address, uint64_t value) const {
        if (!owns(address, kPage)) return false;
        auto* word = reinterpret_cast<uint64_t*>(address);
        if (mprotect(word, kPage, PROT_READ | PROT_WRITE) != 0) return false;
        *word = value;
        uint64_t readback = 0;
        const bool ok = idroid::trap::copy_in(&readback, address, sizeof readback) && readback == value;
        return mprotect(word, kPage, PROT_NONE) == 0 && ok;
    }

    void exercise(SparseResult& result) {
        unsigned run = 0;
        for (size_t i = 0; i < areas.size(); ++i) {
            const uintptr_t address = kGuestLo + i * block;
            const int error = areas[i].acquire({address, block, nullptr, nullptr});
            if (error == EEXIST) {
                if (claim_if_free(address, kPage)) { result.error = EFAULT; return; }
                run = 0;
                continue;
            }
            if (error) { result.error = error; return; }
            ++result.availableGiB;
            if (++run > result.longestGiB) result.longestGiB = run;
            mark(address, block, false);
        }
        // Keep the loader's image, stack, shared cache and commpage nesting out of allocations.
        for (const auto& r : plan) {
            if (!owns(r.base, r.size)) { result.error = EEXIST; return; }
            if (r.base != kHeapRangeLo) mark(r.base, r.size, true);
        }
        mark(kNestingStart, kNestingEnd - kNestingStart, true);
        result.excluded = !claim_if_free(kGuestLo, kPage) && !claim_if_free(kCommpage, kPage);
        if (!result.excluded) return;
        constexpr size_t normalSize = 2ull << 20;
        constexpr size_t heapSize = 64ull << 10;
        const auto normal = allocate(normalSize, kAllocHint, normalSize);
        const auto heap = allocate(heapSize, kHeapRangeLo, heapSize, true);
        if (!owns(normal, normalSize) || !owns(heap, heapSize) ||
            normal % normalSize || heap % heapSize || normal + normalSize > kDefaultRangeEnd ||
            heap < kHeapRangeLo || heap + heapSize > kHeapRangeHi) return;
        result.allocated = checkPage(normal, 0x7341) && checkPage(normal + normalSize - kPage, 0x7342) &&
            checkPage(heap, 0x7343) && checkPage(heap + heapSize - kPage, 0x7344);
        mark(normal, normalSize, false);
        mark(heap, heapSize, false);
        result.released = claim_if_free(normal, normalSize) && claim_if_free(heap, heapSize);
    }
};

struct Segment {
    uint64_t addr, length, offset, bytes;
};
struct Image {
    std::array<Segment, 8> segments{};
    unsigned count = 0;
    uint64_t entry = 0;
    uint64_t codeOffset = 0, codeBytes = 0;
    uint64_t serviceOffset = 0, serviceBytes = 0;
};
}

// Compare a complete Mach-O code section with its separately linked ELF section.
// Only the named ELF function in the installed HAP can ever be called.
bool matchesNative(Bytes code, const uint8_t* begin, const uint8_t* end, uintptr_t entry)
{
    const auto start = reinterpret_cast<uintptr_t>(begin);
    const auto limit = reinterpret_cast<uintptr_t>(end);
    std::array<uint8_t, 4096> bytes{};
    if (limit <= start || limit - start != code.size() || code.size() > bytes.size() || start != entry) return false;
    iovec local{bytes.data(), code.size()}, remote{reinterpret_cast<void*>(start), code.size()};
    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == static_cast<ssize_t>(code.size()) &&
        memcmp(bytes.data(), code.data(), code.size()) == 0;
}

namespace {
// Exercise the same x16 decoder that handles guest traps. An ordinary N-API worker
// has no iDroid signal stack, so supply an explicit frame with no ThreadHost.
void testFrames(LayoutResult& result, uint64_t page)
{
    using namespace idroid;
    constexpr uint64_t carry = 1ull << 29;
    ucontext_t frame{};
    auto& cpu = frame.uc_mcontext;
    auto& x = cpu.regs;
    auto run = [&](int64_t number, uint64_t arg0, uint64_t arg1, bool initialCarry) {
        x[0] = arg0;
        x[1] = arg1;
        x[16] = static_cast<uint64_t>(number);
        cpu.pstate = initialCarry ? carry : 0;
        trap::dispatch_frame({&frame, nullptr});
    };
    auto validTime = [&](uint64_t address) {
        int64_t value[2]{};
        return x[0] == 0 && x[1] == 0 && !(cpu.pstate & carry) &&
            trap::copy_in(value, address, sizeof value) && value[0] > 0 &&
            value[1] >= 0 && value[1] < 1000000;
    };
    run(gen::B_gettimeofday, page + 64, 0, true);
    result.bsdFrame = validTime(page + 64);
    run(0, gen::B_gettimeofday, page + 96, true);
    result.indirectFrame = validTime(page + 96);
    run(-static_cast<int64_t>(gen::M_mach_timebase_info_trap), page + 128, 0, false);
    uint32_t ratio[2]{};
    result.machFrame = x[0] == 0 && trap::copy_in(ratio, page + 128, sizeof ratio) &&
        ratio[0] == commpage::kTimebaseNumer && ratio[1] == commpage::kTimebaseDenom;
    run(gen::B_gettimeofday, kGuestLo - 1, 0, false);
    result.errorFrame = x[0] == darwin::EFAULT_ && (cpu.pstate & carry) != 0;
    if (result.matchedBytes && result.bsdFrame && result.machFrame && result.errorFrame) {
        const auto* stamp = reinterpret_cast<const unsigned long*>(page + 64);
        const auto* scale = reinterpret_cast<const unsigned*>(page + 128);
        const auto expected = (uint64_t{commpage::kTimebaseNumer} << 32) | commpage::kTimebaseDenom;
        result.nativeResult = orchard_main(stamp, scale, (cpu.pstate & carry) != 0, x[0]) == expected &&
            orchard_main(stamp, scale, 0, x[0]) == 2;
    }
}

// Use the top 1 KiB of the writable page for the actual loader's KernelArgs.
// The time service tests use separate slots at the low end of the page.
void testStack(LayoutResult& result)
{
    constexpr uintptr_t lo = stackTop - 1024;
    constexpr char executable[] = "executable_path=/orchard/check";
    const char* args[] = {"/orchard/check", "--fixture"};
    const char* env[] = {"LANG=C"};
    const char* apple[] = {"th_port=0x0"};
    const auto build = [&](uintptr_t bottom, uintptr_t top, int count) {
        return idroid::loader::layout_stack_args(bottom, top, kGuestLo, executable,
                                                count, args, 1, env, 1, apple);
    };
    auto* buffer = reinterpret_cast<uint8_t*>(lo);
    std::array<uint8_t, 1024> original;
    original.fill(0xa5);
    memcpy(buffer, original.data(), original.size());
    result.stackLimits = !build(stackTop - 32, stackTop, 2) && !build(lo, stackTop - 8, 2) &&
        !build(lo, stackTop, -1) && !memcmp(original.data(), buffer, original.size());
    const auto sp = build(lo, stackTop, 2);
    uint64_t p[10]{}, tail[2]{};
    if (sp < lo || sp > stackTop - sizeof p || sp % 16 ||
        !idroid::trap::copy_in(p, sp, sizeof p) || p[0] != kGuestLo || p[1] != 2 ||
        p[4] || p[6] || p[9] || (p[7] % 8) || (p[8] % 8)) return;
    uint64_t next = sp + sizeof p;
    auto match = [&](uint64_t ptr, const char* value) {
        const size_t count = strlen(value) + 1;
        if (ptr < next || ptr > stackTop - sizeof tail - count) return false;
        next = ptr + count;
        return memcmp(reinterpret_cast<const void*>(ptr), value, count) == 0;
    };
    result.stackArgs = match(p[7], executable) && match(p[2], args[0]) && match(p[3], args[1]) &&
        match(p[5], env[0]) && match(p[8], apple[0]) &&
        idroid::trap::copy_in(tail, stackTop - sizeof tail, sizeof tail) && !tail[0] && !tail[1];
}

// Exercise the unmodified iDroid handlers on one private page of the test stack.
// These calls neither register a signal handler nor transfer control to Mach-O code.
void timeServices(LayoutResult& result, Bytes client)
{
    using namespace idroid;
    constexpr uint64_t page = stackTop - kPage;
    if (mprotect(reinterpret_cast<void*>(page), kPage, PROT_READ | PROT_WRITE) != 0) {
        result.error = errno;
        return;
    }
    testStack(result);
    ucontext_t registers{};
    trap::Ctx context{&registers, nullptr};
    uint64_t args[8]{page};
    timeval before{}, after{};
    int64_t value[2]{};
    gettimeofday(&before, nullptr);
    const auto clock = trap::bsd(context, gen::B_gettimeofday, args);
    gettimeofday(&after, nullptr);
    result.bsdTime = clock.err == 0 && trap::copy_in(value, page, sizeof value) &&
        value[0] >= before.tv_sec && value[0] <= after.tv_sec && value[1] >= 0 && value[1] < 1000000;
    args[0] = page + 32;
    uint32_t ratio[2]{};
    result.machTime = trap::mach(context, gen::M_mach_timebase_info_trap, args) == 0 &&
        trap::copy_in(ratio, page + 32, sizeof ratio) &&
        ratio[0] == commpage::kTimebaseNumer && ratio[1] == commpage::kTimebaseDenom;
    args[0] = kGuestLo - 1;
    result.bounds = trap::bsd(context, gen::B_gettimeofday, args).err == darwin::EFAULT_;
    if (result.bsdTime && result.machTime && result.bounds) testFrames(result, page);
    if (result.nativeResult) testDirect(result, client);
}

template<typename T>
T field(const uint8_t* p)
{
    T value;
    memcpy(&value, p, sizeof value);
    return value;
}

// Accept only the linked, unencrypted test executable embedded in this HAP.
// Parse commands with the exact routines used by the upstream loader.
bool decode(Bytes data, Image& image)
{
    namespace m = idroid::macho;
    if (data.size() < m::kHeaderSize) return false;
    const auto h = m::parse_header(data.data());
    if (h.magic != m::kMagic64 || h.cputype != m::kCpuTypeArm64 || h.filetype != 2 ||
        !m::commands_in_file(h.sizeofcmds, data.size())) return false;
    auto* commands = data.data() + m::kHeaderSize;
    uint32_t cursor = 0;
    uint64_t end = kGuestLo;
    bool ios = false;
    for (uint32_t i = 0; i < h.ncmds; ++i) {
        uint32_t kind = 0;
        const auto length = m::command_at(commands, h.sizeofcmds, cursor, &kind);
        if (length == 0) return false;
        auto* cmd = commands + cursor;
        cursor += length;
        if (kind == 0x19) { // LC_SEGMENT_64
            if (length < 72) return false;
            const Segment seg{field<uint64_t>(cmd+24), field<uint64_t>(cmd+32),
                              field<uint64_t>(cmd+40), field<uint64_t>(cmd+48)};
            if (seg.addr == 0 && seg.length == kGuestLo && seg.bytes == 0) continue;
            if (image.count == image.segments.size() || !seg.length || seg.addr < end ||
                seg.addr % kPage || !range_in_guest(seg.addr, seg.length) ||
                seg.addr + seg.length > kGuestLo + plan[0].size ||
                seg.bytes > seg.length || seg.offset > data.size() || seg.bytes > data.size() - seg.offset)
                return false;
            const auto count = field<uint32_t>(cmd + 64);
            if (count > (length - 72) / 80) return false;
            for (uint32_t j = 0; j < count; ++j) {
                const auto* section = cmd + 72 + j * 80;
                const bool service = !memcmp(section, "__orchard", 10);
                if ((!service && memcmp(section, "__text", 7)) || memcmp(section + 16, "__TEXT", 7)) continue;
                auto& offset = service ? image.serviceOffset : image.codeOffset;
                auto& bytes = service ? image.serviceBytes : image.codeBytes;
                if (bytes || seg.addr != kGuestLo || seg.offset != 0) return false;
                offset = field<uint32_t>(section + 48);
                bytes = field<uint64_t>(section + 40);
                if (!bytes || bytes % 4 || offset % 4 || offset > seg.bytes || bytes > seg.bytes - offset ||
                    field<uint64_t>(section + 32) != seg.addr + offset) return false;
            }
            end = seg.addr + seg.length;
            image.segments[image.count++] = seg;
        } else if (kind == 0x32) { // LC_BUILD_VERSION
            ios = length >= 24 && field<uint32_t>(cmd+8) == 2;
        } else if (kind == 0x80000028) { // LC_MAIN
            if (length < 24) return false;
            image.entry = field<uint64_t>(cmd+8);
        } else if (kind == m::kEncryptionInfo || kind == m::kEncryptionInfo64) {
            if (length < m::kEncryptionInfoSize || field<uint32_t>(cmd+16) != 0) return false;
        }
    }
    const auto& text = image.segments.front();
    return ios && cursor == h.sizeofcmds && image.count > 0 && text.addr == kGuestLo &&
           text.offset == 0 && image.entry >= m::kHeaderSize + h.sizeofcmds &&
           image.entry % 4 == 0 && image.entry == image.codeOffset &&
           image.codeBytes >= 4 && (!image.serviceBytes ||
           image.serviceOffset >= image.codeOffset + image.codeBytes);
}
}

std::span<const Region> regions() { return plan; }

int testReservation(const Region& region)
{
    Reservation memory;
    return memory.acquire(region);
}

SparseResult inspectSparse()
{
    // The upstream bitmap is process-wide. This diagnostic requires a pristine one.
    SparseResult result;
    if (guest_hi() != kGuestHiDefault || !claim_if_free(kGuestLo, extent)) {
        result.error = EBUSY;
        return result;
    }
    {
        SparseSpace space;
        space.exercise(result);
    }
    result.released = result.released && is_free(kGuestLo, extent);
    return result;
}

// Both images live only in our reserved data pages. Discard old contents
// before reusing a partially filled page in the second image.
static int loadData(Bytes data, const Image& image, bool& checkedZeroFill)
{
    for (unsigned i = 0; i < image.count; ++i) {
        const auto& seg = image.segments[i];
        auto* target = reinterpret_cast<uint8_t*>(seg.addr);
        if (mprotect(target, seg.length, PROT_READ | PROT_WRITE) != 0) return errno;
        memcpy(target, data.data() + seg.offset, seg.bytes);
        if (seg.length > seg.bytes) memset(target + seg.bytes, 0, seg.length - seg.bytes);
        if (mprotect(target, seg.length, PROT_READ) != 0) return errno;
        if (memcmp(target, data.data() + seg.offset, seg.bytes) != 0) return EIO;
        if (seg.bytes < seg.length) {
            for (size_t j = seg.bytes; j < seg.length; ++j) if (target[j] != 0) return EIO;
            checkedZeroFill = true;
        }
    }
    return 0;
}

static int prepareGuest(GuestLaunch& launch, const char* const (&inputs)[3][2], bool& bindChecks)
{
    const Bytes data(guest_image, reinterpret_cast<uintptr_t>(guest_image_end) -
                                  reinterpret_cast<uintptr_t>(guest_image));
    Image image;
    if (!decode(data, image) || image.serviceBytes || image.count != 4) return ENOEXEC;
    // The upper half of the 16 MiB data reservation holds the read-only library.
    // Its two file segments have equal file offsets and relative VM addresses.
    const auto libraryBase = kGuestLo + plan[0].size / 2;
    const auto& last = image.segments[image.count - 1];
    if (last.addr + last.length > libraryBase) return ENOEXEC;
    const auto length = reinterpret_cast<uintptr_t>(draw_image_end) - reinterpret_cast<uintptr_t>(draw_image);
    if (!length || length > plan[0].size / 2) return ENOEXEC;
    auto* lib = reinterpret_cast<uint8_t*>(libraryBase);
    if (mprotect(lib, round_up(length), PROT_READ | PROT_WRITE)) return errno;
    memcpy(lib, draw_image, length);
    if (mprotect(lib, round_up(length), PROT_READ)) return errno;
    launch.libraryBytes = verifyDrawingLibrary({lib, length}, !launch.interactive);
    if (!launch.libraryBytes) return ENOEXEC;
    const auto codeEnd = image.codeOffset + image.codeBytes;
    if (!bindImports(data, codeEnd, launch.imports)) return ENOEXEC;
    if (!launch.interactive) {
        bindChecks = testImportErrors(data, codeEnd);
        if (!bindChecks) return EPROTO;
    }
    bool zeroFill = false;
    if (int error = loadData(data, image, zeroFill)) return error;
    // LC_MAIN identifies the exact function compiled only for iOS. Always
    // call the named HAP symbol, never an address read from a Mach-O header.
    const auto entry = reinterpret_cast<uintptr_t>(&orchard_guest_main);
    const Bytes code(reinterpret_cast<const uint8_t*>(kGuestLo + image.entry), image.codeBytes);
    if (!matchesNative(code, reinterpret_cast<const uint8_t*>(entry), orchard_guest_end, entry)) return ENOEXEC;
    if (mprotect(reinterpret_cast<void*>(direct::stackLow), direct::stackHigh - direct::stackLow,
                 PROT_READ | PROT_WRITE)) return errno;
    memcpy(launch.inputs, inputs, sizeof launch.inputs);
    launch.codeBytes = image.codeBytes;
    return 0;
}

// Run the pinned upstream guest as a second executable, only after all
// workers for the drawing program are gone. Reuse its main image address.
static size_t runHello(const char* name, std::string* transcript, LazyCheck* check = nullptr)
{
    const Bytes file(hello_image, reinterpret_cast<uintptr_t>(hello_image_end) -
                                  reinterpret_cast<uintptr_t>(hello_image));
    Image image;
    GuestLaunch launch;
    const auto first = std::string("executable_path=/usr/local/bin/") + name;
    const auto second = std::string("executable_path=/orchard/") + name;
    HelloSession session{{first.c_str(), second.c_str()}, {}};
    launch.hello = &session;
    runtime::LazyGuest linked;
    if (check) {
        runtime::File directory(AT_FDCWD, runtime::runtimeDir, true);
        if (directory.fd >= 0) {
            if (!linked.prepare(directory.fd, launch, *check)) return 0;
        } else if (errno != ENOENT) return 0;
    }
    if (!launch.lazy) {
        bool zero = false;
        if (!decode(file, image) || image.count != 4 || image.serviceBytes || loadData(file, image, zero) ||
            !bindHello(file, image.codeOffset, image.codeOffset + image.codeBytes, launch.imports)) return 0;
        const auto* entry = reinterpret_cast<const uint8_t*>(&orchard_hello_main);
        const Bytes code(reinterpret_cast<const uint8_t*>(kGuestLo + image.entry), image.codeBytes);
        if (!matchesNative(code, entry, orchard_hello_end, reinterpret_cast<uintptr_t>(entry))) return 0;
    }
    const auto r = runWorkers(false, launch);
    if (check) check->kernel = r.kernel;
    if (r.error || !r.isolated || !r.reaped || !r.released || !r.recycled || !r.processes || !r.unbound ||
        !r.rightsReleased || r.identities != 2 || r.lines != 2 || r.imports != 4 || r.stackCalls != 4 ||
        r.messages != 4 || r.replies != 4 || r.retries != 4) return 0;
    if (launch.lazy && !(check->isolated = linked.unchanged())) return 0;
    if (transcript) *transcript = std::move(session.transcript);
    return launch.lazy ? kPage : image.codeBytes;
}

bool helloReport(const char* name, std::string& text, LazyCheck* check)
{
    text.clear();
    constexpr auto alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    if (!name || !*name || strnlen(name, 17) > 16 || strspn(name, alphabet) != strlen(name)) return false;
    Reservation image, stackArea;
    if (image.acquire(plan[0]) || stackArea.acquire(plan[1]) ||
        mprotect(reinterpret_cast<void*>(stackTop - kPage), kPage, PROT_READ | PROT_WRITE) ||
        mprotect(reinterpret_cast<void*>(direct::stackLow), direct::stackHigh - direct::stackLow,
                 PROT_READ | PROT_WRITE)) return false;
    LazyCheck local;
    return runHello(name, &text, check ? check : &local) && !text.empty();
}

// One interactive run reserves just the image and stack. The test broker
// calls both clients with the same inputs in opposite order and only accepts
// a result when both independent iOS entry calls agree.
int runSum(const char* left, const char* right, GuestFrame* frame)
{
    for (const char* arg : {left, right}) {
        if (!arg || !*arg || strnlen(arg, 5) > 4 || strspn(arg, "0123456789") != strlen(arg)) return -1;
    }
    Reservation image, stackArea;
    if (image.acquire(plan[0]) || stackArea.acquire(plan[1]) ||
        mprotect(reinterpret_cast<void*>(stackTop - kPage), kPage, PROT_READ | PROT_WRITE)) return -2;
    GuestLaunch launch;
    launch.interactive = true;
    const char* const args[][2] = {{left, right}, {right, left}, {}};
    bool unused = false;
    if (prepareGuest(launch, args, unused)) return -2;
    const auto r = runWorkers(false, launch, frame);
    if (r.error || !r.isolated || !r.reaped || !r.rightsReleased || !r.released || !r.recycled ||
        !r.processes || !r.unbound || r.imports != 2 * brokerCalls || r.identities != 4 || r.stackCalls != r.imports ||
        r.lines != 2 || r.frames != 2 ||
        r.messages != r.imports || r.replies != r.imports || r.values[0] != r.values[1] ||
        r.values[0] < 0 || r.values[0] > 19998) return -2;
    return r.values[0];
}

// Called only while our complete set of sample and stack addresses is reserved.
static LayoutResult loadSample()
{
    LayoutResult result;
    const Bytes data(orchard_sample, reinterpret_cast<uintptr_t>(orchard_end) -
                                     reinterpret_cast<uintptr_t>(orchard_sample));
    Image image, invalid;
    if (!decode(data, image) || !image.serviceBytes) { result.error = ENOEXEC; return result; }
    result.segments = image.count;
    if (matchesNative(data.subspan(image.codeOffset, image.codeBytes), __start_orchard_entry,
                      __stop_orchard_entry, reinterpret_cast<uintptr_t>(&orchard_main)))
        result.matchedBytes = image.codeBytes;
    result.rejectedInvalid = !decode(data.first(31), invalid) && !decode(data.first(data.size() - 1), invalid);

    result.rejectedOverlap = testReservation(plan[0]) == EEXIST;
    if (!result.rejectedOverlap) return result;
    bool checkedZeroFill = false;
    result.error = loadData(data, image, checkedZeroFill);
    result.loaded = !result.error && checkedZeroFill;
    if (result.loaded) timeServices(result, data.subspan(image.serviceOffset, image.serviceBytes));
    return result;
}

LayoutResult inspectLayout()
{
    Reservation memory[std::size(plan)];
    for (size_t i = 0; i < std::size(plan); ++i) {
        const int error = memory[i].acquire(plan[i]);
        if (error) return {.error = error};
    }
    return loadSample();
}

CompactResult inspectCompact()
{
    // The 72 GiB ceiling is 4 GiB-aligned and keeps the nesting area below 64 GiB.
    constexpr uint64_t hi = 72 * block;
    constexpr uint64_t size = hi - kGuestLo;
    constexpr uint64_t largeSize = 32 * block;
    CompactResult result;
    if (guest_hi() != kGuestHiDefault || !is_free(kGuestLo, extent)) return {.error = EBUSY};
    if (!try_reserve_range(hi)) return {.error = errno};
    result.reserved = guest_hi() == hi && !in_guest(hi) && in_guest(hi - 1) &&
        !is_free(kCommpage, kPage) && !range_in_guest(hi - kPage, 2 * kPage);
    for (const auto& r : plan) {
        if (!range_in_guest(r.base, r.size)) result.reserved = false;
        else if (r.base != kHeapRangeLo && r.base != kCommpageRo &&
                 !claim_if_free(r.base, r.size)) result.reserved = false;
    }
    if (result.reserved) {
        const auto data = loadSample();
        result.error = data.error;
        result.layout = data.loaded && data.rejectedOverlap && data.bsdFrame && data.indirectFrame &&
            data.machFrame && data.errorFrame && data.stackArgs && data.stackLimits && data.nativeResult &&
            data.serviceData && data.serviceGuard;
        GuestLaunch launch;
        constexpr const char* inputs[][2] = {{"17", "25"}, {"123", "456"}, {"19x", "8"}};
        if (result.layout) result.error = prepareGuest(launch, inputs, result.bindChecks);
        memcpy(result.imports, launch.imports, sizeof launch.imports);
        result.guestBytes = launch.codeBytes;
        result.libraryBytes = launch.libraryBytes;
        if (result.guestBytes) {
            result.workers = runWorkers(false, launch);
            if (result.workers.isolated && result.workers.released) {
                const auto recovery = runWorkers(true, launch);
                result.disconnect = recovery.reaped && recovery.isolated && recovery.replies == 12 &&
                    recovery.messages == 12 && recovery.retries == 12 && recovery.recycled &&
                    recovery.imports == 7 && recovery.identities == 2 && recovery.frames == 1 && recovery.lines == 1 &&
                    recovery.stackCalls == recovery.imports &&
                    recovery.processes && recovery.unbound &&
                    recovery.values[0] == -1 && recovery.values[1] == 579 &&
                    recovery.released && recovery.rightsReleased;
                if (result.disconnect) {
                    launch.interactive = true;
                    launch.rounds = streamRounds;
                    const auto stream = runWorkers(false, launch);
                    result.stream = stream.isolated && stream.reaped && stream.released && stream.recycled &&
                        stream.rightsReleased && stream.surfacesReleased && stream.seeds && stream.handoff &&
                        stream.started == 2 && stream.processes && stream.unbound &&
                        stream.imports == 2 * brokerCalls * streamRounds && stream.identities == 4 * streamRounds &&
                        stream.stackCalls == stream.imports && stream.replies == stream.imports &&
                        stream.messages == stream.replies &&
                        stream.retries == stream.replies && stream.frames == 2 * streamRounds &&
                        stream.lines == stream.frames;
                    if (result.stream) result.helloBytes = runHello("hello", nullptr);
                }
            }
        }
        // A large virtual allocation only. No physical pages from this request are touched.
        const auto large = allocate(largeSize, kHeapRangeHi, block);
        result.large = large >= kHeapRangeHi && large <= kNestingStart - largeSize && large % block == 0;
    }
    // Undo only our verified reservation. Do not call the process-wide vm::reset().
    const int unmap = munmap(reinterpret_cast<void*>(kGuestLo), size);
    if (unmap) result.error = errno;
    mark(kGuestLo, size, false);
    g_guest_hi = kGuestHiDefault;
    result.released = !unmap && is_free(kGuestLo, extent) &&
        testReservation({kGuestLo, size, nullptr, nullptr}) == 0;
    return result;
}
} // namespace orchard
