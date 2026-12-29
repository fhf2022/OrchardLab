// SPDX-License-Identifier: GPL-3.0-or-later
#include "surfaces.h"
#include "direct.h"
#include "guest-abi.h"
#include "iosurface.h"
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
    writing = accessFrame(id, false, false, 1);
    if (!writing) return false;
    memcpy(start - sizeof before, &before, sizeof before);
    memcpy(start + sizeof(GuestFrame), &after, sizeof after);
    return true;
}

bool CpuSurface::complete()
{
    if (!writing || !frame) return false;
    writing = false;
    if (!accessFrame(id, true, false, 2) || !accessFrame(id, false, true, 2)) return false;
    const auto* start = reinterpret_cast<const uint8_t*>(frame);
    const bool intact = !memcmp(start - sizeof before, &before, sizeof before) &&
        !memcmp(start + sizeof(GuestFrame), &after, sizeof after);
    return accessFrame(id, true, true, 2) && intact;
}

bool CpuSurface::close()
{
    if (!id) return false;
    if (writing) complete();
    if (held) io::unhold(id);
    const uint64_t args[] = {id, 0, 0};
    const bool closed = !io::trap(4, args) && !io::trap(5, args);
    io::Props unused{};
    void* stale = nullptr;
    const bool found = io::hold(id, &unused, &stale);
    if (found) io::unhold(id);
    *this = {};
    return closed && !found;
}
} // namespace orchard
