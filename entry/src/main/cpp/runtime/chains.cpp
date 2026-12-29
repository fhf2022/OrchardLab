// SPDX-License-Identifier: GPL-3.0-or-later
#include "chains.h"

namespace orchard::runtime {
// Field layouts in mach-o/fixup-chains.h. Accept the arm64e userland24
// encoding and plain arm64 64/64_OFFSET chains. Reject other encodings.
bool Chains::page(const Image& image, uint64_t address, unsigned pageSize, unsigned offset, unsigned format)
{
    const bool arm64e = format == 12;
    if (!arm64e && format != 2 && format != 6) return false;
    const unsigned stride = arm64e ? 8 : 4;
    if (offset % stride) return false;
    for (;;) {
        if (offset > pageSize - 8 || sites.size() >= 262144) return false;
        const auto location = address + offset;
        auto slot = image.at(location, 8);
        if (!slot) return false;
        auto raw = slot.u64(0);
        bool auth = arm64e && (raw >> 63);
        bool bind = (raw >> (arm64e ? 62 : 63)) & 1;
        uint64_t target = 0;
        int64_t addend = 0;
        if (bind) {
            target = raw & 0xffffff;
            if (target >= imports.size()) return false;
            if (arm64e) {
                if ((raw >> 24) & 255) return false;
                if (!auth) {
                    addend = (raw >> 32) & 0x7ffff;
                    if (addend >= 0x40000) addend -= 0x80000;
                }
            } else {
                if ((raw >> 32) & 0x7ffff) return false;
                addend = (raw >> 24) & 255;
            }
            ++binds;
        } else {
            const unsigned bits = arm64e ? (auth ? 32 : 43) : 36;
            target = raw & ((1ull << bits) - 1);
            if (format != 2) {
                if (target > UINT64_MAX - image.base) return false;
                target += image.base;
            }
            if (!image.contains(target)) return false;
        }
        if (auth) ++authenticated;
        sites.push_back({location, raw, target, addend, bind, auth});
        const unsigned next = (raw >> 51) & (arm64e ? 0x7ffu : 0xfffu);
        if (!next) return true;
        if (next * stride < 8) return false;
        offset += next * stride;
    }
}

bool Chains::read(const Image& image)
{
    auto header = image.fixups;
    if (!header.contains(0, 28) || header.u32(0) || header.u32(24)) return false;
    const auto starts = header.u32(4), table = header.u32(8), symbols = header.u32(12);
    const auto count = header.u32(16), type = header.u32(20);
    if (type < 1 || type > 3 || count > 65536 || starts < 28 || starts >= table ||
        table > symbols || symbols > header.size) return false;
    const unsigned stride = 1u << (type + 1);
    if (count > (symbols - table) / stride) return false;
    imports.reserve(count);
    for (unsigned i = 0; i < count; ++i) {
        auto row = header.slice(table + stride * i, stride);
        auto flags = row.u32(0);
        auto ordinal = flags & (type == 3 ? 0xffffu : 0xffu);
        bool weak = flags & (type == 3 ? 0x10000u : 0x100u);
        uint64_t off = type == 3 ? row.u32(4) : flags >> 9;
        auto name = header.string(symbols + off);
        int64_t addend = type == 3 ? row.read<int64_t>(8) : type == 2 ? row.read<int32_t>(4) : 0;
        if (!ordinal || ordinal > image.libraries.size() || name.empty()) return false;
        imports.push_back({name, ordinal, weak, addend});
    }
    auto list = header.slice(starts, table - starts);
    auto n = list.u32(0);
    if (!n || n > image.segments.size() || !list.contains(4, 4 * n)) return false;
    for (unsigned i = 0; i < n; ++i) {
        auto info = list.u32(4 + i * 4);
        if (!info) continue;
        if (info < 4 + 4 * n) return false;
        auto row = list.slice(info, list.u32(info));
        const auto& segment = image.segments[i];
        const auto pages = row.u16(20), pageSize = row.u16(4), format = row.u16(6);
        if (!row.contains(22, 2 * pages) || (pageSize != 4096 && pageSize != 16384) ||
            segment.address < image.base || row.u64(8) != segment.address - image.base ||
            !(segment.prot & 2) || uint64_t(pages) * pageSize > segment.size) return false;
        for (unsigned j = 0; j < pages; ++j) {
            auto offset = row.u16(22 + 2 * j);
            if (offset == 0xffff) continue;
            if (offset >= pageSize || !page(image, segment.address + j * pageSize, pageSize, offset, format))
                return false;
        }
    }
    return true;
}
}
