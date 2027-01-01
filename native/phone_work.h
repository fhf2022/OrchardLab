// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

namespace honguo {
// Owner to supervisor. A boot stage is not an installation request.
enum class PhoneWork : uint8_t { Idle = 1, Installing, Starting, OpeningHome, LoadingPoster, FirstInteraction };

constexpr bool validPhoneWork(PhoneWork work)
{
    return work == PhoneWork::Idle || work == PhoneWork::Installing ||
           work == PhoneWork::Starting || work == PhoneWork::OpeningHome || work == PhoneWork::LoadingPoster ||
           work == PhoneWork::FirstInteraction;
}

// Do not mistake a horizontal page turn for opening Search. This
// classifier observes the first contact on the input reader only. All
// events are still delivered to iOS. Coordinates are normalized to the
// portrait panel, whose height is roughly twice its width.
struct PhoneGesture {
    float startX = 0, startY = 0;
    bool down = false;

    bool canSearch(unsigned phase, float x, float y)
    {
        if (phase == 0) {
            startX = x;
            startY = y;
            down = true;
            return false;
        }
        if (phase == 3) { *this = {}; return false; }
        if (!down || (phase != 1 && phase != 2)) return false;
        const float dx = x > startX ? x - startX : startX - x;
        const float dy = y > startY ? y - startY : startY - y;
        // A downward drag on the page can open Search. Edge gestures
        // belong to Control Center, notifications and the app switcher.
        const bool pull = startY > .055f && startY < .925f &&
                          y - startY >= .012f && 2 * dy >= dx;
        // Allow some margin around the Search pill above the Dock on
        // the 390 x 844 phone. A tap on an icon must not enable unrelated
        // future prelaunches. No touch is intercepted or synthesized.
        const bool tap = phase == 2 && dx < .04f && dy < .03f &&
                         startX > .28f && startX < .72f && startY > .755f && startY < .895f;
        const bool release = pull || tap;
        if (phase == 2 || release) *this = {};
        return release;
    }
};

// A real search request usually enters Spotlight in a few hundred ms.
// Leave time for a busy shell to retry, but never let one gesture admit
// periodic, speculative re-launches for the rest of the session.
constexpr bool recentSearchInput(uint64_t inputUs, uint64_t nowUs)
{
    return inputUs && nowUs >= inputUs && nowUs - inputUs < 5'000'000;
}

// Keep a single background app switchable. A service launch can add
// several MiB of page tables for just one sample. Allow a brief excursion
// only when the available memory is healthy. Real pressure wins at once.
struct PhoneSwitchBudget {
    int64_t aboveSince = 0;

    constexpr bool retain(int64_t now, int available, bool incomplete, unsigned tablesKiB,
                          bool hidden, bool installing)
    {
        if (now <= 0 || incomplete || available < 18 || !tablesKiB || hidden || installing ||
            tablesKiB >= 342u * 1024) return false;
        if (tablesKiB < 338u * 1024) {
            aboveSince = 0;
            return true;
        }
        if (available < 24) return false;
        if (!aboveSince) aboveSince = now;
        return now >= aboveSince && now - aboveSince < 2'000'000'000LL;
    }
};

// Only two timestamps cross the input/process boundary. A key or
// multi-touch shortcut can request Search over an app. A one-finger
// drag in a foreground app is likely just scrolling its contents.
struct PhoneSearch {
    std::atomic<uint64_t> touchUs{0}, directUs{0};

    void reset()
    {
        touchUs.store(0, std::memory_order_release);
        directUs.store(0, std::memory_order_release);
    }

