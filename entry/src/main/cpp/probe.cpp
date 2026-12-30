// SPDX-License-Identifier: GPL-3.0-or-later
#include "darwin.h"
#include "layout.h"
#include "runtime/diagnostics.h"
#include "vm.h"
#include <AbilityKit/native_child_process.h>
#include <asm/hwcap.h>
#include <linux/seccomp.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>
#include <array>
#include <cstring>
#include <mutex>
#include <string>

extern "C" unsigned long orchard_abi(const volatile unsigned long*);

namespace {
std::mutex addressMutex;
struct Report {
    int fd;
    void (*sink)(void*, const char*) = nullptr;
    void* context = nullptr;
    void sendLine(const std::string& line) const {
        if (sink) {
            sink(context, line.c_str());
            return;
        }
        while (send(fd, line.data(), line.size(), MSG_NOSIGNAL) < 0 && errno == EINTR) {}
    }
    void check(const std::string& key, bool ok, int err, const std::string& label) const {
        sendLine(std::string(ok ? "ok|" : "fail|") + key + "|" +
            (ok ? label : err ? "errno=" + std::to_string(err) : "mismatch"));
    }
};

// Validate the exact Darwin layout without copying the additional musl padding.
bool darwinUsage()
{
    rusage sample{};
    sample.ru_maxrss = 7;
    sample.ru_nivcsw = 19;
    std::array<uint64_t, 19> converted{};
    converted[18] = 42;
    idroid::darwin::rusage_from_linux(sample, converted.data());
    return converted[4] == 7168 && converted[17] == 19 && converted[18] == 42;
}

void addressSpace(const Report& r)
{
    using namespace idroid::vm;
    // Serialize all tests using the upstream process-wide bitmap and address ceiling.
    std::lock_guard lock(addressMutex);
    const int error = orchard::testReservation({kGuestLo, kGuestHiDefault - kGuestLo, "address", "4–96 GiB"});
    r.check("address", !error, error, "4–96 GiB");
    const auto layout = orchard::inspectLayout();
    r.check("macho", layout.segments > 0, layout.segments ? 0 : layout.error,
        std::to_string(layout.segments) + " segments · arm64");
    if (layout.segments) {
        r.check("invalid", layout.rejectedInvalid, 0, "2 / 2");
        r.check("samecode", layout.matchedBytes > 0, 0, std::to_string(layout.matchedBytes) + " B · ARM64");
        r.check("mapped", layout.loaded, layout.error, "5 regions · readback + BSS");
        if (layout.rejectedOverlap || !layout.error) r.check("overlap", layout.rejectedOverlap, 0, "EEXIST");
        if (layout.loaded) {
            r.check("kernelargs", layout.stackArgs, layout.error, "argv · envp · apple");
            r.check("stacklimits", layout.stackLimits, layout.error, "3 / 3");
            r.check("bsd", layout.bsdTime, layout.error, "gettimeofday");
            r.check("mach", layout.machTime, layout.error, "mach_timebase_info · 125/3");
            r.check("bounds", layout.bounds, layout.error, "Darwin EFAULT");
            if (layout.bsdTime && layout.machTime && layout.bounds) {
                r.check("direct", layout.bsdFrame, 0, "x16 = 116");
                r.check("indirect", layout.indirectFrame, 0, "x16 = 0 · x0 = 116");
                r.check("machframe", layout.machFrame, 0, "x16 = -89");
                r.check("errorframe", layout.errorFrame, 0, "x0 = EFAULT · PSTATE.C = 1");
                if (layout.matchedBytes) r.check("native", layout.nativeResult, 0, "orchard_main");
                if (layout.nativeResult) {
                    r.check("client", layout.serviceBytes != 0, 0, std::to_string(layout.serviceBytes) + " B · ARM64");
                    if (layout.serviceBytes) {
                        if (layout.serviceStatus)
                            r.sendLine("fail|gateway|step " + std::to_string(layout.serviceStatus));
                        else r.sendLine("ok|gateway|x16 · x0 · x1 · NZCV");
                        r.check("reply", layout.serviceData, 0, "BSD × 2 · Mach × 1");
                        r.check("guard", layout.serviceGuard, 0, "EFAULT · ENOSYS");
                    }
                }
            }
        }
    }
    // Repeat after releasing the simultaneous reservations to detect leaked mappings.
    for (const auto& region : orchard::regions()) {
        const int result = orchard::testReservation(region);
        r.check(region.key, !result, result, region.label);
    }
    const auto sparse = orchard::inspectSparse();
    r.sendLine("info|capacity|" + std::to_string(sparse.availableGiB) + "/92 GiB · max " +
        std::to_string(sparse.longestGiB) + " GiB");
    r.check("exclude", sparse.excluded, sparse.error, "vm::claim_if_free");
    r.check("allocate", sparse.allocated, sparse.error, "2 MiB + 64 KiB");
    r.check("release", sparse.released, sparse.error, "vm::is_free");
    const auto compact = orchard::inspectCompact();
    r.check("compact", compact.reserved, compact.error, "4–72 GiB");
    if (compact.reserved) {
        r.check("replay", compact.layout, compact.error, "Mach-O + BSD + Mach");
        r.check("large", compact.large, 0, "32 GiB");
        r.check("reclaim", compact.released, compact.error, "68 GiB");
        if (compact.layout) {
            const auto& workers = compact.workers;
            r.check("guest", compact.guestBytes != 0, compact.error,
                    "LC_MAIN · " + std::to_string(compact.guestBytes) + " B");
            std::string order;
            for (auto symbol : compact.imports) {
                if (!order.empty()) order += " → ";
                order += symbol == orchard::GuestImport::Clock ? "BSD" :
                    symbol == orchard::GuestImport::Scale ? "Mach" :
                    symbol == orchard::GuestImport::Pid ? "PID" :
                    symbol == orchard::GuestImport::Parent ? "PPID" :
                    symbol == orchard::GuestImport::Write ? "write" :
                    symbol == orchard::GuestImport::Draw ? "Draw" : "Frame";
            }
            r.check("hello", compact.helloBytes != 0, compact.error,
                    "hello.c · " + std::to_string(compact.helloBytes) + " B · PID 101 / 102 · argc 1 / 2");
            r.check("dylib", compact.libraryBytes && workers.frames == 2, compact.error,
                    "OrchardDraw · " + std::to_string(compact.libraryBytes) + " B");
            r.check("binding", compact.guestBytes != 0, compact.error, order);
            r.check("frames", workers.frames == 2, workers.error, "2 × 272 × 96 · BGRA");
            r.check("surfaces", workers.surfaces, workers.error, "2 × IOSurface · 1088 B/row");
            r.check("seeds", workers.seeds, workers.error, "1 → 2 → 2");
            r.check("handoff", workers.handoff, workers.error, "2 × IOSurface Mach port");
            r.check("retired", workers.surfacesReleased, workers.error, "2 × port_deallocate");
            r.check("bindguard", compact.bindChecks && compact.libraryBytes, compact.error, "9 / 9");
            r.check("launch", workers.values[0] == 42 && workers.values[1] == 579, workers.error,
                    std::to_string(workers.values[0]) + " / " + std::to_string(workers.values[1]));
            r.check("badarg", workers.rejectedInput, workers.error, "19x → -1");
            r.check("imports", workers.imports == 10 && workers.values[0] == 42 && workers.values[1] == 579,
                    workers.error, "2 × 5 · BSD + Mach");
            r.check("stdout", workers.lines == 2 && workers.reaped, workers.error, "write · 42 / 579");
            r.check("gueststack", workers.stackCalls == 10 && workers.reaped, workers.error,
                    "10 / 10 · SP · 16 B");
            r.check("processes", workers.processes && workers.identities == 4, workers.error,
                    "PID 101 / 102 · PPID 100");
            r.check("unbound", workers.unbound, workers.error, "3 → 1 · proc::guest_pids");
            r.check("arena", workers.arena, workers.error, "8 GiB · memfd");
            r.check("ports", workers.ports, workers.error, "1 broker + 2 Mach tasks");
            r.check("retry", workers.retries == 20, workers.error, "20 × MACH_RCV_TOO_LARGE");
            r.check("messages", workers.messages == 20, workers.error, "20 / 20 · Mach IPC");
            r.check("rights", workers.rightsReleased, 0, "MACH_RCV_INVALID_NAME");
            r.check("workers", workers.started == 2, workers.error, "2 × fork");
            r.check("ipc", workers.replies == 20, workers.error, "20 / 20 · SOCK_SEQPACKET");
            r.check("private", workers.isolated, workers.error, "2 × COW");
            r.check("reaped", workers.reaped, 0, "2 × waitpid");
            r.check("recycle", workers.recycled, 0, "shm::alloc");
            r.check("unmap", workers.released, workers.error, "shm::release_arena");
            r.check("disconnect", compact.disconnect, 0, "2 + 10 · EOF");
            r.check("stream", compact.stream, 0, "2 × 16 frames · 160 Mach IPC");
        }
    }
    if (compact.released) {
        for (const auto& line : orchard::runtime::inspect()) r.sendLine(line);
        std::string actual;
        const bool inputGuard = !orchard::helloReport("", actual) && !orchard::helloReport("ab/c", actual) &&
            !orchard::helloReport("12345678901234567", actual) && actual.empty();
        orchard::LazyCheck lazy;
        r.check("terminal", inputGuard && orchard::helloReport("AB-1_xy", actual, &lazy) &&
            actual.find("/usr/local/bin/AB-1_xy\n") != std::string::npos && actual.ends_with("/orchard/AB-1_xy\n"),
            0, "2 × argv[0] · 3 invalid");
        if (lazy.present) {
            r.check("dynamicguest", lazy.metadata, 0, "ld64 · __stubs + __stub_helper");
            r.check("dynamiclibs", lazy.providers, 0, "libdyld + libsystem_kernel");
            r.check("dynamicguard", lazy.invalid, 0, "4 / 4");
            r.check("dynamicbind", lazy.isolated, 0, "2 × 2 · COW");
            r.sendLine(std::string(lazy.kernel.traps == 4 ? "ok" : "fail") + "|dynamickernel|" +
                std::to_string(lazy.kernel.steps) + " A64 · " + std::to_string(lazy.kernel.traps) + " SVC");
            r.check("dynamicpid", lazy.kernel.hits == 2, 0, "2 / 2");
        }
        r.check("interactive", orchard::runSum("9999", "9999") == 19998 &&
            orchard::runSum("0", "0000") == 0 && orchard::runSum("11111", "0") == -1 &&
            orchard::runSum("2a", "3") == -1 && orchard::runSum("", "4") == -1, 0, "0 · 19998 · 3 invalid");
    }
}

void sharedPage(const Report& r, size_t page)
{
    auto* word = static_cast<volatile unsigned*>(mmap(nullptr, page, PROT_READ | PROT_WRITE,
        MAP_SHARED | MAP_ANONYMOUS, -1, 0));
    if (word == MAP_FAILED) {
        r.check("fork", false, errno, "");
        return;
    }
    // POSIX fork is a separate capability from AbilityKit. In this multithreaded
    // app the child only touches two words and calls async-signal-safe _exit().
    *word = 0;
    volatile unsigned privateWord = 0x7615;
    const pid_t worker = fork();
    if (worker == 0) {
        privateWord = 0x7341;
        *word = privateWord;
        _exit(0);
    }
    int error = worker < 0 ? errno : 0;
    int status = 0;
    pid_t result = -1;
    if (worker > 0) {
        do { result = waitpid(worker, &status, 0); } while (result < 0 && errno == EINTR);
        if (result < 0) error = errno;
    }
    const bool ok = worker > 0 && result == worker && WIFEXITED(status) && WEXITSTATUS(status) == 0 &&
        *word == 0x7341 && privateWord == 0x7615;
    munmap(const_cast<unsigned*>(word), page);
    r.check("fork", ok, error, "fork + COW + MAP_SHARED");
}

void authenticatedReturn(const Report& r)
{
    // Only call the signed fixture when the CPU advertises address
    // authentication. Leave the system's authentication settings intact.
    const pid_t test = fork();
    if (test == 0) {
        volatile unsigned long pair[] = {17, 25};
        if (orchard_abi(pair) != 43) _exit(1);
        pair[0] = 1000;
        _exit(orchard_abi(pair) == 1026 ? 0 : 2);
    }
    int status = 0;
    int error = test < 0 ? errno : 0;
    pid_t done = -1;
    if (test > 0) {
        do { done = waitpid(test, &status, 0); } while (done < 0 && errno == EINTR);
        if (done < 0) error = errno;
    }
    r.check("authreturn", test > 0 && done == test && WIFEXITED(status) && !WEXITSTATUS(status),
            error, "PACIB · BL · RETAB");
}

void inspect(const Report& r)
{
    const auto page = sysconf(_SC_PAGESIZE);
    r.check("page", page > 0 && (idroid::vm::kPage % page == 0), 0, std::to_string(page) + " B");
    r.check("abi", darwinUsage(), 0, "Darwin rusage · 144 B");
    const auto hw = getauxval(AT_HWCAP);
    r.check("atomics", (hw & HWCAP_ATOMICS) != 0, 0, "ARM64 LSE");
    addressSpace(r);
    uint64_t source = 0x4874, dest = 0;
    iovec local{&dest, sizeof dest}, remote{&source, sizeof source};
    const auto bytes = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
    const int readError = bytes < 0 ? errno : 0;
    r.check("self", bytes == sizeof dest && source == dest, readError, "process_vm_readv");
    if (page > 0) sharedPage(r, page);
    // Availability only. No filtering of the host and no change to PAC settings.
    if (hw & HWCAP_PACA) {
        authenticatedReturn(r);
        const auto mask = prctl(61 /* PR_PAC_GET_ENABLED_KEYS */, 0, 0, 0, 0);
        const int error = errno;
        r.sendLine("info|pac|" + (mask < 0 ? "query errno=" + std::to_string(error) : "mask=" + std::to_string(mask)));
    } else {
        r.sendLine("info|pac|PACA absent");
    }
    unsigned action = SECCOMP_RET_TRAP;
    const auto rc = syscall(SYS_seccomp, SECCOMP_GET_ACTION_AVAIL, 0, &action);
    const int queryError = errno;
    r.sendLine("info|seccomp|" + (rc == 0 ? std::string("TRAP available") : "query errno=" + std::to_string(queryError)));
}
}

extern "C" __attribute__((visibility("default"))) void OrchardProbe(NativeChildProcess_Args args)
{
    if (!args.fdList.head || args.fdList.head->fd < 0) return;
    const Report r{args.fdList.head->fd};
    r.sendLine("ok|child|libikernel.so");
    inspect(r);
    r.sendLine("done");
}

extern "C" __attribute__((visibility("default"))) int OrchardSum(
    const char* left, const char* right, GuestFrame* frame)
{
    std::lock_guard lock(addressMutex);
    return orchard::runSum(left, right, frame);
}

extern "C" __attribute__((visibility("default"))) bool OrchardHello(
    const char* name, char* out, size_t capacity)
{
    std::lock_guard lock(addressMutex);
    std::string report;
    if (!out || !orchard::helloReport(name, report) || report.size() >= capacity) return false;
    memcpy(out, report.c_str(), report.size() + 1);
    return true;
}

// In-process diagnostics only. Never start a guest OS or install signal handlers here.
extern "C" __attribute__((visibility("default"))) void OrchardHostCheck(
    void* context, void (*sink)(void*, const char*))
{
    if (!sink) return;
    const Report r{-1, sink, context};
    r.sendLine("ok|library|libikernel.so");
    inspect(r);
}
