// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace orchard::frames {
// The normal iDroid panel socket still carries input, power and control
// records. Only our own local phone reader can consume this header.
inline constexpr uint32_t notice = 0x31504748; // HGP1
inline constexpr uint32_t width = 780, height = 1688;
inline constexpr size_t bytes = size_t(width) * height * 4;
constexpr uint32_t scanLimit(uint32_t hz) {
    return hz >= 60 && hz <= 240 ? (hz > 120 ? 120 : hz) : 60;
}

// Single producer and single consumer. One plane belongs to each side and
// one is in transit. An overloaded reader gets the newest complete picture.
// The writer may recycle an unread picture but never the one being displayed.
// Keep both indices across a socket reconnect. Nothing here is a pointer.
struct alignas(64) Exchange {
    static constexpr uint32_t dirty = 4;
    std::atomic<uint32_t> pending{1};
    std::atomic<uint32_t> owner{0};
    uint32_t client = 0;
    uint32_t scanLimit = 60; // written before fork, immutable thereafter
    alignas(64) uint32_t writing = 0;
    uint64_t serial = 0; // producer only, continues across socket reconnects
    alignas(64) uint32_t reading = 2;

    bool publish() {
        const uint32_t old = pending.exchange(writing | dirty, std::memory_order_acq_rel);
        writing = old & ~dirty;
        return !(old & dirty);
    }
    bool acquire() {
        if (!(pending.load(std::memory_order_acquire) & dirty)) return false;
        reading = pending.exchange(reading, std::memory_order_acq_rel) & ~dirty;
        return true;
    }
};
static_assert(std::atomic<uint32_t>::is_always_lock_free);
// Each bit covers one 32-pixel span in this row. The last span is
// shorter. A native window may return any of its buffers, so combine
// damage since that buffer was last drawn, not just since the last post.
using Damage = std::array<uint32_t, height>;
inline constexpr uint32_t span = 32;
// Keep a zero sentinel above the last span for the trailing-zero scan.
static_assert(width && width <= 31 * span);
inline constexpr uint32_t allSpans = (1u << ((width + span - 1) / span)) - 1;

struct DamageHistory {
    static constexpr uint64_t capacity = 8;
    std::array<Damage, capacity> changes{};

    size_t copy(uint8_t *dst, size_t stride, const uint8_t *src,
                uint64_t previous, uint64_t currentRevision) const {
        size_t written = 0;
        for (size_t y = 0; y < height; ++y) {
            uint32_t mask = 0;
            for (auto i = previous; i < currentRevision; ++i)
                mask |= changes[(i + 1) % capacity][y];
            mask &= allSpans;
            while (mask) {
                const auto first = __builtin_ctz(mask);
                const auto end = first + __builtin_ctz(~(mask >> first));
                const size_t start = first * span * 4;
                const size_t limit = end * span < width ? end * span : width;
                const size_t n = limit * 4 - start;
                std::memcpy(dst + y * stride + start, src + y * width * 4 + start, n);
                written += n;
                mask &= ~((1u << end) - 1);
            }
        }
        return written;
    }
};

struct alignas(64) Plane {
    uint64_t started, converted;
    uint64_t serial;
    Damage damage; // vs serial - 1
    alignas(64) uint8_t pixels[bytes];
};
struct Pool {
    Exchange state;
    Plane planes[3];
};
// Pointer is local to each library. The native session only connects them
// for the fork-based phone path. The ability-based path uses IDFB/HGR1.
inline std::atomic<Pool*> current{nullptr};

class Publisher {
    Pool* pool = nullptr;
    const uint8_t* last = nullptr;
public:
    Publisher() = default;
    Publisher(const Publisher&) = delete;
    Publisher& operator=(const Publisher&) = delete;
    ~Publisher() {
        if (pool) pool->state.owner.store(0, std::memory_order_release);
    }
    void attach(uint32_t client) {
        auto* target = current.load(std::memory_order_acquire);
        uint32_t expected = 0;
        if (client && target && target->state.client == client &&
            target->state.owner.compare_exchange_strong(expected, 1, std::memory_order_acq_rel))
            pool = target;
    }
    Plane* next() const {
        return pool && pool->state.writing < 3 ? &pool->planes[pool->state.writing] : nullptr;
    }
    uint32_t limit() const { return pool ? scanLimit(pool->state.scanLimit) : 60; }
    const uint8_t* previous() const { return last; }
    void reset() { last = nullptr; }
    bool publish(Plane& ready) {
        ready.serial = ++pool->state.serial;
        if (!last) ready.damage.fill(allSpans);
        last = ready.pixels;
        return pool->state.publish();
    }
};
} // namespace orchard::frames
