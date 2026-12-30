// SPDX-License-Identifier: GPL-3.0-or-later
#include "direct.h"
#include "runtime/kernel_calls.h"
#include "guest-abi.h"
#include "surfaces.h"
#include "iosurface.h"
#include "gen/trap_names.inc"
#include "commpage.h"
#include "shm.h"
#include "ipc.h"
#include "loader.h"
#include <atomic>
#include <cerrno>
#include <cstring>
#include <new>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

namespace orchard {
namespace {
using namespace direct;
constexpr unsigned services = brokerCalls + 5; // imports plus the register exercise
constexpr unsigned frameSteps = brokerCalls + 1; // final step publishes pixels
constexpr uint64_t bsdPid = idroid::gen::B_getpid;
constexpr uint64_t bsdParent = idroid::gen::B_getppid;
constexpr uint64_t bsdClock = idroid::gen::B_gettimeofday;
constexpr uint64_t machScale = -static_cast<int64_t>(idroid::gen::M_mach_timebase_info_trap);
constexpr int earlyCode = 42;
constexpr uint64_t parentTag = 0x6f720000;
constexpr uintptr_t tagAddress = output + sizeof(Reply);

struct Operands { char left[5], right[5]; };
struct Example { Operands args; int value; };
// Frame zero uses the original launch stack (42 and 579). Later pairs
// are posted by the parent, with a different phase for the second client.
constexpr Example examples[] = {
    {{"0", "0"}, 0}, {{"0", "1"}, 1}, {{"124", "208"}, 332},
    {{"9999", "9999"}, 19998}, {{"42", "5"}, 47}, {{"6", "3"}, 9},
    {{"2468", "1357"}, 3825}, {{"9998", "2"}, 10000}, {{"40", "2"}, 42},
    {{"390", "189"}, 579}, {{"1234", "4444"}, 5678}, {{"7777", "1111"}, 8888},
    {{"25", "975"}, 1000}, {{"9999", "1"}, 10000}, {{"24", "32"}, 56}
};
static_assert(std::size(examples) + 1 == streamRounds);
const Example& nextExample(unsigned previousRound, unsigned client)
{
    return examples[(previousRound + 7 * client) % std::size(examples)];
}

struct Packet {
    Call call;
    Reply data;
    int value;
    int invalid;
    Operands input{};
    uint64_t tag;
    pid_t sender;
    unsigned sequence;
    uint32_t stackDepth;
    Line line{};
};
// Each endpoint owns the packet until it publishes its next turn. The Unix
// socket carries only a 32-bit notification, never registers or guest bytes.
struct Slot {
    KernelStats kernel;
    std::atomic<uint32_t> turn{0};
    Packet packet{};
    GuestFrame* frame = nullptr;
};
static_assert(sizeof(GuestFrame) == ORCHARD_WIDTH * ORCHARD_HEIGHT * 4);

// The parent never draws the answer. Read seven sample points per digit
// independently and check that no pixels fall outside the two-color palette.
bool validFrame(const Slot& slot, int number)
{
    if (!slot.frame || number < 0 || number > 19998) return false;
    const auto& pixels = slot.frame->pixels;
    unsigned lit = 0;
    for (const auto& row : pixels) {
        for (auto color : row) {
            if (color == ORCHARD_LIGHT) ++lit;
            else if (color != ORCHARD_DARK) return false;
        }
    }
    constexpr uint8_t digits[] = {0x3f,0x06,0x5b,0x4f,0x66,0x6d,0x7d,0x07,0x7f,0x6f};
    constexpr int points[][3] = {{26,10,306},{43,28,261},{43,66,261},{26,85,306},
                                  {8,66,261},{8,28,261},{26,48,272}};
    const int count = number >= 10000 ? 5 : number >= 1000 ? 4 : number >= 100 ? 3 : number >= 10 ? 2 : 1;
    unsigned expected = 0;
    for (int i = 0; i < count; ++i, number /= 10) {
        const int left = ORCHARD_WIDTH / 2 + count * 26 - 52 * (i + 1);
        const auto mask = digits[number % 10];
        for (unsigned k = 0; k < 7; ++k) {
            const bool on = (mask >> k) & 1;
            if ((pixels[points[k][1]][left + points[k][0]] == ORCHARD_LIGHT) != on) return false;
            if (on) expected += points[k][2];
        }
    }
    return expected == lit;
}
static_assert(std::atomic<uint32_t>::is_always_lock_free);
struct Worker {
    int channel = -1;
    pid_t pid = -1;
    Slot* slot = nullptr;
    CpuSurface surface;
    Console console;
};
bool publish(int fd, Slot& slot, uint32_t turn, const Packet& message)
{
    slot.packet = message;
    slot.turn.store(turn, std::memory_order_release);
    ssize_t n;
    do { n = send(fd, &turn, sizeof turn, MSG_NOSIGNAL); } while (n < 0 && errno == EINTR);
    return n == sizeof turn;
}
enum class Event { Ready, Closed, Invalid };
Event receive(int fd, Slot& slot, uint32_t expected, Packet& message)
{
    uint32_t turn = 0;
    ssize_t n;
    do { n = recv(fd, &turn, sizeof turn, MSG_TRUNC); } while (n < 0 && errno == EINTR);
    if (n == 0) return Event::Closed;
    if (n != sizeof turn || turn != expected || slot.turn.load(std::memory_order_acquire) != expected)
        return Event::Invalid;
    message = slot.packet;
    return Event::Ready;
}

// Only the forked copies use these variables. The child uses the loader's
// pure argument formatter. All kernel dispatch and runtime calls stay in the parent.
struct GuestApi {
    uintptr_t slots[importCount];
    uintptr_t hostSp;
    uintptr_t guestSp;
    uintptr_t entrySp;
    uintptr_t lazyOffset[helloImports];
    uintptr_t lazyHits;
    const runtime::KernelExports* functions;
    runtime::KernelState kernel;
};
static_assert(offsetof(GuestApi, lazyOffset) == 80 && offsetof(GuestApi, lazyHits) == 96);
static_assert(offsetof(GuestApi, hostSp) == 56 && offsetof(GuestApi, guestSp) == 64);
GuestApi* currentApi = nullptr;

uintptr_t localSp()
{
    uintptr_t sp;
    asm volatile("mov %0, sp" : "=r"(sp));
    return sp;
}
bool onHost()
{
    if (!currentApi) return false;
    const auto host = localSp(), saved = currentApi->hostSp, guest = currentApi->guestSp;
    return !((host | saved | guest) & 15) && host < saved && saved - host < 65536 &&
        (saved < stackLow || host >= stackTop) && guest >= stackLow && guest < currentApi->entrySp;
}
template<class T> bool guestLocal(T* ptr)
{
    const auto addr = reinterpret_cast<uintptr_t>(ptr);
    return onHost() && addr >= currentApi->guestSp && addr <= currentApi->entrySp - sizeof(T);
}
int channel = -1;
Slot* currentSlot = nullptr;
unsigned sequence = 0;
bool stopAfterTwo = false;
int guestValue = -1, guestInvalid = 0;
void exchangeCall(Call* call, const Line* line)
{
    Packet p{};
    if (line) p.line = *line;
    if (currentApi) {
        if (!onHost()) _exit(18);
        p.stackDepth = static_cast<uint32_t>(currentApi->entrySp - currentApi->guestSp);
    }
    p.call = *call;
    p.value = guestValue;
    p.invalid = guestInvalid;
    memcpy(&p.data, reinterpret_cast<const void*>(output), sizeof p.data);
    p.tag = *reinterpret_cast<volatile uint64_t*>(tagAddress);
    p.sender = getpid();
    p.sequence = ++sequence;
    if (!publish(channel, *currentSlot, 2 * sequence - 1, p) ||
        receive(channel, *currentSlot, 2 * sequence, p) != Event::Ready ||
        p.sequence != sequence || p.sender != getpid())
        _exit(10);
    if (stopAfterTwo && sequence == 2) _exit(earlyCode);
    *call = p.call;
    memcpy(reinterpret_cast<void*>(output), &p.data, sizeof p.data);
}

void request(Call* call) { exchangeCall(call, nullptr); }

// Only the fixed reply area is visible to the broker. An iOS caller's stack
// pointer stays local to the client, even when both clients use the same VA.
int readClock(GuestTime* time, void* zone)
{
    if (!guestLocal(time) || zone) return -1;
    Call call{output, 0, bsdClock, 0};
    request(&call);
    if (call.x0 || (call.flags & (1ull << 29))) return -1;
    memcpy(time, reinterpret_cast<const void*>(output), sizeof *time);
    return 0;
}
int readScale(GuestTimebase* scale)
{
    if (!guestLocal(scale)) return -1;
    Call call{output + offsetof(Reply, ratio), 0, machScale, 0};
    request(&call);
    if (call.x0) return -1;
    memcpy(scale, reinterpret_cast<const void*>(output + offsetof(Reply, ratio)), sizeof *scale);
    return 0;
}
int readIdentity(uint64_t service)
{
    Call call{0, 0, service, 0};
    request(&call);
    if ((call.flags & (1ull << 29)) || call.x0 > INT32_MAX) return -1;
    return static_cast<int>(call.x0);
}
int readPid() { return readIdentity(bsdPid); }
int readParent() { return readIdentity(bsdParent); }
long writeOutput(int fd, const void* buffer, unsigned long size)
{
    const auto addr = reinterpret_cast<uintptr_t>(buffer);
    if (fd != 1 || size < 2 || size > sizeof(Line) || !onHost() ||
        addr < currentApi->guestSp || addr > currentApi->entrySp - size) return -1;
    Line line{};
    memcpy(line.data, buffer, size);
    Call call{1, size, idroid::gen::B_write, 0};
    exchangeCall(&call, &line);
    return (call.flags & (1ull << 29)) || call.x0 != size ? -1 : static_cast<long>(size);
}
int systemPid()
{
    auto& api = *currentApi;
    const int first = api.kernel.pid(*api.functions, readPid);
    if (first <= 0 || api.kernel.pid(*api.functions, readPid) != first || api.kernel.hits != 1) return -1;
    return first;
}
long systemWrite(int fd, const void* data, unsigned long size)
{
    auto& api = *currentApi;
    return api.kernel.write(*api.functions, fd, data, size, writeOutput);
}

GuestFrame* clientFrame() { return onHost() ? currentSlot->frame : nullptr; }
static_assert(sizeof(GuestTime) == 16 && sizeof(GuestTimebase) == 8);
extern "C" int orchard_enter_main(uintptr_t, GuestApi*);
extern "C" int orchard_enter_hello(uintptr_t, GuestApi*);
extern "C" int orchard_enter_dynamic(uintptr_t, GuestApi*);
extern "C" volatile uintptr_t orchard_lazy_table[];
extern "C" void orchard_lazy_pid();
extern "C" void orchard_lazy_write();

int enterMain(const GuestLaunch& launch, unsigned index, const Operands* input = nullptr)
{
    const char* sum[] = {"/orchard/sum", input ? input->left : launch.inputs[index][0],
                         input ? input->right : launch.inputs[index][1]};
    const char* hello[] = {launch.hello ? launch.hello->path(index) : nullptr, "test"};
    const char* env[] = {"LANG=C"};
    const auto path = launch.hello ? launch.hello->apple[index] : "executable_path=/orchard/sum";
    const unsigned argc = launch.hello ? 1 + index : 3;
    const auto sp = idroid::loader::layout_stack_args(stackHigh - 1024, stackHigh,
        idroid::vm::kGuestLo, path, argc, launch.hello ? hello : sum, 1, env, 0, nullptr);
    if (sp % 16 || sp < stackHigh - 1024 || sp > stackHigh - (argc + 7) * sizeof(uintptr_t)) return -2;
    const auto* p = reinterpret_cast<const uintptr_t*>(sp);
    if (p[0] != idroid::vm::kGuestLo || p[1] != argc ||
        p[argc + 2] || p[argc + 4] || p[argc + 6]) return -2;
    GuestApi imports{};
    imports.entrySp = sp;
    if (launch.lazy) {
        if (!launch.functions) return -2;
        imports.functions = launch.functions;
        imports.lazyOffset[0] = launch.offsets[0];
        imports.lazyOffset[1] = launch.offsets[1];
    }
    for (unsigned i = 0; i < (launch.hello ? helloImports : importCount); ++i) {
        switch (launch.imports[i]) {
            case GuestImport::Clock: imports.slots[i] = reinterpret_cast<uintptr_t>(&readClock); break;
            case GuestImport::Scale: imports.slots[i] = reinterpret_cast<uintptr_t>(&readScale); break;
            case GuestImport::Pid: imports.slots[i] = reinterpret_cast<uintptr_t>(launch.lazy ? &systemPid : &readPid); break;
            case GuestImport::Parent: imports.slots[i] = reinterpret_cast<uintptr_t>(&readParent); break;
            case GuestImport::Write: imports.slots[i] = reinterpret_cast<uintptr_t>(launch.lazy ? &systemWrite : &writeOutput); break;
            case GuestImport::Draw: imports.slots[i] = reinterpret_cast<uintptr_t>(&orchard_draw); break;
            case GuestImport::Frame: imports.slots[i] = reinterpret_cast<uintptr_t>(&clientFrame); break;
        }
    }
    const auto before = localSp();
    currentApi = &imports;
    const int result = launch.lazy ? orchard_enter_dynamic(sp, &imports) :
        launch.hello ? orchard_enter_hello(sp, &imports) : orchard_enter_main(sp, &imports);
    currentApi = nullptr;
    if (launch.lazy) {
        const auto& traced = imports.kernel;
        currentSlot->kernel = {traced.steps, traced.traps, traced.hits};
    }
    if (launch.lazy && (imports.kernel.traps != 2 || imports.kernel.hits != 1 || imports.lazyHits != helloImports ||
        orchard_lazy_table[0] != reinterpret_cast<uintptr_t>(&orchard_lazy_pid) ||
        orchard_lazy_table[1] != reinterpret_cast<uintptr_t>(&orchard_lazy_write))) return -2;
    return localSp() == before ? result : -2;
}

[[noreturn]] void runClient(int fd, unsigned index, Slot* slot, const GuestLaunch& launch)
{
    channel = fd;
    currentSlot = slot;
    auto* tag = reinterpret_cast<volatile uint64_t*>(tagAddress);
    if (*tag != parentTag) _exit(11);
    *tag = parentTag + index + 1;
    auto* data = reinterpret_cast<void*>(output);
    memset(data, 0x41 + index, sizeof(Reply));
    if (launch.hello) {
        guestInvalid = -1;
        const int status = enterMain(launch, index);
        close(fd);
        _exit(status == 0 && sequence == helloImports && *tag == parentTag + index + 1 ? 0 : 19);
    }
    guestInvalid = launch.interactive ? -1 : enterMain(launch, 2);
    if (guestInvalid != -1 || sequence) _exit(14);
    Operands input{};
    for (unsigned round = 0; round < launch.rounds; ++round) {
        guestValue = -1;
        guestValue = enterMain(launch, index, round ? &input : nullptr);
        if (guestValue < 0 || sequence != frameSteps * round + brokerCalls) _exit(15);
        if (!launch.interactive) break;
        Packet result{};
        result.sender = getpid();
        result.sequence = ++sequence;
        result.value = guestValue;
        result.tag = *tag;
        if (!publish(channel, *currentSlot, 2 * sequence - 1, result)) _exit(16);
        if (round + 1 == launch.rounds) {
            close(fd);
            _exit(0);
        }
        if (receive(channel, *currentSlot, 2 * sequence, result) != Event::Ready ||
            result.sequence != sequence || result.sender != getpid() || result.tag != *tag ||
            result.input.left[4] || result.input.right[4]) _exit(17);
        input = result.input;
    }
    const auto status = orchard_services(data, request);
    if (status) _exit(20 + status);
    Reply reply{};
    memcpy(&reply, data, sizeof reply);
    if (*tag != parentTag + index + 1 || sequence != services ||
        !reply.first[0] || !reply.second[0] || reply.first[1] >= 1000000 || reply.second[1] >= 1000000 ||
        reply.ratio[0] != idroid::commpage::kTimebaseNumer ||
        reply.ratio[1] != idroid::commpage::kTimebaseDenom) _exit(12);
    for (auto b : reply.guard) if (b != 0x41 + index) _exit(13);
    close(fd);
    _exit(0);
}

int start(Worker* workers, unsigned index, bool earlyExit, const GuestLaunch& launch)
{
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) return errno;
    const timeval timeout{2, 0};
    for (int fd : pair) {
        if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) ||
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout)) {
            const int error = errno;
            close(pair[0]);
            close(pair[1]);
            return error;
        }
    }
    const pid_t pid = fork();
    if (pid == 0) {
        close(pair[0]);
        for (unsigned i = 0; i < index; ++i) close(workers[i].channel);
        stopAfterTwo = earlyExit && index == 0;
        runClient(pair[1], index, workers[index].slot, launch);
    }
    const int error = pid < 0 ? errno : 0;
    close(pair[1]);
    if (error) close(pair[0]);
    else {
        workers[index].channel = pair[0];
        workers[index].pid = pid;
    }
    return error;
}

