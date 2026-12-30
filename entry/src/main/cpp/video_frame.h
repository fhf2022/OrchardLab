// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace orchard::video {
constexpr uint32_t kAvcMagic = 0x49415631;  // IAV1, iDroid kernel/avc.cpp
constexpr size_t kMaxSample = 4u << 20;
constexpr size_t kMaxParameter = 65535;

constexpr bool dimensions(uint32_t w, uint32_t h) {
    return w && h && w <= 4096 && h <= 4096 && w * h <= 4096u * 2304 && !((w | h) & 1);
}

enum class Pixels { NV12, NV21, I420 };
struct Frame {
    uint32_t width, height, stride, rows, left, top;
    Pixels pixels;
    bool full;
};

// iOS asks for video-range 420v. Do not transmit decoder alignment, uninitialized
// edge padding or bytes outside the visible region. Restrict to even 4:2:0 crops.
template<class Input, class Output>
inline bool pack(const Frame& f, const Input& src, Output& dst) {
    if (!dimensions(f.width, f.height) || f.stride > 16384 || f.rows > 8192 ||
        ((f.stride | f.rows | f.left | f.top) & 1) || f.left > f.stride || f.top > f.rows ||
        f.width > f.stride - f.left || f.height > f.rows - f.top ||
        dst.size() != size_t(f.width) * f.height * 3 / 2) return false;
    const size_t yBytes = size_t(f.stride) * f.rows;
    if (src.size() < yBytes * 3 / 2) return false;
    auto* out = dst.data();
    for (uint32_t row = 0; row < f.height; ++row, out += f.width)
        std::memcpy(out, src.data() + size_t(f.top + row) * f.stride + f.left, f.width);
    for (uint32_t row = 0; row < f.height / 2; ++row, out += f.width) {
        const size_t offset = size_t(f.top / 2 + row) * f.stride + f.left;
        const auto* chroma = src.data() + yBytes;
        if (f.pixels == Pixels::NV12) {
            std::memcpy(out, chroma + offset, f.width);
        } else if (f.pixels == Pixels::NV21) {
            for (size_t x = 0; x < f.width; ++x) out[x] = chroma[offset + (x ^ 1)];
        } else if (f.pixels == Pixels::I420) {
            for (size_t x = 0; x < f.width; x += 2) {
                out[x] = chroma[(offset + x) / 2];
                out[x + 1] = chroma[yBytes / 4 + (offset + x) / 2];
            }
        } else return false;
    }
    if (f.full) {
        for (size_t i = 0; i < dst.size(); ++i) {
            unsigned span = i < size_t(f.width) * f.height ? 219 : 224;
            dst[i] = uint8_t(16 + (dst[i] * span + 127) / 255);
        }
    }
    return true;
}

template<class Input>
inline bool annexSample(const Input& src, bool& sync) {
    if (src.size() < 5 || src.size() > kMaxSample || src[0] || src[1] || src[2] || src[3] != 1) return false;
    sync = false;
    for (size_t i = 3; i + 1 < src.size(); ++i) {
        if (src[i] == 1 && !src[i - 1] && !src[i - 2]) {
            const auto type = src[i + 1] & 31;
            if (src[i + 1] & 128 || !type || type > 23) return false;
            if (type == 5) sync = true;
        }
    }
    return true;
}

// VideoToolbox may deliver delayed or reordered samples. Map back by the
// original nonzero token, with exactly the guest's 64 outstanding slots.
class Tickets {
    uint32_t tags[64]{};
    size_t count = 0;
public:
    bool put(uint32_t tag) {
        if (!tag || tags[tag % 64]) return false;
        tags[tag % 64] = tag;
        ++count;
        return true;
    }
    bool take(uint32_t tag) {
        if (!tag || tags[tag % 64] != tag) return false;
        tags[tag % 64] = 0;
        --count;
        return true;
    }
    bool empty() const { return count == 0; }
};
} // namespace orchard::video
