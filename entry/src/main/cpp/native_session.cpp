// SPDX-License-Identifier: GPL-3.0-or-later
#include "macos/session.h"
#include "fixtures/ikernel_root.h"
#include <AbilityKit/native_child_process.h>
#include <chrono>
#include <csignal>
#include <cstring>
#include <dlfcn.h>
#include <poll.h>
#include <cstdio>
#include <sys/mman.h>
#include <string>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace orchard {
using namespace honguo;
using EntryPoint = void (*)(NativeChildProcess_Args);

std::string nativeLayout()
{
    // Non-destructive reservation checks in the same HAP address space.
    // The supervisor inherits these mappings when launched with fork().
    std::string result;
    const uint64_t gb = 1ull << 30;
    const uint64_t bounds[]{4*gb, 5*gb, 6*gb, 13*gb, 16*gb, 24*gb, 32*gb, 48*gb,
        63*gb, 64*gb, 68*gb, 72*gb, 80*gb, 96*gb};
    for (size_t i = 1; i < std::size(bounds); ++i) {
        const auto length = bounds[i] - bounds[i-1];
        auto start = reinterpret_cast<void*>(bounds[i-1]);
        auto p = mmap(start, length, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS |
            MAP_FIXED_NOREPLACE | MAP_NORESERVE, -1, 0);
        if (p != start) result += " " + std::to_string(bounds[i-1]/gb) + "-" +
            std::to_string(bounds[i]/gb) + "=" + std::to_string(p == MAP_FAILED ? errno : -1);
        if (p != MAP_FAILED) munmap(p, length);
    }
    if (auto* maps = fopen("/proc/self/maps", "re")) {
        char line[512]{};
        unsigned segments = 0;
        while (fgets(line, sizeof line, maps)) {
            unsigned long long lo = 0, hi = 0;
            char mode[6]{};
            if (sscanf(line, "%llx-%llx %4s", &lo, &hi, mode) != 3 || hi <= bounds[0] || lo >= bounds[13]) continue;
            if (++segments <= 7) result += " " + std::to_string(lo >> 20) + "-" + std::to_string(hi >> 20) + "M/" + mode;
        }
        fclose(maps);
        result += " mapped=" + std::to_string(segments);
    }
    return result;
}

std::string nativeTrial(int mode)
{
    const bool phone = mode != 0, boot = mode == 2;
    static auto handle = dlopen("libhonguo_ikernel.so", RTLD_NOW | RTLD_LOCAL);
    const auto entry = handle ? reinterpret_cast<EntryPoint>(dlsym(handle, phone ? "RunOrchardPhone" : "RunHonguoSession")) : nullptr;
    if (!entry) return "library";
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sockets)) return "socket";
    char name[] = "honguoSession";
    char dir[] = "/data/storage/el2/base/haps/entry/files";
    NativeChildProcess_Fd fd{name, sockets[1], nullptr};
    NativeChildProcess_Args args{dir, {&fd}};
    NativeChildProcess_Options options{NCP_ISOLATION_MODE_NORMAL, 0};
    int32_t pid = -1;
    const auto result = OH_Ability_StartNativeChildProcess(phone ? "libhonguo_ikernel.so:RunOrchardPhone" : kChild, args, options, &pid);
    const bool local = result == NCP_ERR_MULTI_PROCESS_DISABLED;
    if (local) {
        const auto owner = getpid();
        pid = fork();
        if (!pid) {
            close(sockets[0]);
            prctl(PR_SET_PDEATHSIG, SIGKILL);
            if (owner != getppid()) _exit(125);
            entry(args);
            _exit(0);
        }
    }
    close(sockets[1]);
    const auto prefix = "NCP=" + std::to_string(result) + (local ? " fork " : " ");
    if (pid <= 0 || (!local && result)) {
        close(sockets[0]);
        return prefix + "startup";
    }
    Request request{boot ? Mode::IOS : Mode::Fixture, 0, 0};
    Report report{};
    bool done = false;
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + std::chrono::seconds(boot ? 28 : 10);
    if (send(sockets[0], &request, sizeof request, MSG_NOSIGNAL) == sizeof request) {
        while (!done && Clock::now() < deadline) {
            pollfd wait{sockets[0], POLLIN, 0};
            const auto ready = poll(&wait, 1, 200);
            if (ready < 0 && errno == EINTR) continue;
            if (!ready) continue;
            if (ready < 0 || !(wait.revents & POLLIN) ||
                recv(sockets[0], &report, sizeof report, MSG_TRUNC) != sizeof report) break;
            done = report.stage == Stage::Failed || report.stage == Stage::Exited;
        }
    }
    close(sockets[0]);
    int status = 0;
    if (local) {
        pid_t reaped = -1;
        for (int attempt = 0; attempt <= 100; ++attempt) {
            reaped = waitpid(pid, &status, WNOHANG);
            if (reaped == pid || (reaped < 0 && errno != EINTR)) break;
            usleep(10000);
        }
        if (!reaped) {
            kill(pid, SIGKILL);
            do { reaped = waitpid(pid, &status, 0); } while (reaped < 0 && errno == EINTR);
        }
        if (reaped != pid || !WIFEXITED(status) || WEXITSTATUS(status))
            return prefix + "supervisor status=" + std::to_string(status);
    } else if (!done) OH_Ability_KillChildProcess(pid);
    if (!boot && done && report.stage == Stage::Exited && !report.error && !report.signal &&
        report.exitCode == HONGUO_GUEST_EXIT && !strcmp(report.output, HONGUO_GUEST_ARGUMENT))
        return prefix + "Honguo ikernel exit=42";
    report.diagnostic[sizeof report.diagnostic - 1] = 0;
    std::string note = "phase=" + std::string(report.phase) + " rssKiB=" + std::to_string(report.peakRssKiB);
    for (const auto* cause : {"cannot reserve the guest range", "Permission denied", "seccomp", "fileports",
                              "cannot map", "failed to map", "denied", "Operation not permitted", "loading"}) {
        if (strstr(report.diagnostic, cause)) { note = cause; break; }
    }
    return prefix + "stage=" + std::to_string(int(report.stage)) + " error=" + std::to_string(report.error) +
        " signal=" + std::to_string(report.signal) + " exit=" + std::to_string(report.exitCode) + " " + note;
}
}
