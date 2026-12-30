// SPDX-License-Identifier: GPL-3.0-or-later
#include "slides.h"
#include "vm.h"
#include <sys/mman.h>

namespace orchard::runtime {
using namespace idroid::vm;
namespace {
constexpr unsigned present = 1, selected = 2, pending = 4;
constexpr uint64_t targetMask = (1ull << 34) - 1;
}

// Include every page touched by a dependency's segments, including a partial
// first or last page shared between several images. LINKEDIT is common to all.
bool Slides::select(const Image& image)
{
    for (const auto& segment : image.segments) {
        if (!segment.size || !(segment.prot & 2)) continue;
        if (segment.address < kSharedRegionBase || segment.address >= cache.dynamic ||
            segment.size > cache.dynamic - segment.address) return false;
        const auto first = (segment.address - kSharedRegionBase) / kPage;
        const auto last = (segment.address + segment.size - 1 - kSharedRegionBase) / kPage;
        for (auto i = first; i <= last; ++i) {
            if (!(pageFlags[i] & present)) return false;
            pageFlags[i] |= selected;
        }
    }
    return true;
}

// dyld_cache_slide_info5 (mach-o/dyld_cache_format.h). The start is a byte
// offset, whereas each chain step counts eight-byte words.
bool Slides::validate(const SlideTable& table) const
{
    const Bytes h{table.info.data(), table.info.size()};
    const auto n = h.u32(8);
    return h.u32(0) == 5 && h.u32(4) == kPage && h.u64(16) == kSharedRegionBase &&
        n == table.bytes / kPage && h.contains(24, uint64_t(n) * 2) &&
        cache.memory.view(table.address, table.bytes);
}

bool Slides::scan(const SlideTable& table)
{
    const Bytes h{table.info.data(), table.info.size()};
    const auto count = h.u32(8);
    auto firstPage = (table.address - kSharedRegionBase) / kPage;
    // Keep the file-backed working set bounded even on a cold pass. Only
    // whole pages in this reader's private mappings are ever discarded.
    constexpr uint32_t batch = 128;
    for (uint32_t start = 0; start < count; start += batch) {
        auto end = std::min(start + batch, count);
        for (uint32_t i = start; i < end; ++i) {
            uint32_t off = h.u16(24 + 2 * i);
            const bool needed = pageFlags[firstPage + i] & selected;
            ++stats.pages;
            if (needed) ++stats.selectedPages;
            if (off == 0xffff) continue;
            if (off % 8) return false;
            pageFlags[firstPage + i] |= pending;
            ++stats.nonempty;
            const auto base = reinterpret_cast<const uint8_t*>(table.address + uint64_t(i) * kPage);
            for (;;) {
                if (off > kPage - 8) return false;
                uint64_t value = 0;
                memcpy(&value, base + off, 8);
                const auto targetPage = (value & targetMask) / kPage;
                const bool valid = targetPage < pageFlags.size() && (pageFlags[targetPage] & present);
                const bool auth = value >> 63;
                if (!auth && ((value >> 42) & 1023)) return false;
                ++stats.pointers;
                stats.authenticated += auth;
                stats.tagged += !auth && ((value >> 34) & 255);
                stats.outside += !valid;
                if (needed) {
                    ++stats.selectedPointers;
                    stats.selectedAuth += auth;
                    stats.selectedOutside += !valid;
                }
                const unsigned next = (value >> 52) & 2047;
                if (!next) break;
                off += next * 8;
            }
        }
        auto first = reinterpret_cast<void*>(table.address + uint64_t(start) * kPage);
        if (madvise(first, uint64_t(end - start) * kPage, MADV_DONTNEED)) return false;
    }
    return true;
}

bool Slides::materialize(Relocations& output)
{
    output = demanded;
    if (!stats.selectedPages || stats.selectedOutside) return false;
    for (const auto& table : cache.slides) {
        const auto firstPage = (table.address - kSharedRegionBase) / kPage;
        const Bytes h{table.info.data(), table.info.size()};
        for (uint32_t i = 0; i < h.u32(8); ++i) {
            auto& state = pageFlags[firstPage + i];
            if ((state & (selected | pending)) != (selected | pending)) continue;
            auto start = h.u16(24 + 2 * i);
            if (start != 0xffff && !output.cachePage(cache, table.address + uint64_t(i) * kPage, start))
                return false;
            state &= ~pending;
        }
    }
    demanded = output;
    return output.updated == stats.selectedPointers && output.authenticated == stats.selectedAuth;
}

bool Slides::ensure(uint64_t page)
{
    if (page < kSharedRegionBase || page >= cache.dynamic || (page % kPage)) return false;
    const auto index = (page - kSharedRegionBase) / kPage;
    if (index >= pageFlags.size() || !(pageFlags[index] & present)) return false;
    if (!(pageFlags[index] & pending)) return true;
    const bool inSet = pageFlags[index] & selected;
    if (!inSet && stats.extraPages >= 512) return false;
    // Like Honguo's cache_pager, never accept caller-provided offsets or
    // fixup lists. The checked cache tables are the only page directory.
    for (const auto& table : cache.slides) {
        if (page < table.address || page - table.address >= table.bytes) continue;
        Bytes h{table.info.data(), table.info.size()};
        const auto start = h.u16(24 + 2 * ((page - table.address) / kPage));
        Relocations extra;
        auto& records = inSet ? demanded : extra;
        if (start == 0xffff || !records.cachePage(cache, page, start)) return false;
        if (inSet) {
            if (!firstDemand) firstDemand = page;
            ++stats.neededPages;
            stats.neededPointers = records.updated;
            stats.neededAuth = records.authenticated;
        } else {
            ++stats.extraPages;
            stats.extraPointers += extra.updated;
            stats.extraAuth += extra.authenticated;
        }
        pageFlags[index] &= ~pending;
        return true;
    }
    return false;
}

bool Slides::checkDemand()
{
    if (!firstDemand || !stats.neededPages || !stats.neededPointers) return false;
    const auto before = demanded.updated;
    const auto view = cache.memory.view(firstDemand, kPage);
    if (!view || !ensure(firstDemand) || before != demanded.updated || ensure(firstDemand + 1) ||
        ensure(cache.dynamic) || ensure(kSharedRegionBase - kPage)) return false;
    for (const auto& r : cache.memory.regions())
        if (r.guard) return !ensure(r.start);
    return false;
}

bool Slides::inspect(const Resolver& graph, const Image& dyld)
{
    pageFlags.resize(cache.size / kPage);
    for (const auto& r : cache.memory.regions()) {
        if (r.guard || r.start == cache.dynamic) continue;
        if (r.start < kSharedRegionBase || r.end > cache.dynamic) return false;
        const auto first = (r.start - kSharedRegionBase) / kPage;
        const auto end = (r.end - kSharedRegionBase) / kPage;
        std::fill(pageFlags.begin() + first, pageFlags.begin() + end, present);
    }
    if (!select(dyld)) return false;
    for (const auto& pair : graph.libraries()) if (!select(pair.second)) return false;
    for (const auto& table : cache.slides)
        if (!validate(table) || !scan(table)) return false;
    return stats.selectedPages && !stats.selectedOutside;
}
}
