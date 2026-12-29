// SPDX-License-Identifier: GPL-3.0-or-later
#include "direct.h"
#include "guest-abi.h"
#include "surfaces.h"
#include "iosurface.h"
#include "gen/trap_names.inc"
#include "commpage.h"
#include "shm.h"
#include "ipc.h"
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
constexpr unsigned services = 7;
constexpr uint64_t bsdClock = idroid::gen::B_gettimeofday;
constexpr uint64_t machScale = -static_cast<int64_t>(idroid::gen::M_mach_timebase_info_trap);
constexpr int earlyCode = 42;
constexpr uint64_t parentTag = 0x6f720000;
constexpr uintptr_t tagAddress = output + sizeof(Reply);

struct Packet {
    Call call;
    Reply data;
    int value;
    int invalid;
    uint64_t tag;
    pid_t sender;
    unsigned sequence;
};
// Each endpoint owns the packet until it publishes its next turn. The Unix
// socket carries only a 32-bit notification, never registers or guest bytes.
struct Slot {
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

// These variables are set only in the forked copies. Never enter ArkTS, the
// allocator, logging or the iDroid kernel from a child of the threaded runtime.
int channel = -1;
Slot* currentSlot = nullptr;
unsigned sequence = 0;
bool stopAfterTwo = false;
int guestValue = -1, guestInvalid = 0;
void request(Call* call)
{
    Packet p{};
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

// Only the fixed reply area is visible to the broker. An iOS caller's stack
// pointer stays local to the client, even when both clients use the same VA.
int readClock(GuestTime* time, void* zone)
{
    if (!time || zone) return -1;
    Call call{output, 0, bsdClock, 0};
    request(&call);
    if (call.x0 || (call.flags & (1ull << 29))) return -1;
    memcpy(time, reinterpret_cast<const void*>(output), sizeof *time);
    return 0;
}
int readScale(GuestTimebase* scale)
{
    if (!scale) return -1;
    Call call{output + offsetof(Reply, ratio), 0, machScale, 0};
    request(&call);
    if (call.x0) return -1;
    memcpy(scale, reinterpret_cast<const void*>(output + offsetof(Reply, ratio)), sizeof *scale);
    return 0;
}
GuestFrame* clientFrame() { return currentSlot->frame; }
struct GuestApi { uintptr_t slots[importCount]; };
static_assert(sizeof(GuestTime) == 16 && sizeof(GuestTimebase) == 8 && sizeof(GuestApi) == 24);
extern "C" int orchard_enter_main(int, const char* const*, const char* const*, const char* const*, const GuestApi*);

int enterMain(const GuestLaunch& launch, unsigned index)
{
    const auto sp = launch.stacks[index];
    const auto* p = reinterpret_cast<const uintptr_t*>(sp);
    if (p[0] != idroid::vm::kGuestLo || p[1] != 3 || p[5] || p[7] || p[9]) return -2;
    const auto* argv = reinterpret_cast<const char* const*>(p + 2);
    GuestApi imports{};
    for (unsigned i = 0; i < importCount; ++i) {
        switch (launch.imports[i]) {
            case GuestImport::Clock: imports.slots[i] = reinterpret_cast<uintptr_t>(&readClock); break;
            case GuestImport::Scale: imports.slots[i] = reinterpret_cast<uintptr_t>(&readScale); break;
            case GuestImport::Frame: imports.slots[i] = reinterpret_cast<uintptr_t>(&clientFrame); break;
        }
    }
    return orchard_enter_main(static_cast<int>(p[1]), argv, argv + 4, argv + 6, &imports);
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
    guestInvalid = launch.interactive ? -1 : enterMain(launch, 2);
    if (guestInvalid != -1 || sequence) _exit(14);
    guestValue = enterMain(launch, index);
    if (guestValue < 0 || sequence != 2) _exit(15);
    if (launch.interactive) {
        Packet result{};
        result.sender = getpid();
        result.sequence = sequence + 1;
        result.value = guestValue;
        result.tag = *tag;
        if (!publish(channel, *currentSlot, 2 * sequence + 1, result)) _exit(16);
        close(fd);
        _exit(0);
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
    if (!result.ports) result.error = EPROTO;
    Worker workers[2];
    const bool active = result.ports && idroid::iosurface::begin_embedded(idroid::ipc::pid_of_task(ports.broker));
    bool created = active;
    for (auto& w : workers) {
        w.slot = new (idroid::shm::alloc(sizeof(Slot))) Slot{};
        if (!active || !w.surface.open()) created = false;
        w.slot->frame = w.surface.frame;
    }
    result.surfaces = created && workers[0].surface.id != workers[1].surface.id &&
        workers[0].slot->frame != workers[1].slot->frame;
    if (!result.surfaces) result.error = EPROTO;
    auto* tag = reinterpret_cast<volatile uint64_t*>(tagAddress);
    *tag = parentTag;
    auto* data = reinterpret_cast<void*>(output);
    Reply saved{};
    memcpy(&saved, data, sizeof saved);
    for (unsigned i = 0; i < 2 && !result.error; ++i) {
        result.error = start(workers, i, earlyExit, launch);
        if (result.error) break;
        ++result.started;
    }
    // Both clients are alive before the parent answers the first request.
    bool sawDisconnect = false;
    const unsigned calls = launch.interactive ? 2 : services;
    for (unsigned n = 1; n <= calls && !result.error; ++n) {
        for (unsigned i = 0; i < 2; ++i) {
            if (i == 0 && sawDisconnect) continue;
            Packet p{};
            const auto& worker = workers[i];
            const auto event = receive(worker.channel, *worker.slot, 2 * n - 1, p);
            if (earlyExit && !i && n == 3 && event == Event::Closed) {
                sawDisconnect = ports.retire(i);
                if (!sawDisconnect) { result.error = EPROTO; break; }
                continue;
            }
            if (event != Event::Ready || p.sender != worker.pid || p.sequence != n ||
                p.tag != parentTag + i + 1 || *tag != parentTag || p.data.guard[0] != 0x41 + i) {
                result.error = EPROTO;
                break;
            }
            if (n == 3) result.values[i] = p.value;
            if (p.value != result.values[i] || p.invalid != -1) { result.error = EPROTO; break; }
            if (i == 1 && n == 1) result.rejectedInput = true;
            if (n <= 2) {
                if (p.call.x16 != (n == 1 ? bsdClock : machScale) || p.call.x1 ||
                    p.call.x0 != (n == 1 ? output : output + offsetof(Reply, ratio))) {
                    result.error = EPROTO;
                    break;
                }
                ++result.imports;
            }
            memcpy(data, &p.data, sizeof p.data);
            serve(&p.call);
            memcpy(&p.data, data, sizeof p.data);
            if (!ports.deliver(i, n, p.call, p.data)) { result.error = EPROTO; break; }
            ++result.messages;
            if (!publish(worker.channel, *worker.slot, 2 * n, p)) { result.error = EPIPE; break; }
            ++result.replies;
        }
    }
    if (launch.interactive && !result.error) {
        for (unsigned i = 0; i < 2; ++i) {
            Packet p{};
            const auto& w = workers[i];
            if (receive(w.channel, *w.slot, 2 * calls + 1, p) != Event::Ready || p.sender != w.pid ||
                p.sequence != calls + 1 || p.tag != parentTag + i + 1) {
                result.error = EPROTO;
                break;
            }
            result.values[i] = p.value;
        }
    }
    bool ok = result.started == 2;
    for (unsigned i = 0; i < result.started; ++i) {
        if (!finish(workers[i], earlyExit && !i ? earlyCode : 0)) ok = false;
    }
    result.reaped = ok;
    result.seeds = result.surfaces;
    for (auto& w : workers) {
        if (!w.surface.complete() || w.slot->frame != w.surface.frame) result.seeds = false;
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
        if (launch.interactive && result.frames == 2) {
            const auto& first = *workers[0].slot->frame;
            if (memcmp(&first, workers[1].slot->frame, sizeof first) != 0) result.error = EIO;
            else if (frame) memcpy(frame, &first, sizeof first);
        }
    }
    result.retries = ports.retries;
    bool closed = active;
    for (auto& w : workers) if (!w.surface.close()) closed = false;
    const bool detached = !active || idroid::iosurface::end_embedded();
    result.surfacesReleased = closed && detached;
    if (!result.surfacesReleased && !result.error) result.error = EBUSY;
    result.rightsReleased = ports.close();
    result.isolated = ok && !result.error && *tag == parentTag && sawDisconnect == earlyExit;
    memcpy(data, &saved, sizeof saved);
    *tag = 0;
    for (auto& w : workers) {
        w.slot->~Slot();
        idroid::shm::free(w.slot);
    }
    auto* check = static_cast<uint8_t*>(idroid::shm::alloc(sizeof(Slot)));
    result.recycled = check == reinterpret_cast<const uint8_t*>(workers[1].slot);
    for (size_t i = 0; i < sizeof(Slot); ++i) if (check[i]) result.recycled = false;
    idroid::shm::free(check);
    const int released = idroid::ipc::detach_single_task() && detached ? idroid::shm::release_arena() : EBUSY;
    result.released = released == 0;
    if (!result.error) result.error = released;
    return result;
}
} // namespace orchard
