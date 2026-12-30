// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <string>
#include <thread>
#include <sys/types.h>

namespace orchard::video {
// Start after the last guest fork. Own decoder instances only in the HAP.
class Link {
public:
    Link() = default;
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;
    bool start(const std::string& home);
    ~Link();
private:
    void acceptLoop();
    std::atomic<bool> closing{false};
    std::thread workers[2];
    int listener = -1;
    std::string path;
    dev_t device{};
    ino_t inode{};
};
} // namespace orchard::video
