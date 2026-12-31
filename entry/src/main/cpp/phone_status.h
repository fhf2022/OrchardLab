// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cerrno>
#include <type_traits>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <hilog/log.h>

namespace orchard::status {
// iDroid's IDBT packet. The last two readings are not available on this host.
struct Battery {
    uint32_t magic = 0x54424449;
    int32_t percent = -1, state = 1, plugged = 0, present = 0;
    int32_t temperature = 0, millivolts = 0, milliamps = 0, remaining = -1, cycles = -1;
    bool valid() const {
        return percent >= 0 && percent <= 100 && state >= 1 && state <= 5 &&
            (plugged == 0 || plugged == 1 || plugged == 2 || plugged == 4) &&
            (present == 0 || present == 1) && temperature >= -2731 && temperature <= 2000 &&
            millivolts >= 0 && millivolts <= 100000 && milliamps >= -100000 && milliamps <= 100000;
    }
    bool operator==(const Battery&) const = default;
};
static_assert(sizeof(Battery) == 40);
// The iDroid IDWF packet. Send only current link measurements, never scan
// data, hardware identifiers, network names, passwords or operator data.
struct Wifi {
    uint32_t magic = 0x46574449;
    uint32_t powered = 2, associated = 0;
    int32_t rssi = 0;
    uint32_t frequency = 0, speed = 0, address = 0, mask = 0, gateway = 0;
    uint32_t length = 0;
    std::array<uint8_t, 32> name{};
    std::array<uint8_t, 6> accessPoint{};
    uint8_t security = 0, padding = 0;
    uint32_t peer = 0, session = 0;

    bool valid() const {
        return powered <= 1 && associated <= powered &&
            rssi >= -127 && rssi <= 0 && frequency < 100000 && speed < 100000;
    }
    bool operator==(const Wifi&) const = default;
    void state(int s) {
        if (s < 0 || s > 2) return;
        powered = s != 0;
        associated = s == 2;
        if (associated) {
            // The virtual interface needs a nonempty label. The AP address
            // is the local virtual endpoint from iDroid's default report.
            memcpy(name.data(), "Wi-Fi", 5);
            length = 5;
            accessPoint = {0x02, 0xd2, 0x7a, 0, 0, 2};
        }
    }
};
static_assert(sizeof(Wifi) == 88 && offsetof(Wifi, peer) == 80);
struct Snapshot {
    std::string zone;
    Battery gauge;
    Wifi wifi;
    int wifiLevel = -1;
    uint32_t first = 0, second = 0;
};
inline std::mutex guard;
inline Snapshot latest;
inline Snapshot snapshot() {
    std::lock_guard hold(guard);
    return latest;
}
inline void publish(const std::string& zone, const Battery& gauge) {
    std::lock_guard hold(guard);
    latest.zone = zone;
    if (gauge.valid()) latest.gauge = gauge;
}

inline void publishRadio(uint32_t first, uint32_t second) {
    std::lock_guard hold(guard);
    latest.first = first;
    latest.second = second;
}

inline void publishWifi(const Wifi& wifi, int level) {
    std::lock_guard hold(guard);
    latest.wifi = wifi.valid() ? wifi : Wifi{};
    latest.wifiLevel = level;
}

// Runs on the existing session worker, after the last guest fork. The first
// report must reach launchd before MobileGestalt queries the power source.
template <typename Reading>
class StatusLink {
    int fd = -1;
    Reading last;
    void pollPeer() {
        if (fd < 0) return;
        // Read-only status bridge. Consume IDWC requests so they cannot
        // block iDroid. Never change the host radio or scan nearby devices.
        if constexpr (std::is_same_v<Reading, Wifi>) {
            uint8_t bytes[256];
            for (unsigned tries = 0; tries < 4; ++tries) {
                const auto n = recv(fd, bytes, sizeof bytes, MSG_DONTWAIT);
                if (n > 0) continue;
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
                disconnect();
                return;
            }
        }
        pollfd pfd{fd, 0, 0};
        if (poll(&pfd, 1, 0) > 0) disconnect();
    }
    void disconnect() {
        if (fd >= 0) close(fd);
        fd = -1;
        last = {};
    }
public:
    StatusLink() = default;
    StatusLink(const StatusLink&) = delete;
    StatusLink& operator=(const StatusLink&) = delete;
    ~StatusLink() { disconnect(); }
    void update(const char* path, const Reading& reading) {
        pollPeer();
        if (!reading.valid() || reading == last) return;
        if (fd < 0) {
            sockaddr_un addr{};
            addr.sun_family = AF_UNIX;
            if (strlen(path) >= sizeof(addr.sun_path)) return;
            strcpy(addr.sun_path, path);
            fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            if (fd < 0) return;
            ucred peer{};
            socklen_t size = sizeof(peer);
            if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) ||
                getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) ||
                size != sizeof(peer) || peer.uid != getuid()) {
                disconnect();
                return;
            }
        }
        if (send(fd, &reading, sizeof(reading), MSG_DONTWAIT | MSG_NOSIGNAL) != sizeof(reading)) {
            disconnect();
            return;
        }
        if constexpr (std::is_same_v<Reading, Battery>) {
            if (last.percent != reading.percent || last.state != reading.state || last.plugged != reading.plugged)
                OH_LOG_Print(LOG_APP, LOG_INFO, 0x3100, "OrchardStatus",
                             "IDBT percent=%{public}d state=%{public}d plugged=%{public}d",
                             reading.percent, reading.state, reading.plugged);
        } else if (last.powered != reading.powered || last.associated != reading.associated) {
            OH_LOG_Print(LOG_APP, LOG_INFO, 0x3100, "OrchardStatus",
                         "IDWF on=%{public}u connected=%{public}u", reading.powered, reading.associated);
        }
        last = reading;
    }
};
} // namespace orchard::status
