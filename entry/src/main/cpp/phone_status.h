// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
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
struct Snapshot {
    std::string zone;
    Battery gauge;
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

// Runs on the existing session worker, after the last guest fork. The first
// report must reach launchd before MobileGestalt queries the power source.
class GaugeLink {
    int fd = -1;
    Battery last;
    void disconnect() {
        if (fd >= 0) close(fd);
        fd = -1;
        last = {};
    }
public:
    GaugeLink() = default;
    GaugeLink(const GaugeLink&) = delete;
    GaugeLink& operator=(const GaugeLink&) = delete;
    ~GaugeLink() { disconnect(); }
    void update(const char* path) {
        if (fd >= 0) {
            pollfd pfd{fd, 0, 0};
            if (poll(&pfd, 1, 0) > 0) disconnect();
        }
        const auto reading = snapshot().gauge;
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
        if (last.percent != reading.percent || last.state != reading.state || last.plugged != reading.plugged)
            OH_LOG_Print(LOG_APP, LOG_INFO, 0x3100, "OrchardStatus",
                         "IDBT percent=%{public}d state=%{public}d plugged=%{public}d",
                         reading.percent, reading.state, reading.plugged);
        last = reading;
    }
};
} // namespace orchard::status
