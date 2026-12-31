// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace honguo {
// Owner to supervisor. A boot stage is not an installation request.
enum class PhoneWork : uint8_t { Idle = 1, Installing, Starting, OpeningHome };

constexpr bool validPhoneWork(PhoneWork work)
{
    return work == PhoneWork::Idle || work == PhoneWork::Installing ||
           work == PhoneWork::Starting || work == PhoneWork::OpeningHome;
}

// idroid-installd replaces its ready marker atomically on each notification.
// SpringBoard can be relaunched without the compositor disconnecting. While
// the old inode is still present, hide the original start flag from the UI.
constexpr uint32_t phoneShellEntered = 8;
constexpr uint32_t phoneShellRestarted = 32;
constexpr uint32_t reportedPrograms(uint32_t mask, uint64_t prior, uint64_t current)
{
    if ((mask & phoneShellRestarted) && prior && (!current || current == prior))
        return mask & ~phoneShellEntered;
    return mask;
}

// Monotonic milliseconds since the session request. Bound both stages
// even when a marker or the first desktop frame never arrives.
struct PhoneStartup {
    int64_t readyAt = -1;
    bool finished = false;

    PhoneWork sample(int64_t ms, bool ready, unsigned frames)
    {
        if (finished || frames > 1 || ms < 0 || ms >= 210000) {
            finished = true;
            return PhoneWork::Idle;
        }
        if (ready && readyAt < 0) readyAt = ms;
        if (readyAt < 0) return ms < 90000 ? PhoneWork::Starting : PhoneWork::Idle;
        if (ms >= readyAt && ms - readyAt < 100000) return PhoneWork::OpeningHome;
        finished = true;
        return PhoneWork::Idle;
    }
};

inline bool knownLaunchAbort(std::string_view trace, int pid)
{
    if (pid <= 0) return false;
    const auto marker = trace.rfind("\nhost-session-end ms=");
    if (marker == std::string_view::npos || trace.find(" leader=" + std::to_string(pid) +
            " exit=134 signal=0 supervisorError=0 ", marker) == std::string_view::npos) return false;
    return trace.find("ikernel: abort_with_payload (pid 1 /sbin/launchd) namespace 7 code 0x1: "
                      "assertion failed: 24B156: launchd + 257104 [B6C82430-974D-3E03-AE51-F9AFD8EEC778]: 0x0") < marker;
}
} // namespace honguo
