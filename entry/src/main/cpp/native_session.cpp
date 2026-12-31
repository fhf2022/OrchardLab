// SPDX-License-Identifier: GPL-3.0-or-later
#include "native_session.h"
#include "video_link.h"
#include "phone_status.h"
#include "phone_frames.h"
#include <hilog/log.h>
#include <new>
#include "macos/session.h"
#include "macos/panel.h"
#include <atomic>
#include <fcntl.h>
#include "fixtures/ikernel_root.h"
#include <AbilityKit/native_child_process.h>
#include <window_manager/oh_display_manager.h>
#include <chrono>
#include <csignal>
#include <cstring>
#include <dlfcn.h>
#include <poll.h>
#include <cstdio>
#include <sys/mman.h>
#include <sys/stat.h>
#include <pthread.h>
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
static std::atomic<unsigned> bootEpoch{0};
static std::atomic<uint32_t> phonePrograms{0};
static std::atomic<uint32_t> phoneAppFault{0};

uint32_t appFault()
{
    return active.load() == 1 ? phoneAppFault.load() : 0;
}
static constexpr char files[] = "/data/storage/el2/base/haps/entry/files";
static constexpr char homeMarker[] = "/data/storage/el2/base/haps/entry/files/orchard-runtime/"
    "24B156/system/root/private/var/idroid/home-ready";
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
        if (steps & honguo::phoneShellEntered) {
            // idroid-installd writes this after SpringBoard posts
            // com.apple.springboard.finishedstartup. The preparer removes
            // the previous session's marker before the guest starts.
            if (tail(homeMarker) == "1\n") return "SpringBoard 启动完成";
            return "已启动 SpringBoard";
        }
        if (steps & honguo::phoneShellRestarted) return "SpringBoard 重新启动中";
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

static constexpr char ipaLog[] = "/data/storage/el2/base/haps/entry/files/orchard-ipa.log";

struct ShareRequest {
    static constexpr int capacity = 65536;
    int action;
    const char* argument;
    char* reply;
};

static int prepare(int mode, int input = -1, const ShareRequest* share = nullptr)
{
    const pid_t owner = getpid();
    const char* output = mode == 4 ? ipaLog : mode >= 2 ? "/data/storage/el2/base/haps/entry/files/orchard-services.log" : logPath;
    const int out = share ? open("/dev/null", O_WRONLY | O_CLOEXEC) :
        open(output, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (out < 0) return 120;
    const std::string zone = status::snapshot().zone;
    const auto child = fork();
    if (child == 0) {
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != owner) _exit(121);
        if (dup2(out, STDOUT_FILENO) < 0 || dup2(out, STDERR_FILENO) < 0) _exit(122);
        close(out);
        // Do not load the Go runtime in the multithreaded ArkTS process.
        auto so = dlopen("liborchard_prepare.so", RTLD_NOW | RTLD_LOCAL);
        if (!so) _exit(123);
        if (share) {
            using Transfer = int (*)(int, int, const char*, char*, int);
            const auto transfer = reinterpret_cast<Transfer>(dlsym(so, "RunOrchardShare"));
            if (!transfer) _exit(124);
            _exit(transfer(share->action, input, share->argument, share->reply, ShareRequest::capacity));
        }
        const auto entry = reinterpret_cast<int (*)(int, int, const char*)>(dlsym(so, "RunOrchardPrepare"));
        if (!entry) _exit(124);
        _exit(entry(mode, input, zone.c_str()));
    }
    close(out);
    if (child < 0) return 125;
    for (;;) {
        int status = 0;
        auto pid = waitpid(child, &status, WNOHANG);
        if (pid == child) return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        if (pid == -1 && errno != EINTR) return 126;
        // Finish atomic publication or cleanup even if the guest exits.
        if (!share && mode != 4 && stopped.load()) {
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
            return 127;
        }
        usleep(200000);
    }
}


std::string shareFiles(int action, int fd, const std::string& argument)
{
    static std::atomic_flag transferring = ATOMIC_FLAG_INIT;
    if (active.load() != 1 || stopped.load()) return "offline";
    if (transferring.test_and_set()) return "busy";
    struct Release { std::atomic_flag& flag; ~Release() { flag.clear(); } } release{transferring};
    constexpr int size = ShareRequest::capacity;
    auto* data = static_cast<char*>(mmap(nullptr, size, PROT_READ | PROT_WRITE,
        MAP_SHARED | MAP_ANONYMOUS, -1, 0));
    if (data == MAP_FAILED) return "error";
    const ShareRequest request{action, argument.c_str(), data};
    const int result = prepare(6, fd, &request);
    const auto bytes = strnlen(data, size);
    std::string answer = result || !bytes || bytes >= size ? "error" : std::string(data, bytes);
    munmap(data, size);
    return answer;
}

