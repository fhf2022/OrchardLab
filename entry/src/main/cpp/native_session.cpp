// SPDX-License-Identifier: GPL-3.0-or-later
#include "native_session.h"
#include "macos/session.h"
#include "macos/panel.h"
#include <atomic>
#include <fcntl.h>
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


// Only the asynchronous session owner in the host reads or reaps a child.
// UI cancellation is a flag. It never signals a stale PID or a guest PID.
static std::atomic<bool> stopped{false};
static std::atomic<int> active{0};
static std::atomic<uint32_t> phonePrograms{0};
static constexpr char files[] = "/data/storage/el2/base/haps/entry/files";
static constexpr char logPath[] = "/data/storage/el2/base/haps/entry/files/orchard-installer.log";

void requestStop()
{
    if (active.load()) stopped.store(true);
}

static std::string tail(const char* path)
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return {};
    const auto size = lseek(fd, 0, SEEK_END);
    char buf[4096];
    auto n = size > 0 ? pread(fd, buf, sizeof buf, size > off_t(sizeof buf) ? size - sizeof buf : 0) : 0;
    close(fd);
    return n > 0 ? std::string(buf, n) : std::string{};
}

std::string sessionStatus()
{
    const int action = active.load();
    if (!action) {
        const auto dir = std::string(files) + "/orchard-runtime/24B156/";
        if (!access((dir + "system/root/.system-volume").c_str(), R_OK)) return "installed";
        if (!access((dir + "root/sbin/launchd").c_str(), R_OK)) return "diagnostic";
        return "empty";
    }
    if (action == 4) return "newfs";
    if (action == 1) {
        const auto steps = phonePrograms.load();
        if (steps & 8) {
            // idroid-installd writes this after SpringBoard posts
            // com.apple.springboard.finishedstartup. The preparer removes
            // the previous session's marker before the guest starts.
            static constexpr char ready[] = "/data/storage/el2/base/haps/entry/files/orchard-runtime/"
                "24B156/system/root/private/var/idroid/home-ready";
            if (tail(ready) == "1\n") return "SpringBoard 启动完成";
            return "已启动 SpringBoard";
        }
        if (steps & 16) return "已启动 backboardd";
        if (steps & 4) return "挂载系统卷";
        if (steps & 2) return "检查文件系统";
        if (steps & 1) return "已启动 launchd";
        return "加载内核";
    }
    auto text = tail(logPath);
    auto pos = text.rfind("step ");
    auto next = text.rfind("progress ");
    std::string phase = pos == std::string::npos ? "preparing" :
        text.substr(pos + 5, text.find('\n', pos) - pos - 5);
    if (phase.size() > 48 || phase.find_first_not_of("abcdefghijklmnopqrstuvwxyz-") != std::string::npos)
        phase = "preparing";
    unsigned long long bytes = 0, count = 0;
    if (next != std::string::npos && (pos == std::string::npos || next > pos) &&
        sscanf(text.c_str() + next, "progress %llu %llu", &bytes, &count) == 2)
        return phase + " " + std::to_string(bytes >> 20) + " MiB · " + std::to_string(count);
    return phase;
}

static int prepare(int mode)
{
    const pid_t owner = getpid();
    const char* output = mode >= 2 ? "/data/storage/el2/base/haps/entry/files/orchard-services.log" : logPath;
    const int out = open(output, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (out < 0) return 120;
    const auto child = fork();
    if (child == 0) {
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != owner) _exit(121);
        if (dup2(out, STDOUT_FILENO) < 0 || dup2(out, STDERR_FILENO) < 0) _exit(122);
        close(out);
        // Do not load the Go runtime in the multithreaded ArkTS process.
        auto so = dlopen("liborchard_prepare.so", RTLD_NOW | RTLD_LOCAL);
        if (!so) _exit(123);
        const auto entry = reinterpret_cast<int (*)(int)>(dlsym(so, "RunOrchardPrepare"));
        if (!entry) _exit(124);
        _exit(entry(mode));
    }
    close(out);
    if (child < 0) return 125;
    for (;;) {
        int status = 0;
        auto pid = waitpid(child, &status, WNOHANG);
        if (pid == child) return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        if (pid == -1 && errno != EINTR) return 126;
        if (stopped.load()) {
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
            return 127;
        }
        usleep(200000);
    }
}

std::string runPhone(int action)
{
    const bool lean = action == 4;
    if (lean) action = 1;
    int expected = 0;
    if (!active.compare_exchange_strong(expected, action)) return "busy";
    stopped.store(false);
    phonePrograms.store(0);
    struct Reset { ~Reset() { active.store(0); } } reset;
    if (action == 1) {
        if (!access((std::string(files) + "/orchard-runtime/24B156/system/root/.system-volume").c_str(), R_OK)) {
            const int result = prepare(lean ? 3 : 2);
            if (stopped.load()) return "stopped";
            if (result) return "services exit=" + std::to_string(result);
        }
        auto note = nativeTrial(2, nullptr, lean);
        return stopped.load() ? "stopped" : "boot " + note;
    }
    int result = prepare(action == 3 ? 1 : 0);
    if (result == 42 && !stopped.load()) {
        active.store(4);
        bool ok = false;
        auto note = nativeTrial(3, &ok);
        if (stopped.load()) return "stopped";
        if (!ok) return "format " + note;
        active.store(2);
        result = prepare(0);
    }
    if (stopped.load()) return "stopped";
    if (!result) return action == 3 ? "verified" : "installed";
    return "installer exit=" + std::to_string(result) + " " + sessionStatus();
}

std::string nativeTrial(int mode, bool* success, bool lean)
{
    const bool phone = mode != 0, boot = mode >= 2;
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
    // The panel and speaker own threads, so start them after the fork.
    struct PanelGuard {
        bool active;
        ~PanelGuard() { if (active) honguo::panel::stop(); }
    } panel{mode == 2};
    if (panel.active) {
        const auto dir = std::string(files) + "/orchard-runtime/24B156";
        honguo::panel::start(!access((dir + "/system/root/.system-volume").c_str(), R_OK) ?
            dir + "/system" : dir);
    }
    Request request{mode == 3 ? Mode::Format : boot ? Mode::IOS : Mode::Fixture, 0, 0};
    request.leanServices = lean ? 1 : 0;
    Report report{};
    bool done = false;
    using Clock = std::chrono::steady_clock;
    const auto deadline = mode == 2 ? Clock::time_point::max() : Clock::now() + std::chrono::seconds(boot ? 120 : 10);
    if (send(sockets[0], &request, sizeof request, MSG_NOSIGNAL) == sizeof request) {
        while (!done && !(boot && stopped.load()) && Clock::now() < deadline) {
            pollfd wait{sockets[0], POLLIN, 0};
            const auto ready = poll(&wait, 1, 200);
            if (ready < 0 && errno == EINTR) continue;
            if (!ready) continue;
            if (ready < 0 || !(wait.revents & POLLIN) ||
                recv(sockets[0], &report, sizeof report, MSG_TRUNC) != sizeof report) break;
            if (mode == 2) phonePrograms.store(report.phonePrograms);
            done = report.stage == Stage::Failed || report.stage == Stage::Exited;
        }
    }
    close(sockets[0]);
    int status = 0;
    if (local) {
        pid_t reaped = -1;
        for (int attempt = 0; attempt <= 300; ++attempt) {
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
    if (success) *success = done && report.stage == Stage::Exited && !report.error && !report.signal && !report.exitCode;
    report.phase[sizeof report.phase - 1] = 0;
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
