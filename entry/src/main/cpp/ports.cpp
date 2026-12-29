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
constexpr int32_t taskPid = 100; // Guest test task, never a host pid.
struct Message {
    uint32_t bits, size, remote, local, voucher, id;
    Call registers;
    Reply result;
};
static_assert(offsetof(Message, registers) == 24 && sizeof(Message) + 8 <= 256);
}

// A single host-side Mach task owns distinct reply ports for the two clients.
bool ReplyPorts::open()
{
    if (ipc::current_task() != -1) return false;
    ipc::init(taskPid);
    task = ipc::current_task();
    uint32_t size = 0;
    if (ipc::pid_of_task(task) != taskPid || !ipc::port_space_basic_info(task, size, initial)) return false;
    for (auto& name : ports) {
        name = ipc::port_allocate(receiveRight);
        uint32_t type = 0;
        if (!name || ipc::port_insert_right(name, name, makeSend) || ipc::port_type(name, &type) ||
            !(type & ipc::TYPE_RECEIVE) || !(type & ipc::TYPE_SEND)) return false;
    }
    uint32_t used = 0;
    return ports[0] != ports[1] && ipc::port_space_basic_info(task, size, used) && used == initial + 2;
}

bool ReplyPorts::deliver(unsigned index, unsigned sequence, Call& call, Reply& reply) const
{
    if (index >= 2) return false;
    const auto name = ports[index];
    const uint32_t id = 0x1000 + index * 256 + sequence;
    const Message msg{copySend, sizeof(Message), name, 0, 0, id, call, reply};
    if (ipc::kernel_send(name, copySend, reinterpret_cast<const uint8_t*>(&msg), sizeof msg)) return false;
    uint32_t size = 0, member = 0;
    if (!ipc::peek(name, &size) || size != sizeof msg || ipc::peek(ports[1 - index], &size)) return false;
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

bool ReplyPorts::close()
{
    bool ok = task >= 0;
    uint32_t size = 0, used = 0;
    for (auto name : ports) {
        if (!name || ipc::port_destroy(task, name, taskPid) ||
            ipc::receive_into(name, 0, inbox, 256, &size) != ipc::MACH_RCV_INVALID_NAME) ok = false;
    }
    return ok && ipc::port_space_basic_info(task, size, used) && used == initial;
}
} // namespace orchard::direct
