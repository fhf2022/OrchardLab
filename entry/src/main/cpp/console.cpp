// SPDX-License-Identifier: GPL-3.0-or-later
#include "direct.h"
#include "gen/trap_names.inc"
#include "proc.h"
#include "trap.h"
#include <cerrno>
#include <charconv>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace orchard::direct {
namespace {
constexpr uintptr_t lineAddress = output + 1024;
static_assert(lineAddress + sizeof(Line) <= stackTop);

bool allowed(const Call& c, size_t limit = 6)
{
    return c.x16 == idroid::gen::B_write && c.x0 == 1 && c.x1 >= 2 && c.x1 <= limit && limit <= sizeof(Line) && !c.flags;
}
}

bool Console::open()
{
    constexpr uint64_t op = idroid::gen::B_write;
    if (channel[0] >= 0 || allowed({2, 3, op, 0}) || allowed({1, 7, op, 0}) ||
        allowed({1, 0, op, 0}) || allowed({1, 2, idroid::gen::B_read, 0})) return false;
    return pipe2(channel, O_CLOEXEC | O_NONBLOCK) == 0;
}

Console::~Console()
{
    for (int fd : channel) if (fd >= 0) close(fd);
}

// Wire format: guest fd 1 and byte count. Only this broker picks the actual
// channel and address. No inherited stdout, guest pointer or path is used.
bool Console::receive(int task, Call& call, const Line& line, std::string_view expected,
                      std::string* transcript)
{
    if (!allowed(call, expected.empty() ? 6 : expected.size()) || channel[1] < 0 || value >= 0)
        return false;
    const size_t length = call.x1;
    auto* bytes = reinterpret_cast<void*>(lineAddress);
    memcpy(bytes, line.data, length);
    if (!idroid::proc::select_embedded(task)) return false;
    ucontext_t frame{};
    auto& cpu = frame.uc_mcontext;
    cpu.regs[0] = channel[1];
    cpu.regs[1] = lineAddress;
    cpu.regs[2] = length;
    cpu.regs[16] = idroid::gen::B_write;
    idroid::trap::dispatch_frame({&frame, nullptr});
    memset(bytes, 0, sizeof(Line));
    if (!idroid::proc::select_embedded(0)) return false;
    call.x0 = cpu.regs[0];
    call.x1 = 0;
    call.flags = cpu.pstate;
    if ((call.flags & (1ull << 29)) || call.x0 != length) return false;
    char received[sizeof(Line) + 1];
    ssize_t n;
    do { n = read(channel[0], received, sizeof received); } while (n < 0 && errno == EINTR);
    if (n != static_cast<ssize_t>(length) || memcmp(received, line.data, length) ||
        received[n - 1] != '\n') return false;
    if (!expected.empty()) {
        if (!transcript || std::string_view(received, length) != expected) return false;
        transcript->append(received, length);
        return true;
    }
    if (n > 2 && received[0] == '0') return false;
    const auto parsed = std::from_chars(received, received + n - 1, value);
    return parsed.ec == std::errc{} && parsed.ptr == received + n - 1 &&
        received[0] >= '0' && received[0] <= '9' && value >= 0 && value <= 19998;
}

bool Console::matches(int expected)
{
    if (value < 0 || value != expected) return false;
    value = -1; // a new write must precede the next result
    return true;
}
} // namespace orchard::direct
