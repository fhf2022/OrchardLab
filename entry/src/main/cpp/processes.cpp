// SPDX-License-Identifier: GPL-3.0-or-later
#include "direct.h"
#include "gen/trap_names.inc"
#include "ipc.h"
#include "proc.h"
#include "trap.h"
#include <unistd.h>

namespace orchard::direct {
namespace {
namespace proc = idroid::proc;
namespace ipc = idroid::ipc;
namespace gen = idroid::gen;

// Only these two zero-argument BSD services are accepted here.
bool query(Call& call, int32_t expected)
{
    if ((call.x16 != gen::B_getpid && call.x16 != gen::B_getppid) ||
        call.x0 || call.x1 || call.flags) return false;
    ucontext_t frame{};
    auto& cpu = frame.uc_mcontext;
    cpu.regs[16] = call.x16;
    idroid::trap::dispatch_frame({&frame, nullptr});
    call.x0 = cpu.regs[0];
    call.x1 = cpu.regs[1];
    call.flags = cpu.pstate;
    return !(call.flags & (1ull << 29)) && call.x0 == static_cast<uint64_t>(expected);
}

bool brokerReady()
{
    Call pid{0, 0, gen::B_getpid, 0}, parent{0, 0, gen::B_getppid, 0};
    return ipc::current_task() == 0 && proc::host_pid_of(brokerPid) == getpid() &&
        proc::guest_pid_of(getpid()) == brokerPid && query(pid, brokerPid) && query(parent, 0);
}
}

bool ProcessSession::open()
{
    active = proc::begin_embedded();
    return active && brokerReady();
}

bool ProcessSession::bind(unsigned i, int task, int32_t host)
{
    if (!active || i >= 2 || clients[i].task >= 0 || ipc::pid_of_task(task) != guestPid(i) ||
        !proc::bind_embedded(task, host)) return false;
    clients[i] = {task, host};
    int32_t pids[proc::kMaxProcs];
    return proc::guest_pids(pids) == static_cast<int>(i + 2) &&
        proc::host_pid_of(guestPid(i)) == host && proc::guest_pid_of(host) == guestPid(i) &&
        !proc::bind_embedded(task, host) && !proc::unbind_embedded(task, getpid());
}

bool ProcessSession::identity(unsigned i, Call& call)
{
    if (!active || i >= 2 || !proc::select_embedded(clients[i].task)) return false;
    const bool valid = proc::self_pid() == guestPid(i) && ipc::current_task() == clients[i].task &&
        query(call, call.x16 == gen::B_getpid ? guestPid(i) : brokerPid);
    return proc::select_embedded(0) && valid && proc::self_pid() == brokerPid;
}

bool ProcessSession::remove(unsigned i)
{
    if (!active || i >= 2) return false;
    const auto binding = clients[i];
    if (!proc::unbind_embedded(binding.task, binding.host)) return false;
    clients[i] = {};
    return proc::host_pid_of(guestPid(i)) == -1 && proc::guest_pid_of(binding.host) == -1 &&
        !proc::select_embedded(binding.task);
}

bool ProcessSession::close()
{
    if (!active) return true;
    bool clean = true;
    for (unsigned i = 0; i < 2; ++i) {
        if (clients[i].task >= 0 && !remove(i)) clean = false;
    }
    int32_t pids[proc::kMaxProcs];
    clean = clean && proc::guest_pids(pids) == 1 && pids[0] == brokerPid && brokerReady();
    active = !proc::end_embedded();
    return !active && clean;
}
} // namespace orchard::direct