    template <typename Foreground>
    bool defer(std::string_view path, PhoneWork work, uint64_t nowUs, Foreground foreground)
    {
        if (path != "/Applications/Spotlight.app/Spotlight" ||
            (work != PhoneWork::OpeningHome && work != PhoneWork::FirstInteraction &&
             work != PhoneWork::Idle)) return false;
        if (recentSearchInput(directUs.load(std::memory_order_acquire), nowUs)) return false;
        auto input = touchUs.load(std::memory_order_acquire);
        if (!recentSearchInput(input, nowUs)) return true;
        if (!foreground()) return false;
        // Discard a scroll even if the app later moves to the background.
        // Do not erase an intervening touch on the newly visible Home.
        touchUs.compare_exchange_strong(input, 0, std::memory_order_relaxed);
        return true;
    }
};

// The status-only path sends a signal strength, not a network identity.
// -1 waits for a desktop, 0 removes the override. The low two bits hold
// the number of bars, upper bits the magnitude of the measured dBm.
constexpr int16_t phoneSignal(bool linked, int rssi, int level)
{
    if (!linked || rssi >= 0 || rssi < -127 || level < 0 || level > 4) return 0;
    return int16_t((-rssi << 2) | (level < 2 ? 1 : level == 2 ? 2 : 3));
}

// HarmonyOS radio.NetworkType -> STStatusBarDataCellularEntry type,
// using iDroid CellularMapping. The bottom three bits carry 1..4 bars.
constexpr uint8_t phoneCell(uint32_t reading)
{
    constexpr uint8_t types[] = {0, 2, 1, 4, 4, 6, 10};
    const auto family = reading >> 3;
    const auto bars = reading & 7;
    if (family == 0 || family > 6 || !bars || bars > 4) return 0;
    return uint8_t((types[family] << 3) | bars);
}

constexpr bool validPhoneCell(uint8_t cell)
{
    const auto type = cell >> 3;
    return !cell || ((cell & 7) > 0 && (cell & 7) <= 4 &&
                     (type == 1 || type == 2 || type == 4 || type == 6 || type == 10));
}

struct PhoneControl {
    PhoneWork work = PhoneWork::Idle;
    uint8_t primary = 0, secondary = 0, reserved = 0;
    int32_t wifi = -1;

    constexpr int status() const {
        // -1 = no picture. Wi-Fi occupies bits 0..8, then seven per radio.
        return wifi < 0 ? -1 : wifi | (int(primary) << 9) | (int(secondary) << 16);
    }

    constexpr bool valid() const {
        return validPhoneWork(work) && !reserved && validPhoneCell(primary) && validPhoneCell(secondary) &&
            (wifi == -1 || wifi == 0 || (wifi > 4 && wifi <= 511 && (wifi & 3)));
    }
    constexpr bool operator!=(PhoneControl other) const {
        return work != other.work || status() != other.status();
    }
};
static_assert(sizeof(PhoneControl) == 8);

// idroid-installd replaces its ready marker atomically on each notification.
// SpringBoard can be relaunched without the compositor disconnecting. While
// the old inode is still present, hide the original start flag from the UI.
constexpr uint32_t phoneShellEntered = 8;
constexpr uint32_t phoneShellRestarted = 32;
constexpr uint32_t phonePosterEntered = 64;
constexpr uint32_t livePrograms(uint32_t mask, int32_t shellPid)
{
    if (shellPid < 0) mask |= phoneShellRestarted;
    return shellPid > 0 ? mask : mask & ~phoneShellEntered;
}

constexpr bool shellChanged(int32_t previous, int32_t next)
{
    return next != 0 && previous != next && (previous != 0 || next < 0);
}

constexpr uint32_t reportedPrograms(uint32_t mask, uint64_t prior, uint64_t current)
{
    if ((mask & phoneShellRestarted) && prior && (!current || current == prior))
        return mask & ~phoneShellEntered;
    return mask;
}

// Monotonic milliseconds since the session request. Bound all phases
// even when a marker or the first desktop frame never arrives.
struct PhoneStartup {
    int64_t origin = 0, readyAt = -1, paintedAt = -1;
    bool finished = false;

    // A new SpringBoard can arrive minutes after the original boot.
    // Give the new generation the same bounded windows, even if the old
    // one timed out. Do not change the app's session time or IPA deadline.
    void restart(int64_t sessionMs)
    {
        *this = {};
        origin = sessionMs;
    }

    PhoneWork sample(int64_t sessionMs, bool ready, bool screenContent, uint32_t programs = 0)
    {
        const int64_t ms = origin >= 0 && sessionMs >= origin ? sessionMs - origin : -1;
        if (finished || ms < 0 || ms >= 210000) {
            finished = true;
            return PhoneWork::Idle;
        }
        if (ready && readyAt < 0) readyAt = ms;
        if (screenContent && paintedAt < 0) paintedAt = ms;
        if (paintedAt >= 0) {
            if (ms >= paintedAt && ms - paintedAt < 20000) return PhoneWork::FirstInteraction;
            finished = true;
            return PhoneWork::Idle;
        }
        if (readyAt < 0) {
            if (ms >= 90000) return PhoneWork::Idle;
            return programs & phonePosterEntered ? PhoneWork::LoadingPoster : PhoneWork::Starting;
        }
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
