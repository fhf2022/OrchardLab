// SPDX-License-Identifier: GPL-3.0-or-later
#include "direct.h"
#include "ipc.h"
#include <cstring>

namespace orchard::direct {
namespace {
namespace ipc = idroid::ipc;
constexpr uint32_t receiveRight = 1;
constexpr uint32_t copySend = 19;
constexpr uint32_t makeSend = 20;
constexpr uint64_t inbox = output + 512;
constexpr int32_t brokerPid = 100; // Synthetic guest ids, never host pids.
constexpr int32_t guestPid(unsigned i) { return brokerPid + 1 + i; }
constexpr uint32_t moveSend = 17;
constexpr uint32_t receiveLargeIdentity = 0x4 | 0x8;
// Only the serialized parent uses the upstream IPC tables. There are no
// timer/watch threads, concurrent IPC callers or pending waits in this probe.
struct TaskScope {
    const int previous = ipc::current_task();
    explicit TaskScope(int task) { ipc::become_task(task); }
    ~TaskScope() { ipc::become_task(previous); }
    TaskScope(const TaskScope&) = delete;
};
struct Message {
    uint32_t bits, size, remote, local, voucher, id;
    Call registers;
    Reply result;
};
static_assert(offsetof(Message, registers) == 24 && sizeof(Message) + 8 <= 256);
}

// Allocate identical name numbers in distinct client namespaces. The broker
// only receives a send right, using the upstream cross-task right transfer.
bool ReplyPorts::open()
{
    if (ipc::current_task() != -1) return false;
    ipc::init(brokerPid);
    broker = ipc::current_task();
    uint32_t size = 0;
    if (ipc::pid_of_task(broker) != brokerPid || !ipc::port_space_basic_info(broker, size, initial)) return false;
    for (unsigned i = 0; i < 2; ++i) {
        auto& e = endpoints[i];
        e.task = ipc::task_create_for_spawn(guestPid(i), broker);
        if (e.task < 0 || ipc::pid_of_task(e.task) != guestPid(i)) return false;
        uint32_t type = 0, disposition = 0;
        {
            TaskScope scope(e.task);
            e.receive = ipc::port_allocate(receiveRight);
            if (!e.receive || ipc::port_type(e.receive, &type) || type != ipc::TYPE_RECEIVE) return false;
        }
        if (ipc::port_extract_right(e.task, guestPid(1 - i), e.receive, makeSend, &e.send, &disposition)
            != 16 /* KERN_INVALID_TASK */) return false;
        if (ipc::port_extract_right(e.task, guestPid(i), e.receive, makeSend, &e.send, &disposition) ||
            !e.send || disposition != moveSend || ipc::port_type(e.send, &type) || type != ipc::TYPE_SEND)
            return false;
    }
    uint32_t used = 0;
    return endpoints[0].task != endpoints[1].task && endpoints[0].send != endpoints[1].send &&
        endpoints[0].receive == endpoints[1].receive &&
        ipc::port_space_basic_info(broker, size, used) && used == initial + 2;
}

bool ReplyPorts::deliver(unsigned index, unsigned sequence, Call& call, Reply& reply)
{
    if (index >= 2 || ipc::current_task() != broker) return false;
    const auto& dest = endpoints[index];
    const auto& other = endpoints[1 - index];
    if (dest.task < 0) return false;
    const auto name = dest.receive;
    const uint32_t id = 0x1000 + index * 256 + sequence;
    const Message msg{copySend, sizeof(Message), dest.send, 0, 0, id, call, reply};
    if (ipc::kernel_send(dest.send, copySend, reinterpret_cast<const uint8_t*>(&msg), sizeof msg)) return false;
    uint32_t size = 0, member = 0;
    if (other.task >= 0) {
        TaskScope scope(other.task);
        if (ipc::receive_into(name, 0, inbox, 256, &size) != ipc::MACH_RCV_TIMED_OUT) return false;
    }
    TaskScope scope(dest.task);
    bool more = false;
    if (ipc::receive_into(name, receiveLargeIdentity, inbox, 16, &size, &member, &more) !=
            ipc::MACH_RCV_TOO_LARGE || !more || size != sizeof msg + ipc::trailer_size(0) || member != name)
        return false;
    uint32_t header[4]{};
    if (!idroid::trap::copy_in(header, inbox, sizeof header) || header[1] != size || header[3] != name ||
        !ipc::peek(name, &size) || size != sizeof msg) return false;
    ++retries;
    if (ipc::receive_into(name, 0, inbox, 256, &size, &member) || size != sizeof msg || member != name) return false;
    Message delivered{};
    if (!idroid::trap::copy_in(&delivered, inbox, sizeof delivered) || delivered.id != id ||
        delivered.local != name || delivered.size != sizeof msg || ipc::peek(name, &size) ||
        memcmp(&delivered.registers, &call, sizeof call) || memcmp(&delivered.result, &reply, sizeof reply))
        return false;
    call = delivered.registers;
    reply = delivered.result;
    return true;
}

bool ReplyPorts::retire(unsigned index)
{
    auto& e = endpoints[index];
    if (e.task < 0 || ipc::current_task() != broker) return false;
    uint32_t size = 0, type = 0;
    bool ok = e.receive && !ipc::port_destroy(e.task, e.receive, guestPid(index));
    {
        TaskScope scope(e.task);
        if (ipc::receive_into(e.receive, 0, inbox, 256, &size) != ipc::MACH_RCV_INVALID_NAME) ok = false;
    }
    if (!e.send || ipc::port_type(e.send, &type) || type != ipc::TYPE_DEAD_NAME ||
        ipc::port_deallocate(e.send)) ok = false;
    ipc::task_destroy(e.task, guestPid(index));
    if (ipc::pid_of_task(e.task) != -1) ok = false;
    e = {};
    return ok;
}

bool ReplyPorts::close()
{
    if (broker < 0) return false;
    bool ok = true;
    for (unsigned i = 0; i < 2; ++i) {
        if (endpoints[i].task >= 0 && !retire(i)) ok = false;
    }
    uint32_t size = 0, used = 0;
    return ok && ipc::port_space_basic_info(broker, size, used) && used == initial;
}
} // namespace orchard::direct