// A FIFO may lose its reader between open and write. Block SIGPIPE on
// this worker alone and consume only a new signal caused by our write.
static bool sendGuestByte(int dir, const char* name, char byte)
{
    const int fd = openat(dir, name, O_WRONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st{};
    sigset_t block{}, old{}, pending{};
    sigemptyset(&block);
    sigaddset(&block, SIGPIPE);
    bool sent = false;
    if (fstat(fd, &st) == 0 && S_ISFIFO(st.st_mode) && st.st_uid == getuid() &&
        st.st_nlink == 1 && pthread_sigmask(SIG_BLOCK, &block, &old) == 0) {
        const bool existed = sigpending(&pending) != 0 || sigismember(&pending, SIGPIPE);
        ssize_t n;
        do { n = write(fd, &byte, 1); } while (n < 0 && errno == EINTR);
        if (n < 0 && errno == EPIPE && !existed) {
            timespec zero{};
            while (sigtimedwait(&block, nullptr, &zero) < 0 && errno == EINTR) {}
        }
        sent = n == 1;
        pthread_sigmask(SIG_SETMASK, &old, nullptr);
    }
    close(fd);
    return sent;
}

// Same quick-action and three-byte report as iDroid's NetworkCheck.java.
// The guest checks en0, getaddrinfo and HTTPS. Nothing is fetched by ArkTS.
static std::string guestNetwork()
{
    static std::atomic_flag checking = ATOMIC_FLAG_INIT;
    if (checking.test_and_set()) return "busy";
    struct Release { ~Release() { checking.clear(); } } release;
    const auto epoch = bootEpoch.load();
    auto running = [epoch] { return active.load() == 1 && !stopped.load() && epoch == bootEpoch.load(); };
    if (!running()) return "offline";
    constexpr char target[] = "network-check.report";
    const int dir = open("/data/storage/el2/base/haps/entry/files/orchard-runtime/24B156/system",
        O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0) return "volume";
    struct CloseFd { int fd; ~CloseFd() { close(fd); } } closeDir{dir};
    struct stat st{};
    if (!fstatat(dir, target, &st, AT_SYMLINK_NOFOLLOW)) {
        if (!S_ISREG(st.st_mode) || st.st_uid != getuid() || (st.st_mode & 0077) ||
            st.st_nlink != 1 || st.st_size > 3 || unlinkat(dir, target, 0)) return "report";
    }
    const int fd = openat(dir, target, O_RDONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return "report";
    CloseFd closeReport{fd};
    struct RemoveReport {
        int dir, fd;
        const char* name;
        ~RemoveReport() {
            struct stat now{}, mine{};
            if (!fstat(fd, &mine) && !fstatat(dir, name, &now, AT_SYMLINK_NOFOLLOW) &&
                now.st_dev == mine.st_dev && now.st_ino == mine.st_ino) unlinkat(dir, name, 0);
        }
    } remove{dir, fd, target};
    if (!running() || !sendGuestByte(dir, "quick-actions.fifo", 'D')) return "offline";
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(22);
    char codes[3]{};
    size_t size = 0;
    while (std::chrono::steady_clock::now() < until) {
        if (!running()) return "offline";
        const ssize_t n = read(fd, codes + size, sizeof codes - size);
        if (n < 0 && errno != EINTR) return "report";
        if (n > 0) size += size_t(n);
        if (size == 3 || (size == 2 && (codes[1] == '-' || codes[1] == 'T')) ||
            (size == 1 && codes[0] == 'B')) break;
        usleep(150000);
    }
    if (size == 1 && codes[0] == 'B') return "busy";
    for (size_t i = 0; i < size; ++i)
        if (!codes[i] || !strchr(i == 0 ? "+-" : i == 1 ? "+-DT" : "+HTS-", codes[i])) return "report";
    if (!size) return "timeout";
    return "net=" + std::string(codes, size);
}


// The phone only stages a Payload. All changes to application containers and
// the final receipt belong to iDroid's installer inside the running system.
static std::atomic_flag staging = ATOMIC_FLAG_INIT;
static std::atomic_uint submittedIpas{0};
static constexpr char inbox[] = "/data/storage/el2/base/haps/entry/files/orchard-runtime/24B156/"
    "system/root/private/var/mobile/Media/iDroidInbox";
std::string ipaStatus()
{
    if (staging.test()) return "staging";
    const auto log = tail(ipaLog);
    const auto mark = log.rfind("ipa-job ");
    if (mark == std::string::npos) return {};
    auto id = log.substr(mark + 8);
    if (id.size() != 57 || id.back() != '\n') return {};
    id.pop_back();
    if (id.find_first_not_of("0123456789abcdef-") != std::string::npos) return {};
    auto receipt = tail((std::string(inbox) + "/.results/" + id).c_str());
    const auto pos = receipt.find('\n');
    if (pos == std::string::npos) return "queued";
    const auto phase = receipt.substr(0, pos);
    for (const auto* state : {"checking", "moving", "registering", "restoring", "recovery", "waiting",
                              "installed", "invalid", "restored", "failed"}) {
        if (phase == state) return phase;
    }
    return "queued";
}

std::string importIpa(int fd)
{
    if (fd < 0 || active.load() != 1 || stopped.load()) return "offline";
    const auto previous = ipaStatus();
    if (!previous.empty() && previous != "installed" && previous != "invalid" &&
        previous != "restored" && previous != "failed") return "busy";
    if (staging.test_and_set()) return "busy";
    struct Release { ~Release() { staging.clear(); } } release;
    const auto epoch = bootEpoch.load();
    const int result = prepare(4, fd);
    switch (result) {
        case 0: break;
        case 64: return "helpers";
        case 65: return "input";
        case 67: return "space";
        case 68: return "invalid";
        case 69: return "unsafe";
        default: return "error";
    }
    submittedIpas.fetch_add(1, std::memory_order_release);
    // No blocking open if the guest exited during extraction. On its next
    // start the installer scans all queued requests before polling its FIFO.
    if (active.load() == 1 && !stopped.load() && epoch == bootEpoch.load()) {
        const int dir = open("/data/storage/el2/base/haps/entry/files/orchard-runtime/24B156/system",
            O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (dir >= 0) {
            const bool sent = sendGuestByte(dir, "ipa-wake.fifo", '1');
            close(dir);
            if (sent) return "submitted";
        }
    }
    return "queued";
}

// Match Honguo's graphics handshake. Keep the Vulkan loader and the Rust
// runtime in a separate process for the lifetime of the guest. In particular
// the ArkTS process must not become the Vulkan device owner before fork().
bool graphicsAvailable()
{
    using Query = bool (*)();
    static void *lib = dlopen("libhonguo_ikernel.so", RTLD_NOW | RTLD_LOCAL);
    static auto has = lib ? reinterpret_cast<Query>(dlsym(lib, "OrchardHasGraphics")) : nullptr;
    return has && has();
}

class GraphicsHost {
    pid_t child = -1;
    int control = -1;
public:
    GraphicsHost() = default;
    GraphicsHost(const GraphicsHost &) = delete;
    GraphicsHost &operator=(const GraphicsHost &) = delete;
    int fd() const { return control; }
    ~GraphicsHost()
    {
        // Closing the owner fd tells Honguo to drain driver work and exit.
        if (control >= 0) close(control);
        if (child <= 0) return;
        for (int i = 0; i < 400; ++i) {
            int status;
            const auto rc = waitpid(child, &status, WNOHANG);
            if (rc == child || (rc < 0 && errno != EINTR)) return;
            usleep(10000);
        }
        int status;
        if (waitpid(child, &status, WNOHANG) == 0) {
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
        }
    }

    std::string openDevice()
    {
        if (!graphicsAvailable()) return "此构建未包含 GPU 组件";
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) return "GPU 通道不可用";
        control = pair[0];
        char name[] = "honguoSession";
        char dir[] = "/data/storage/el2/base/haps/entry/files";
        NativeChildProcess_Fd link{name, pair[1], nullptr};
        NativeChildProcess_Args args{dir, {&link}};
        NativeChildProcess_Options opts{NCP_ISOLATION_MODE_NORMAL, 0};
        int32_t pid = -1;
        const auto rc = OH_Ability_StartNativeChildProcess("liborchard_graphics.so:RunOrchardGraphics",
            args, opts, &pid);
        if (rc == NCP_ERR_MULTI_PROCESS_DISABLED) {
            const auto owner = getpid();
            child = fork();
            if (!child) {
                close(control);
                if (prctl(PR_SET_PDEATHSIG, SIGKILL) || owner != getppid()) _exit(121);
                auto so = dlopen("liborchard_graphics.so", RTLD_NOW | RTLD_LOCAL);
                auto entry = so ? reinterpret_cast<EntryPoint>(dlsym(so, "RunOrchardGraphics")) : nullptr;
                if (!entry) _exit(122);
                entry(args);
                _exit(123);
            }
            pid = child;
        }
        close(pair[1]);
        if (pid <= 0 || (rc != 0 && child <= 0)) return "GPU 进程未启动 " + std::to_string(rc);
        GraphicsRequest request{};
        request.mode = Mode::IOS;
        snprintf(request.dir, sizeof request.dir, "%s", files);
        if (send(control, &request, sizeof request, MSG_NOSIGNAL) != sizeof request) return "GPU 进程未连接";
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (std::chrono::steady_clock::now() < deadline && !stopped.load()) {
            pollfd response{control, POLLIN, 0};
            int state = poll(&response, 1, 150);
            if (state < 0 && errno == EINTR) continue;
            if (!state) continue;
            Report report{};
            if (state < 0 || !(response.revents & POLLIN) ||
                recv(control, &report, sizeof report, MSG_TRUNC) != sizeof report) {
                int status;
                if (child > 0 && waitpid(child, &status, WNOHANG) == child) {
                    child = -1;
                    return "GPU 进程退出 " + std::to_string(WIFEXITED(status) ?
                        WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1);
                }
                return "GPU 通道提前关闭";
            }
            report.output[sizeof report.output - 1] = 0;
            report.phase[sizeof report.phase - 1] = 0;
            report.diagnostic[sizeof report.diagnostic - 1] = 0;
            const int log = open("/data/storage/el2/base/haps/entry/files/orchard-gpu.log",
                O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
            if (log >= 0) {
                dprintf(log, "pid=%d stage=%d phase=%s error=%d\n%s\n%s\n", report.pid,
                    int(report.stage), report.phase, report.error, report.output, report.diagnostic);
                close(log);
            }
            if (!report.error && report.stage == Stage::Running && !strcmp(report.phase, "gpu-ready")) return {};
            return "GPU 初始化失败 " + std::to_string(report.error) + " · " + report.phase;
        }
        return "GPU 初始化超时";
    }
};

std::string runPhone(int action)
{
    if (action == 5) return guestNetwork();
    const bool graphics = action == 6;
    const bool lean = action == 4 || graphics;
    if (lean) action = 1;
    int expected = 0;
    if (!active.compare_exchange_strong(expected, action)) return "busy";
    bootEpoch.fetch_add(1);
    stopped.store(false);
    phonePrograms.store(0);
    phoneAppFault.store(0);
    struct Reset { ~Reset() { active.store(0); } } reset;
    if (action == 1) {
        if (!access((std::string(files) + "/orchard-runtime/24B156/system/root/.system-volume").c_str(), R_OK)) {
            const int result = prepare(graphics ? 5 : lean ? 3 : 2);
            if (stopped.load()) return "stopped";
            if (result) return "services exit=" + std::to_string(result);
        }
        // The attempt owns graphics, panel, media links and a fresh supervisor.
        // Let them all shut down before starting the one permitted retry.
        for (int attempt = 1; ; ++attempt) {
            if (stopped.load()) return "stopped";
            GraphicsHost host;
            if (graphics) {
                const auto problem = host.openDevice();
                if (stopped.load()) return "stopped";
                if (!problem.empty()) return problem + "，可使用精简启动";
            }
            bool retry = false;
            auto note = nativeTrial(2, nullptr, lean, host.fd(), attempt == 1 && lean ? &retry : nullptr);
            if (stopped.load()) return "stopped";
            if (!retry) return "boot " + note;
            OH_LOG_Print(LOG_APP, LOG_WARN, 0x3100, "OrchardBoot",
                "early launchd assertion 24B156+257104, no frames, retrying once");
            phonePrograms.store(0);
            phoneAppFault.store(0);
        }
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

// The guest launchd in this particular build sometimes exits at a known
// assertion right after the first group of jobs is spawned. A fresh attempt
// can proceed. Match the supervisor's own termination record for this PID,
// not a previous run or an arbitrary abort in an application.
static bool earlyLaunchAssertion(const Report& report)
{
    if (report.pid <= 0 || report.stage != Stage::Failed || report.error != EIO ||
        report.exitCode != 134 || report.signal || honguo::panel::frameCount()) return false;
    const std::string path = std::string(files) + "/orchard-boot.log";
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st{};
    std::string part;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0) {
        part.resize(st.st_size > 65536 ? 65536 : size_t(st.st_size));
        if (pread(fd, part.data(), part.size(), st.st_size - off_t(part.size())) != ssize_t(part.size()))
            part.clear();
    }
    close(fd);
    return knownLaunchAbort(part, report.pid);
}

std::string nativeTrial(int mode, bool* success, bool lean, int graphics, bool* earlyAbort)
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
    // Declared before PanelGuard: the receiver must stop before the shared
    // pixels are released. Each boot has a separate, anonymous mapping.
    struct PhoneFrames {
        frames::Pool* pool = nullptr;
        ~PhoneFrames() {
            if (!pool) return;
            frames::current.store(nullptr, std::memory_order_release);
            munmap(pool, sizeof *pool);
        }
    } display;
    if (local) {
        const auto owner = getpid();
        auto attach = reinterpret_cast<void (*)(frames::Pool*)>(dlsym(handle, "OrchardAttachFrames"));
        if (mode == 2 && lean && attach) {
            void* memory = mmap(nullptr, sizeof(frames::Pool), PROT_READ | PROT_WRITE,
                                MAP_ANONYMOUS | MAP_SHARED, -1, 0);
            if (memory != MAP_FAILED) {
                display.pool = new (memory) frames::Pool;
                display.pool->state.client = uint32_t(owner);
                // The local reader can accept a completed frame between
                // guest beats. Do not raise the compositor's work rate.
                uint32_t hz = 0;
                if (OH_NativeDisplayManager_GetDefaultDisplayRefreshRate(&hz) == DISPLAY_MANAGER_OK)
                    display.pool->state.scanLimit = frames::scanLimit(hz);
                OH_LOG_Print(LOG_APP, LOG_INFO, 0x3100, "OrchardPanel",
                    "displayHz=%{public}u sharedLimit=%{public}u", hz, display.pool->state.scanLimit);
                frames::current.store(display.pool, std::memory_order_release);
            }
        }
        pid = fork();
        if (!pid) {
            close(sockets[0]);
            if (graphics >= 0) close(graphics);
            if (display.pool) attach(display.pool);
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
    request.phoneGraphics = graphics >= 0 ? 1 : 0;
    const std::string phoneHome = std::string(files) + "/orchard-runtime/24B156/system";
    const std::string gaugePath = phoneHome + "/battery.sock";
    const std::string wifiPath = phoneHome + "/wifi.sock";
    status::StatusLink<status::Battery> gauge;
    status::StatusLink<status::Wifi> wifi;
    if (mode == 2 && status::snapshot().gauge.valid() &&
        !access((phoneHome + "/root/.system-volume").c_str(), R_OK)) request.phoneBattery = 1;
    // A full virtual radio starts wifid and the hardware discovery jobs.
    // The lean profile keeps iDroid's ordinary en0 route and resolver.
    if (mode == 2 && !lean && status::snapshot().wifi.valid() &&
        !access((phoneHome + "/root/.system-volume").c_str(), R_OK)) request.phoneWifi = 1;
    orchard::video::Link video;
    if (mode == 2 && lean && request.phoneGraphics &&
        video.start(phoneHome))
        request.phoneVideo = 1;
    Report report{};
    bool done = false, graphicsLost = false;
    using Clock = std::chrono::steady_clock;
    const auto startTime = Clock::now();
    const auto deadline = mode == 2 ? Clock::time_point::max() : Clock::now() + std::chrono::seconds(boot ? 120 : 10);
    if (send(sockets[0], &request, sizeof request, MSG_NOSIGNAL) == sizeof request) {
        // Only the session owner writes the control socket. Inspect the
        // existing receipt on boot and while a job is in progress. A stale
        // queue must not boost services indefinitely.
        unsigned seen = submittedIpas.load(std::memory_order_acquire);
        auto checkAt = Clock::now();
        auto stopAt = checkAt + std::chrono::minutes(5);
        PhoneControl sent{}, control{};
        PhoneStartup startup;
        int32_t shellPid = 0;
        auto nextReading = Clock::now();
        while (!done && !(boot && stopped.load()) && Clock::now() < deadline) {
            if ((request.phoneBattery || request.phoneWifi || (lean && mode == 2)) && Clock::now() >= nextReading) {
                const auto reading = status::snapshot();
                if (request.phoneBattery) gauge.update(gaugePath.c_str(), reading.gauge);
                if (request.phoneWifi) wifi.update(wifiPath.c_str(), reading.wifi);
                if (lean && mode == 2 && honguo::panel::firstScreenFrame()) {
                    control.wifi = phoneSignal(reading.wifi.valid() && reading.wifi.associated,
                                               reading.wifi.rssi, reading.wifiLevel);
                    const auto first = phoneCell(reading.first);
                    const auto second = phoneCell(reading.second);
                    control.primary = first ? first : second;
                    control.secondary = first ? second : 0;
                }
                nextReading = Clock::now() + std::chrono::milliseconds(200);
            }
            if (lean && mode == 2) {
                const auto now = Clock::now();
                const auto submitted = submittedIpas.load(std::memory_order_acquire);
                if (seen != submitted) {
                    seen = submitted;
                    checkAt = now;
                    stopAt = now + std::chrono::minutes(5);
                }
                if (now >= checkAt) {
                    const auto state = ipaStatus();
                    const bool pending = now < stopAt && (state == "staging" || state == "queued" ||
                        state == "checking" || state == "moving" || state == "registering" ||
                        state == "restoring" || state == "waiting");
                    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - startTime);
                    const auto programs = phonePrograms.load();
                    const bool ready = !startup.finished && startup.readyAt < 0 &&
                        (programs & honguo::phoneShellEntered) && tail(homeMarker) == "1\n";
                    const auto stage = startup.sample(elapsed.count(), ready, honguo::panel::firstScreenFrame() != 0, programs);
                    control.work = pending ? PhoneWork::Installing : stage;
                    checkAt = pending || !startup.finished
                        ? now + std::chrono::milliseconds(800) : Clock::time_point::max();
                }
                if (control != sent && send(sockets[0], &control, sizeof control,
                        MSG_DONTWAIT | MSG_NOSIGNAL) == sizeof control) sent = control;
            }
            // The GPU owns the Metal objects of this session. Losing its
            // control peer makes further presentation impossible. Leave the
            // dead session instead of displaying an unresponsive black panel.
            pollfd wait[] = {{sockets[0], POLLIN, 0}, {graphics, 0, 0}};
            const auto ready = poll(wait, 2, 200);
            if (ready < 0 && errno == EINTR) continue;
            if (!ready) continue;
            if (ready > 0 && wait[1].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                graphicsLost = true;
                OH_LOG_Print(LOG_APP, LOG_ERROR, 0x3100, "OrchardBoot",
                    "GPU peer lost, ending guest, frames=%{public}u", honguo::panel::frameCount());
                break;
            }
            if (ready < 0 || !(wait[0].revents & POLLIN) ||
                recv(sockets[0], &report, sizeof report, MSG_TRUNC) != sizeof report) break;
            if (mode == 2) {
                if (shellChanged(shellPid, report.phoneShellPid)) {
                    // Backboardd may keep sending spinner frames through
                    // the original connection after SpringBoard exits.
                    honguo::panel::forgetScreen();
                    checkAt = Clock::now();
                    startup.restart(std::chrono::duration_cast<std::chrono::milliseconds>(
                        checkAt - startTime).count());
                }
                if (report.phoneShellPid) shellPid = report.phoneShellPid;
                phonePrograms.store(report.phonePrograms);
                phoneAppFault.store(report.phoneAppFault);
            }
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
    if (graphicsLost) return "GPU 进程已退出，请重新启动来宾";
    if (earlyAbort && local && done && mode == 2 && lean && !stopped.load() &&
        Clock::now() - startTime < std::chrono::seconds(15) && earlyLaunchAssertion(report))
        *earlyAbort = true;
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
