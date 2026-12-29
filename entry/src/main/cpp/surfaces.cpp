// SPDX-License-Identifier: GPL-3.0-or-later
#include "surfaces.h"
#include "direct.h"
#include "guest-abi.h"
#include "iosurface.h"
#include "ipc.h"
#include "trap.h"
#include <cstring>

namespace orchard {
namespace {
namespace io = idroid::iosurface;
constexpr uint32_t bgra = 0x42475241;
constexpr uint32_t before = 0x1234abcd, after = 0xfedc4321;
constexpr uint64_t seedAddress = direct::output + 1024;

bool accessFrame(uint32_t id, bool unlock, bool readOnly, uint32_t expected)
{
    const uint64_t args[3] = {id, readOnly ? 1u : 0u, seedAddress};
    uint32_t seed = 0;
    return io::trap(unlock ? 3 : 2, args) == 0 &&
        idroid::trap::copy_in(&seed, seedAddress, sizeof seed) && seed == expected;
}
}

bool CpuSurface::open()
{
    io::Props props{};
    props.width = ORCHARD_WIDTH;
    props.height = ORCHARD_HEIGHT;
    props.pixel_format = bgra;
    props.offset = 64;
    auto narrow = props;
    narrow.bytes_per_row = ORCHARD_WIDTH * 4 - 1;
    if (io::layout(narrow)) return false;
    std::vector<uint8_t> reply;
    std::vector<uint64_t> scalars;
    if (io::method(0, {}, {}, &props, scalars, reply) != 0 || reply.size() < 0x4c) return false;
    uint64_t pixels = 0;
    memcpy(&id, reply.data() + 0x18, sizeof id);
    client = id != 0;
    memcpy(&pixels, reply.data(), sizeof pixels);
    io::Props layout{};
    void* base = nullptr;
    held = id && io::hold(id, &layout, &base);
    if (!held || !base || reinterpret_cast<uintptr_t>(base) != pixels ||
        layout.width != ORCHARD_WIDTH || layout.height != ORCHARD_HEIGHT ||
        layout.pixel_format != bgra || layout.bytes_per_element != 4 ||
        layout.bytes_per_row != ORCHARD_WIDTH * 4 || layout.offset != props.offset ||
        layout.alloc_size < props.offset + sizeof(GuestFrame) + sizeof after) return false;
    auto* start = static_cast<uint8_t*>(base) + layout.offset;
    frame = reinterpret_cast<GuestFrame*>(start);
    if (!beginWrite()) return false;
    memcpy(start - sizeof before, &before, sizeof before);
    memcpy(start + sizeof(GuestFrame), &after, sizeof after);
    return true;
}

bool CpuSurface::beginWrite()
{
    if (writing || !held || !frame) return false;
    writing = accessFrame(id, false, false, seed);
    return writing;
}

bool CpuSurface::complete()
{
    if (!writing || !frame) return false;
    writing = false;
    ++seed;
    if (!accessFrame(id, true, false, seed) || !accessFrame(id, false, true, seed)) return false;
    const auto* start = reinterpret_cast<const uint8_t*>(frame);
    const bool intact = !memcmp(start - sizeof before, &before, sizeof before) &&
        !memcmp(start + sizeof(GuestFrame), &after, sizeof after);
    return accessFrame(id, true, true, seed) && intact;
}

// Follow the upstream surfaceport test: leave only the Mach send right
// alive, then recover the same surface and its pixels through that right.
bool CpuSurface::handoff()
{
    if (!client || !held || writing || !frame) return false;
    std::vector<uint8_t> reply;
    std::vector<uint64_t> scalars;
    if (io::method(35, {id, 0}, {}, nullptr, scalars, reply) || scalars.size() != 1 || !scalars[0]) return false;
    port = static_cast<uint32_t>(scalars[0]);
    const uint64_t args[] = {id, 0, 0};
    io::unhold(id);
    held = false;
    if (io::trap(4, args) || io::trap(5, args)) return false;
    client = false;
    const auto old = reinterpret_cast<uintptr_t>(frame);
    frame = nullptr;
    if (io::method(34, {port}, {}, nullptr, scalars, reply)) return false;
    client = true;
    if (reply.size() < 0x4c) return false;
    uint32_t retrieved = 0;
    uint64_t base = 0, offset = 0;
    memcpy(&retrieved, reply.data() + 0x18, sizeof retrieved);
    memcpy(&base, reply.data(), sizeof base);
    memcpy(&offset, reply.data() + 0x40, sizeof offset);
    if (retrieved != id || offset != 64 || base != old - offset) return false;
    frame = reinterpret_cast<GuestFrame*>(base + offset);
    return accessFrame(id, false, true, seed) && accessFrame(id, true, true, seed);
}

bool CpuSurface::close()
{
    if (!id) return false;
    if (writing) complete();
    if (held) io::unhold(id);
    const uint64_t args[] = {id, 0, 0};
    bool closed = !client || (!io::trap(4, args) && !io::trap(5, args));
    if (port) {
        if (idroid::ipc::port_deallocate(port)) closed = false;
        std::vector<uint64_t> scalars;
        std::vector<uint8_t> reply;
        if (!io::method(34, {port}, {}, nullptr, scalars, reply)) closed = false;
    }
    io::Props unused{};
    void* stale = nullptr;
    const bool found = io::hold(id, &unused, &stale);
    if (found) io::unhold(id);
    *this = {};
    return closed && !found;
}
} // namespace orchard
