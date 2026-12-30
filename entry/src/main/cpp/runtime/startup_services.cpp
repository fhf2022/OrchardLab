// SPDX-License-Identifier: GPL-3.0-or-later
#include "startup_bus.h"
#include "darwin.h"
#include "gen/mig_names.inc"
#include "gen/trap_names.inc"
#include "ipc.h"
#include "proc.h"
#include "trap.h"
#include <sys/mman.h>
#include <sys/random.h>

namespace orchard::runtime {
using namespace idroid::vm;
bool StartupBus::reserveLoader(uint64_t* x)
{
    // Only the local, anonymous, no-access mach_vm_map RPC emitted by
    // handleDyldInCache. No forwarding of arbitrary Mach messages.
    constexpr auto id = idroid::gen::MIG_mach_vm_map;
    const uint32_t reply = x[3] >> 32;
    uint32_t type = 0;
    if (guarded || !retiring || !retired || retired != boot.loader.image.segments.size() ||
        x[1] != 0x200000003ull || x[2] != (100ull << 32 | 0x80001513u) ||
        uint32_t(x[3]) != idroid::ipc::kTaskName || !reply || x[4] != uint64_t(id) << 32 ||
        uint32_t(x[5]) != 1 || (x[5] >> 32) != reply || x[6] < 52 || x[7] ||
        std::find(constructed.begin(), constructed.end(), reply) == constructed.end() ||
        idroid::ipc::port_type(reply, &type) || !(type & idroid::ipc::TYPE_RECEIVE)) return false;
    std::array<uint8_t, 100> message{};
    if (!read(x[0], message.data(), message.size())) return false;
    // Header, one null object port, NDR, then the packed VM arguments.
    const Bytes msg{message.data(), message.size()};
    const auto addr = msg.u64(48), length = msg.u64(56);
    if (msg.u32(28) || addr != loader || !length || length != removed.size() * kPage ||
        msg.u64(64) != kPage - 1 || msg.u32(72) || msg.u64(76) || msg.u32(84) ||
        msg.u32(88) || msg.u32(92) || msg.u32(96) != 1) return false;
    for (auto page = addr; page < addr + length; page += kPage)
        if (!removed.contains(page)) return false;
    // Simple MIG result (header + NDR + kern_return_t + address) and
    // format-zero trailer. The removed pages stay inaccessible.
    const uint32_t response[] = {0x1200, 44, 0, reply, 0, id + 100, 0, 1, 0,
                                 uint32_t(addr), uint32_t(addr >> 32), 0, 8};
    if (!write(x[0], response, sizeof response)) return false;
    guarded = true;
    x[0] = 0;
    return true;
}

int StartupBus::sysctl(const uint64_t* x)
{
    using namespace idroid::darwin;
    // A narrow copy bridge into iDroid's read-only sysctl table. None of
    // the pointers in the CPU registers reach the native kernel module.
    if (x[1] == 0 || x[1] > 12 || !x[3]) return EINVAL_;
    std::vector<int32_t> mib(x[1]);
    if (!read(x[0], mib.data(), mib.size() * sizeof(int32_t))) return EFAULT_;
    const bool byName = mib.size() == 2 && !mib[0] && mib[1] == 3;
    char key[128]{};
    if (byName) {
        if (!x[5] || x[5] >= sizeof key || !read(x[4], key, x[5])) return EINVAL_;
        static constexpr std::string_view names[] = {
            "kern.dyld_system_flags", "kern.dyld_flags", "kern.osvariant_status",
            "security.mac.lockdown_mode_state", "security.mac.lockdown_mode_state_public",
            "hw.pagesize", "hw.cputype", "hw.cpusubtype", "hw.ncpu"
        };
        const std::string_view name(key, x[5]);
        if (std::find(std::begin(names), std::end(names), name) == std::end(names)) {
            ++missingNames;
            return ENOENT_;
        }
    } else {
        if (x[4] || x[5]) return EPERM_;
        if (std::find(permitted.begin(), permitted.end(), mib) == permitted.end()) return ENOENT_;
    }
    uint64_t capacity = 0;
    if (!read(x[3], &capacity, sizeof capacity)) return EFAULT_;
    constexpr uint64_t size = 256;
    struct Transfer {
        int32_t input[12];
        char name[128];
        uint64_t length;
        int32_t result[size / sizeof(int32_t)];
    };
    static_assert(sizeof(Transfer) <= kPage);
    constexpr auto at = 0x108000000ull;
    auto buffer = reinterpret_cast<Transfer*>(at);
    if (!staging.count() && (staging.map(at, kPage, 3) ||
        mprotect(buffer, kPage, PROT_READ | PROT_WRITE))) {
        staging.clear();
        return ENOMEM_;
    }
    memset(buffer, 0, sizeof *buffer);
    std::copy(mib.begin(), mib.end(), buffer->input);
    memcpy(buffer->name, key, sizeof key);
    buffer->length = std::min(capacity, size);
    uint64_t args[]{at, x[1], x[2] ? uintptr_t(buffer->result) : 0, uintptr_t(&buffer->length),
                    byName ? uintptr_t(buffer->name) : 0, x[5]};
    ucontext_t frame{};
    idroid::trap::Ctx ctx{&frame, nullptr};
    auto response = idroid::trap::bsd(ctx, idroid::gen::B_sysctl, args);
    if (response.err) return response.err;
    if (buffer->length > size || (x[2] && buffer->length > capacity)) return ENOMEM_;
    if (x[2] && !write(x[2], buffer->result, buffer->length)) return EFAULT_;
    if (!write(x[3], &buffer->length, sizeof buffer->length)) return EFAULT_;
    if (byName && x[2] && buffer->length && !(buffer->length % 4) && buffer->length <= 48) {
        std::vector<int32_t> oid(buffer->result, buffer->result + buffer->length / 4);
        if (std::find(permitted.begin(), permitted.end(), oid) == permitted.end())
            permitted.push_back(oid);
        ++queriesByName;
    }
    if (!byName) ++queriesById;
    return 0;
}

bool StartupBus::service(uint64_t* x, uint32_t& flags)
{
    last = uint32_t(x[16]);
    if (!enabled) return false;
    auto number = int32_t(x[16]);
    if (number == -int(idroid::gen::M_mach_msg2_trap)) return reserveLoader(x);
    if (number == -int(idroid::gen::M__kernelrpc_mach_vm_protect_trap)) return protect(x);
    if (number == -int(idroid::gen::M__kernelrpc_mach_vm_map_trap)) return allocate(x, true);
    if (number == -int(idroid::gen::M__kernelrpc_mach_vm_allocate_trap)) return allocate(x, false);
    if (number == -int(idroid::gen::M__kernelrpc_mach_vm_deallocate_trap)) return release(x);
    const BsdReply bsd{x, flags};
    if (number == idroid::gen::B_mprotect) {
        if (!sealing && boot.program.image.contains(x[0], 3)) return false;
        uint64_t args[]{idroid::ipc::kTaskName, x[0], x[1], 0, x[2]};
        return protect(args) && bsd(0);
    }
    if (number == idroid::gen::B_sigprocmask) {
        uint32_t set = 0;
        if (x[1] && !read(x[1], &set, sizeof set)) return bsd(idroid::darwin::EFAULT_, true);
        if (x[1] && (x[0] < 1 || x[0] > 3)) return bsd(idroid::darwin::EINVAL_, true);
        if (x[2]) write(x[2], &signalMask, sizeof signalMask);
        if (x[1]) {
            // Single virtual thread. Darwin SIGKILL and SIGSTOP remain unmaskable.
            set &= ~((1u << 8) | (1u << 16));
            signalMask = x[0] == 1 ? signalMask | set : x[0] == 2 ? signalMask & ~set : set;
        }
        return bsd(0);
    }
    if (number == idroid::gen::B_csops && x[1] == 0) {
        // Guest CS_OPS_STATUS query. A signed HAP provides no Apple code
        // signing authority. Do not assert platform or entitlement flags.
        return bsd(idroid::darwin::ENOTSUP_, true);
    }
    if (number == idroid::gen::B_sysctl) {
        auto error = sysctl(x);
        return bsd(error, error != 0);
    }
    if (number == idroid::gen::B___mac_syscall) {
        char policy[8]{};
        if (!read(x[0], policy, sizeof policy)) return bsd(idroid::darwin::EFAULT_, true);
        if (!memcmp(policy, "AMFI", 5) && x[1] == 90) {
            // No Apple policy authority on HarmonyOS. Return ENOTSUP,
            // so dyld retains its deny-all default for optional overrides.
            ++policyQueries;
            return bsd(idroid::darwin::ENOTSUP_, true);
        }
        if (!memcmp(policy, "Sandbox", 8) && x[1] == 2) {
            uint64_t args[5]{};
            if (!read(x[2], args, sizeof args)) return bsd(idroid::darwin::EFAULT_, true);
            // The process is isolated. With a named operation we default
            // to denied. No access to device paths or external services.
            const uint64_t result = 1;
            if (!write(args[0], &result, sizeof result)) return bsd(idroid::darwin::EFAULT_, true);
            ++sandboxChecks;
            return bsd(0);
        }
        return false;
    }
    if (number == idroid::gen::B_proc_info && x[0] == 15) { // PROC_INFO_CALL_SET_DYLD_IMAGES
        const auto pid = idroid::proc::self_pid();
        uint64_t address = 0, size = 0;
        if (x[1] != uint32_t(pid) || !queries || !x[5] || x[5] > kPage ||
            !boot.inCache.contains(x[4], 3) || !cache.memory.view(x[4], x[5], 3) ||
            !idroid::proc::update_dyld_info(x[4], x[5]) ||
            !idroid::proc::dyld_info_of_pid(pid, &address, &size) || address != x[4] || size != x[5]) return false;
        imageInfo = true;
        return bsd(0);
    }
    if (number == idroid::gen::B_shared_region_check_np) {
        if (x[0] == UINT64_MAX) return bsd(0);
        const uint64_t base = kSharedRegionBase;
        if (!write(x[0], &base, sizeof base)) return bsd(idroid::darwin::EFAULT_, true);
        ++queries;
        return bsd(0);
    }
    if (number == idroid::gen::B_getentropy) {
        std::array<uint8_t, 256> bytes;
        if (x[1] > bytes.size()) return bsd(idroid::darwin::EINVAL_, true);
        if (getrandom(bytes.data(), x[1], 0) != static_cast<ssize_t>(x[1]))
            return bsd(idroid::darwin::EIO_, true);
        if (!write(x[0], bytes.data(), x[1])) return bsd(idroid::darwin::EFAULT_, true);
        ++entropyCalls;
        return bsd(0);
    }
    if (last == 0x80000000 && (x[3] == 2 || x[3] == 3)) {
        if (x[3] == 2 && !pointer(x[0])) return false;
        ucontext_t frame{};
        auto& regs = frame.uc_mcontext;
        regs.regs[0] = x[0];
        regs.regs[3] = x[3];
        regs.regs[16] = last;
        regs.regs[18] = tsd;
        idroid::trap::dispatch_frame({&frame, nullptr});
        tsd = x[18] = regs.regs[18];
        x[0] = regs.regs[0];
        return true;
    }
    if (number == -int(idroid::gen::M__kernelrpc_mach_port_construct_trap)) {
        // Copy options via guest memory. Never pass an interpreted address
        // through iDroid's native guest pointer path.
        if (x[0] != idroid::ipc::kTaskName || created == constructed.size()) return false;
        uint32_t flags = 0;
        int32_t limit = 0;
        if (x[1] && !read(x[1], &flags, sizeof flags)) return false;
        // XNU MPO_REPLY_PORT. Only an own receive right is supported.
        if ((flags & ~0x12u) && flags != 0x1000) return false;
        if ((flags & 2) && !read(x[1] + 4, &limit, sizeof limit)) return false;
        int result = 0;
        const auto name = idroid::ipc::port_construct(0, x[2], &result);
        if (result || !name) return false;
        constructed[created++] = name;
        if ((flags & 2) && idroid::ipc::port_set_attributes(name, 1, &limit, 1)) return false;
        if ((flags & 16) && idroid::ipc::port_insert_right(name, name, 20)) return false;
        uint32_t type = 0;
        if (flags == 0x1000 && (idroid::ipc::port_type(name, &type) ||
            !(type & idroid::ipc::TYPE_RECEIVE) || (type & idroid::ipc::TYPE_SEND))) return false;
        if (!write(x[3], &name, sizeof name)) return false;
        x[0] = 0;
        return true;
    }
    if (number == -int(idroid::gen::M__kernelrpc_mach_port_mod_refs_trap)) {
        if (x[0] != idroid::ipc::kTaskName || int32_t(x[3]) != -1) return false;
        if (x[1] == idroid::ipc::kTaskName && !x[2]) {
            x[0] = idroid::ipc::port_mod_refs_task(x[0], x[1], 0, -1);
            return true;
        }
        for (auto& name : replies) {
            if (!name || x[1] != name || x[2] != 1) continue;
            x[0] = idroid::ipc::port_mod_refs_task(x[0], name, 1, -1);
            if (!x[0]) name = 0;
            return true;
        }
        return false;
    }
    if (number == -int(idroid::gen::M_mach_reply_port) && replyCount == replies.size()) return false;
    if (number == idroid::gen::B_getpid || number == idroid::gen::B_thread_selfid || number == idroid::gen::B_crossarch_trap ||
        number == -int(idroid::gen::M_mach_reply_port) ||
        number == -int(idroid::gen::M_task_self_trap) ||
        number == -int(idroid::gen::M_host_self_trap) || number == -3 || number == -4) {
        ucontext_t frame{};
        auto& regs = frame.uc_mcontext;
        regs.regs[16] = uint64_t(int64_t(number));
        regs.pstate = flags;
        idroid::trap::dispatch_frame({&frame, nullptr});
        x[0] = regs.regs[0];
        if (number == -int(idroid::gen::M_mach_reply_port)) {
            const uint32_t reply = x[0];
            uint32_t type = 0;
            if (!reply || idroid::ipc::port_type(reply, &type) || !(type & idroid::ipc::TYPE_RECEIVE))
                return false;
            replies[replyCount++] = reply;
        }
        flags = static_cast<uint32_t>(regs.pstate);
        return true;
    }
    return fileCall(x, flags);
}
}
