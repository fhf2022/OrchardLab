// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <string_view>

namespace orchard::runtime {
// External records are little endian on both the device and the build machine.
// A missing range never produces a dangling pointer, even for a wrapped end.
struct Bytes {
    const uint8_t* data = nullptr;
    size_t size = 0;

    bool contains(uint64_t pos, uint64_t count) const {
        return data && pos <= size && count <= size - pos;
    }
    explicit operator bool() const { return data && size; }
    Bytes slice(uint64_t pos, uint64_t length) const {
        if (!contains(pos, length)) return {};
        return {data + pos, static_cast<size_t>(length)};
    }
    template<typename T> T read(uint64_t pos) const {
        T result{};
        if (contains(pos, sizeof(T))) memcpy(&result, data + pos, sizeof(T));
        return result;
    }
    uint16_t u16(uint64_t pos) const { return read<uint16_t>(pos); }
    uint32_t u32(uint64_t pos) const { return read<uint32_t>(pos); }
    uint64_t u64(uint64_t pos) const { return read<uint64_t>(pos); }

    std::string_view string(uint64_t pos, size_t limit = 1024) const {
        if (!contains(pos, 1)) return {};
        auto start = reinterpret_cast<const char*>(data + pos);
        auto end = static_cast<const char*>(memchr(start, 0, std::min(limit, size - pos)));
        return end ? std::string_view(start, end - start) : std::string_view{};
    }
    bool same(Bytes b) const {
        return data && b.data && size == b.size && !memcmp(data, b.data, size);
    }
};
}