bool finish(const Worker& worker, int expectedExit)
{
    close(worker.channel);
    int status = 0;
    for (unsigned attempt = 0; ; ++attempt) {
        const auto done = waitpid(worker.pid, &status, WNOHANG);
        if (done == worker.pid) return WIFEXITED(status) && WEXITSTATUS(status) == expectedExit;
        if (done < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (attempt >= 100) break;
        usleep(10000);
    }
    // Only our own, still-unreaped child can reach this deadline.
    kill(worker.pid, SIGKILL);
    while (waitpid(worker.pid, &status, 0) < 0 && errno == EINTR) {}
    return false;
}
}

WorkerResult runWorkers(bool earlyExit, const GuestLaunch& launch, GuestFrame* frame)
{
    WorkerResult result;
    result.error = idroid::shm::try_init();
    if (result.error) return result;
    result.arena = true;
    ReplyPorts ports;
    result.ports = ports.open();
    ProcessSession processes;
    if (!result.ports || !processes.open()) result.error = EPROTO;
    Worker workers[2];
    const bool active = !launch.hello && !result.error && idroid::iosurface::begin_embedded(idroid::ipc::pid_of_task(ports.broker));
    bool created = active;
    for (auto& w : workers) {
        w.slot = new (idroid::shm::alloc(sizeof(Slot))) Slot{};
        if (!active || !w.surface.open()) created = false;
        w.slot->frame = w.surface.frame;
    }
    result.surfaces = created && workers[0].surface.id != workers[1].surface.id &&
        workers[0].slot->frame != workers[1].slot->frame;
    if (!launch.hello && !result.surfaces) result.error = EPROTO;
    auto* tag = reinterpret_cast<volatile uint64_t*>(tagAddress);
    *tag = parentTag;
    auto* data = reinterpret_cast<void*>(output);
    Reply saved{};
    memcpy(&saved, data, sizeof saved);
    for (unsigned i = 0; i < 2 && !result.error; ++i) {
        result.error = start(workers, i, earlyExit, launch);
        if (result.error) break;
        ++result.started;
        if (!processes.bind(i, ports.endpoints[i].task, workers[i].pid)) result.error = EPROTO;
    }
    result.processes = !result.error && result.started == 2;
    // Create private pipes only after both forks, so clients inherit neither end.
    if (!result.error && (!workers[0].console.open() || !workers[1].console.open())) result.error = EIO;
    // Both clients are alive before the parent answers the first request.
    bool sawDisconnect = false;
    const unsigned calls = launch.hello ? helloImports : launch.interactive ? launch.rounds * frameSteps : services;
    for (unsigned n = 1; n <= calls && !result.error; ++n) {
        for (unsigned i = 0; i < 2; ++i) {
            if (i == 0 && sawDisconnect) continue;
            Packet p{};
            auto& worker = workers[i];
            const auto event = receive(worker.channel, *worker.slot, 2 * n - 1, p);
            if (earlyExit && !i && n == 3 && event == Event::Closed) {
                sawDisconnect = processes.remove(i) && ports.retire(i);
                if (!sawDisconnect) { result.error = EPROTO; break; }
                continue;
            }
            if (event != Event::Ready || p.sender != worker.pid || p.sequence != n ||
                p.tag != parentTag + i + 1 || *tag != parentTag) {
                result.error = EPROTO;
                break;
            }
            // hello imports getpid and write, in the same phases used by main.
            const unsigned phase = launch.hello ? (n == 1 ? 3 : 5) :
                launch.interactive ? (n - 1) % frameSteps + 1 : n;
            if (phase == frameSteps) {
                if (!worker.console.matches(p.value)) { result.error = EIO; break; }
                ++result.lines;
            }
            if (launch.interactive && phase == frameSteps) {
                const unsigned round = n / frameSteps - 1;
                result.values[i] = p.value;
                if (launch.rounds > 1) {
                    const int expected = round ? nextExample(round - 1, i).value : (i == 0 ? 42 : 579);
                    if (p.value != expected || worker.surface.seed != round + 1) { result.error = EIO; break; }
                }
                if (n == calls) continue;
                // The child waits at this boundary. Release/acquire publishes
                // the frame before the parent checks it and posts new input.
                if (!worker.surface.complete() || worker.slot->frame != worker.surface.frame ||
                    !validFrame(*worker.slot, p.value) || !worker.surface.beginWrite()) {
                    result.error = EIO;
                    break;
                }
                ++result.frames;
                p.input = nextExample(round, i).args;
                if (!publish(worker.channel, *worker.slot, 2 * n, p)) { result.error = EPIPE; break; }
                continue;
            }
            if (n == frameSteps) result.values[i] = p.value;
            if (p.data.guard[0] != 0x41 + i || p.invalid != -1 ||
                p.value != (launch.interactive ? -1 : result.values[i])) { result.error = EPROTO; break; }
            if (!launch.hello && !launch.interactive && i == 1 && n == 1) result.rejectedInput = true;
            if (phase <= brokerCalls) {
                if (!p.stackDepth || p.stackDepth % 16 || p.stackDepth > stackHigh - stackLow) {
                    result.error = EFAULT;
                    break;
                }
                ++result.stackCalls;
            } else if (p.stackDepth) {
                result.error = EPROTO;
                break;
            }
            if (phase <= 2) {
                if (p.call.x16 != (phase == 1 ? bsdClock : machScale) || p.call.x1 ||
                    p.call.x0 != (phase == 1 ? output : output + offsetof(Reply, ratio))) {
                    result.error = EPROTO;
                    break;
                }
                ++result.imports;
            }
            if (phase == 3 || phase == 4) {
                if (p.call.x16 != (phase == 3 ? bsdPid : bsdParent) || !processes.identity(i, p.call)) {
                    result.error = EPROTO;
                    break;
                }
                ++result.identities;
                ++result.imports;
            } else if (phase == 5) {
                // Compare the unmodified upstream format against both real replies.
                std::string expected;
                if (launch.hello) {
                    expected = "hello from iOS libSystem: pid " + std::to_string(guestPid(i)) +
                        ", argc " + std::to_string(i + 1) + ", argv[0] " + launch.hello->path(i) + "\n";
                }
                if (!worker.console.receive(ports.endpoints[i].task, p.call, p.line, expected,
                                            launch.hello ? &launch.hello->transcript : nullptr)) {
                    result.error = EIO;
                    break;
                }
                if (launch.hello) ++result.lines;
                ++result.imports;
            } else {
                memcpy(data, &p.data, sizeof p.data);
                serve(&p.call);
                memcpy(&p.data, data, sizeof p.data);
            }
            if (!ports.deliver(i, n, p.call, p.data)) { result.error = EPROTO; break; }
            ++result.messages;
            if (!publish(worker.channel, *worker.slot, 2 * n, p)) { result.error = EPIPE; break; }
            ++result.replies;
        }
    }
    bool ok = result.started == 2;
    for (unsigned i = 0; i < result.started; ++i) {
        if (!finish(workers[i], earlyExit && !i ? earlyCode : 0)) ok = false;
    }
    result.reaped = ok;
    if (!launch.hello) {
        result.seeds = result.surfaces;
        for (auto& w : workers) {
            if (!w.surface.complete() || w.surface.seed != launch.rounds + 1 ||
                w.slot->frame != w.surface.frame) result.seeds = false;
        }
        if (!result.seeds && !result.error) result.error = EIO;
        if (ok && !result.error) {
            result.handoff = workers[0].surface.handoff() && workers[1].surface.handoff() &&
                workers[0].surface.port != workers[1].surface.port;
            if (!result.handoff) result.error = EPROTO;
            for (auto& w : workers) w.slot->frame = w.surface.frame;
        }
        if (ok && !result.error) {
            // The acquire of the last packet and waitpid precede all CPU reads.
            for (unsigned i = earlyExit ? 1 : 0; i < 2; ++i) {
                if (validFrame(*workers[i].slot, result.values[i])) ++result.frames;
                else result.error = EIO;
            }
            if (launch.interactive && launch.rounds == 1 && result.frames == 2) {
                const auto& first = *workers[0].slot->frame;
                if (memcmp(&first, workers[1].slot->frame, sizeof first) != 0) result.error = EIO;
                else if (frame) memcpy(frame, &first, sizeof first);
            }
        }
    }
    result.retries = ports.retries;
    bool closed = launch.hello || active;
    if (active) for (auto& w : workers) if (!w.surface.close()) closed = false;
    const bool detached = !active || idroid::iosurface::end_embedded();
    result.surfacesReleased = closed && detached;
    if (!result.surfacesReleased && !result.error) result.error = EBUSY;
    result.unbound = processes.close();
    if (!result.unbound && !result.error) result.error = EBUSY;
    result.rightsReleased = ports.close();
    result.isolated = ok && !result.error && *tag == parentTag && sawDisconnect == earlyExit;
    memcpy(data, &saved, sizeof saved);
    *tag = 0;
    for (auto& w : workers) {
        result.kernel.steps += w.slot->kernel.steps;
        result.kernel.traps += w.slot->kernel.traps;
        result.kernel.hits += w.slot->kernel.hits;
        w.slot->~Slot();
        idroid::shm::free(w.slot);
    }
    auto* check = static_cast<uint8_t*>(idroid::shm::alloc(sizeof(Slot)));
    result.recycled = check == reinterpret_cast<const uint8_t*>(workers[1].slot);
    for (size_t i = 0; i < sizeof(Slot); ++i) if (check[i]) result.recycled = false;
    idroid::shm::free(check);
    const int released = !processes.active && idroid::ipc::detach_single_task() && detached ? idroid::shm::release_arena() : EBUSY;
    result.released = released == 0;
    if (!result.error) result.error = released;
    return result;
}
} // namespace orchard
