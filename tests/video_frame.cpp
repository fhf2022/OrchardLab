// SPDX-License-Identifier: GPL-3.0-or-later
#include "video_frame.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <limits>

int main() {
    using namespace orchard::video;
    static_assert(dimensions(320, 180) && dimensions(4096, 2304));
    static_assert(!dimensions(321, 180) && !dimensions(0, 0) && !dimensions(4096, 2306));
    static_assert(!dimensions(0xffffffffu, 2));
    std::array<uint8_t, 72> src{};
    src.fill(0xee);
    std::array<uint8_t, 12> out{};
    const std::array<uint8_t, 12> expected{0, 255, 0, 255, 1, 2, 3, 4, 5, 90, 128, 255};
    for (Pixels p : {Pixels::NV12, Pixels::NV21, Pixels::I420}) {
        Frame f{4, 2, 8, 6, 2, 2, p, false};
        src.fill(0xee);
        std::memcpy(src.data() + 18, expected.data(), 4);
        std::memcpy(src.data() + 26, expected.data() + 4, 4);
        if (p == Pixels::I420) {
            src[53] = 5; src[54] = 128;
            src[65] = 90; src[66] = 255;
        } else {
            for (size_t x = 0; x < 4; ++x) src[58 + x] = expected[8 + (x ^ (p == Pixels::NV21))];
        }
        assert(pack(f, src, out) && out == expected);
        std::array<uint8_t, 71> shortIn{};
        std::array<uint8_t, 11> shortOut{};
        assert(!pack(f, shortIn, out));
        assert(!pack(f, src, shortOut));
        f.full = true;
        assert(pack(f, src, out) && out[0] == 16 && out[1] == 235 && out[10] == 128 && out[11] == 240);
        f.left = std::numeric_limits<uint32_t>::max() - 1;
        assert(!pack(f, src, out));
        f.left = 1;
        assert(!pack(f, src, out));
        f.left = 2; f.top = 6;
        assert(!pack(f, src, out));
        f.top = 2; f.rows = 0xfffffffeu;
        assert(!pack(f, src, out));
    }
    bool sync = false;
    const std::array<uint8_t, 12> key = {0,0,0,1,9,16,0,0,0,1,0x65,0x88};
    const std::array<uint8_t, 6> delta = {0,0,0,1,0x41,0x20};
    const std::array<uint8_t, 6> corrupt = {0,0,0,1,0xe5,0x99};
    assert(annexSample(key, sync) && sync);
    assert(annexSample(delta, sync) && !sync);
    assert(!annexSample(corrupt, sync) && !annexSample(std::array<uint8_t, 0>{}, sync));
    Tickets tags;
    assert(tags.empty() && !tags.put(0) && !tags.take(0));
    assert(tags.put(1) && tags.put(2) && !tags.put(1) && !tags.put(65));
    assert(tags.take(2) && !tags.take(2) && !tags.take(65) && tags.take(1) && tags.empty());
    assert(tags.put(65) && tags.take(65) && tags.empty());
    std::puts("IAV1: padded 4:2:0, crop bounds, range, Annex B and reordered tokens OK");
}
