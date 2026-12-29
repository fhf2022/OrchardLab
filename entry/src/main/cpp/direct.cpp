// SPDX-License-Identifier: GPL-3.0-or-later
#include "layout.h"
#include "commpage.h"
#include "darwin.h"
#include "gen/trap_names.inc"
#include "trap.h"
#include "vm.h"
#include <sys/time.h>
#include <cstring>

namespace orchard {
namespace {
using namespace idroid;

// This is a private ABI between two signed functions in the diagnostic HAP.
struct Call {
    uint64_t x0, x1, x16, flags;
};
struct Reply {
    uint64_t first[2], second[2];
    uint32_t ratio[2];
    uint8_t guard[24];
};
static_assert(sizeof(Call) == 32 && sizeof(Reply) == 64);
constexpr uintptr_t output = stackTop - vm::kPage + 256;
constexpr uint64_t carry = 1ull << 29;
constexpr uint64_t timebase = -static_cast<int64_t>(gen::M_mach_timebase_info_trap);
extern "C" unsigned orchard_services(void*, void (*)(Call*));
extern "C" const uint8_t __start_orchard_services_text[], __stop_orchard_services_text[];

// Only the two time services are supported. No general system call forwarding.
void serve(Call* call)
{
    const bool direct = call->x16 == gen::B_gettimeofday;
    const bool indirect = call->x16 == 0 && call->x0 == gen::B_gettimeofday;
    const bool mach = call->x16 == timebase;
    const auto address = indirect ? call->x1 : call->x0;
    const size_t bytes = mach ? 8 : 16;
    if (!direct && !indirect && !mach) {
        call->x0 = darwin::ENOSYS_;
        call->flags |= carry;
        return;
    }
    if (address < output || address > output + sizeof(Reply) - bytes || address % 8) {
        call->x0 = darwin::EFAULT_;
        call->flags |= carry;
        return;
    }
    ucontext_t frame{};
    auto& cpu = frame.uc_mcontext;
    cpu.regs[0] = call->x0;
    cpu.regs[1] = call->x1;
    cpu.regs[16] = call->x16;
    cpu.pstate = call->flags;
    trap::dispatch_frame({&frame, nullptr});
    call->x0 = cpu.regs[0];
    call->x1 = cpu.regs[1];
    call->flags = cpu.pstate;
}
}

void testDirect(LayoutResult& result, std::span<const uint8_t> code)
{
    if (!matchesNative(code, __start_orchard_services_text, __stop_orchard_services_text,
                       reinterpret_cast<uintptr_t>(&orchard_services))) return;
    result.serviceBytes = code.size();
    auto* data = reinterpret_cast<void*>(output);
    memset(data, 0xa5, sizeof(Reply));
    timeval start{}, stop{};
    gettimeofday(&start, nullptr);
    result.serviceStatus = orchard_services(data, serve);
    gettimeofday(&stop, nullptr);
    Reply reply{};
    if (result.serviceStatus || !trap::copy_in(&reply, output, sizeof reply)) return;
    auto valid = [&](const uint64_t* t) {
        return t[0] >= static_cast<uint64_t>(start.tv_sec) && t[0] <= static_cast<uint64_t>(stop.tv_sec) &&
            t[1] < 1000000;
    };
    result.serviceData = valid(reply.first) && valid(reply.second) &&
        reply.ratio[0] == commpage::kTimebaseNumer && reply.ratio[1] == commpage::kTimebaseDenom;
    for (auto b : reply.guard) if (b != 0xa5) return;
    result.serviceGuard = true;
}
} // namespace orchard
