// SPDX-License-Identifier: GPL-3.0-or-later
#include "direct.h"
#include "commpage.h"
#include <cerrno>
#include <cstring>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

namespace orchard {
namespace {
using namespace direct;
constexpr unsigned services = 5;
constexpr int earlyCode = 42;
constexpr uint64_t parentTag = 0x6f720000;
constexpr uintptr_t tagAddress = output + sizeof(Reply);

struct Packet {
    Call call;
    Reply data;
    uint64_t tag;
    pid_t sender;
    unsigned sequence;
};
struct Worker {
    int channel = -1;
    pid_t pid = -1;
};
bool transmit(int fd, const Packet& message)
{
    ssize_t n;
    do { n = send(fd, &message, sizeof message, MSG_NOSIGNAL); } while (n < 0 && errno == EINTR);
    return n == sizeof message;
}
ssize_t receive(int fd, Packet& message)
{
    ssize_t n;
    do { n = recv(fd, &message, sizeof message, MSG_TRUNC); } while (n < 0 && errno == EINTR);
    return n;
}

// These variables are set only in the forked copies. Never enter ArkTS, the
// allocator, logging or the iDroid kernel from a child of the threaded runtime.
int channel = -1;
unsigned sequence = 0;
bool stopAfterTwo = false;
void request(Call* call)
{
    Packet p{};
    p.call = *call;
    memcpy(&p.data, reinterpret_cast<const void*>(output), sizeof p.data);
    p.tag = *reinterpret_cast<volatile uint64_t*>(tagAddress);
    p.sender = getpid();
    p.sequence = ++sequence;
    if (!transmit(channel, p) || receive(channel, p) != sizeof p ||
        p.sequence != sequence || p.sender != getpid())
        _exit(10);
    if (stopAfterTwo && sequence == 2) _exit(earlyCode);
    *call = p.call;
    memcpy(reinterpret_cast<void*>(output), &p.data, sizeof p.data);
}

[[noreturn]] void runClient(int fd, unsigned index)
{
    channel = fd;
    auto* tag = reinterpret_cast<volatile uint64_t*>(tagAddress);
    if (*tag != parentTag) _exit(11);
    *tag = parentTag + index + 1;
    auto* data = reinterpret_cast<void*>(output);
    memset(data, 0x41 + index, sizeof(Reply));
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

int start(Worker* workers, unsigned index, bool earlyExit)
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
        runClient(pair[1], index);
    }
    const int error = pid < 0 ? errno : 0;
    close(pair[1]);
    if (error) close(pair[0]);
    else workers[index] = {pair[0], pid};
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

WorkerResult testWorkers(bool earlyExit)
{
    WorkerResult result;
    Worker workers[2];
    auto* tag = reinterpret_cast<volatile uint64_t*>(tagAddress);
    *tag = parentTag;
    auto* data = reinterpret_cast<void*>(output);
    Reply saved{};
    memcpy(&saved, data, sizeof saved);
    for (unsigned i = 0; i < 2; ++i) {
        result.error = start(workers, i, earlyExit);
        if (result.error) break;
        ++result.started;
    }
    // Both clients are alive before the parent answers the first request.
    bool sawDisconnect = false;
    for (unsigned n = 1; n <= services && !result.error; ++n) {
        for (unsigned i = 0; i < 2; ++i) {
            if (i == 0 && sawDisconnect) continue;
            Packet p{};
            const auto& worker = workers[i];
            const auto bytes = receive(worker.channel, p);
            if (earlyExit && !i && n == 3 && bytes == 0) {
                sawDisconnect = true;
                continue;
            }
            if (bytes != sizeof p || p.sender != worker.pid || p.sequence != n ||
                p.tag != parentTag + i + 1 || *tag != parentTag || p.data.guard[0] != 0x41 + i) {
                result.error = EPROTO;
                break;
            }
            memcpy(data, &p.data, sizeof p.data);
            serve(&p.call);
            memcpy(&p.data, data, sizeof p.data);
            if (!transmit(worker.channel, p)) { result.error = EPIPE; break; }
            ++result.replies;
        }
    }
    bool ok = result.started == 2;
    for (unsigned i = 0; i < result.started; ++i) {
        if (!finish(workers[i], earlyExit && !i ? earlyCode : 0)) ok = false;
    }
    result.reaped = ok;
    result.isolated = ok && !result.error && *tag == parentTag && sawDisconnect == earlyExit;
    memcpy(data, &saved, sizeof saved);
    *tag = 0;
    return result;
}
} // namespace orchard
