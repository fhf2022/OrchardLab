// SPDX-License-Identifier: GPL-3.0-or-later
#include "cache.h"
#include "trie.h"
#include "macho.h"
#include "vm.h"
#include <array>
#include <sys/mman.h>
#include <cerrno>
#include <cstdio>

namespace orchard::runtime {
using namespace idroid::vm;
namespace {
constexpr char mainName[] = "dyld_shared_cache_arm64e";
// dyld_cache_header, dyld_subcache_entry, dyld_cache_mapping_info and
// dyld_cache_mapping_and_slide_info from Apple's mach-o/dyld_cache_format.h.
// This reader accepts the pinned iOS 27.2 layout with v2 suffix records.
bool validSuffix(std::string_view suffix, unsigned index)
{
    char prefix[5];
    snprintf(prefix, sizeof prefix, ".%02u", index);
    if (!suffix.starts_with(prefix)) return false;
    const auto kind = suffix.substr(3);
    return kind.empty() || kind == ".dylddata" || kind == ".dyldreadonly" || kind == ".dyldlinkedit";
}
}

bool Cache::loadFile(int dir, const std::string& name, Bytes record)
{
    step = "open " + std::to_string(parts);
    File f(dir, name.c_str());
    if (f.fd < 0) { error = errno; return false; }
    std::array<uint8_t, kPage> first{};
    if (!f.read(first.data(), first.size())) return false;
    Bytes h{first.data(), first.size()};
    const auto begin = h.u32(16), count = h.u32(20), extended = h.u32(312);
    const auto signature = h.u64(40);
    step = "header " + std::to_string(parts);
    if (h.string(0, 16) != "dyld_v1  arm64e" || h.u32(216) != 2 || h.u32(364) != 0x1b0200 ||
        begin < 512 || !count || count > 16 || !h.contains(begin, 32 * count) ||
        h.u32(316) != count || !h.contains(extended, 56 * count) ||
        signature > f.length || h.u64(48) != f.length - signature ||
        h.u64(224) != h.u64(begin)) return false;
    if (record) {
        if (!record.slice(0, 16).same(h.slice(88, 16)) || record.u64(16) >= size ||
            h.u64(begin) != kSharedRegionBase + record.u64(16)) return false;
    } else {
        inode = f.inode;
        fileSize = f.length;
        device = 0x1000004; // iDroid APFS Cryptex volume.
        size = h.u64(232);
        if (h.u64(begin) != kSharedRegionBase || !size || size > kAllocHint - kSharedRegionBase ||
            h.u64(504) != kPage || h.u64(496) != size - kPage) return false;
        dynamic = kSharedRegionBase + size - kPage;
        dyld = h.u64(120);
        entry = h.u64(128);
    }
    for (unsigned j = 0; j < count; ++j) {
        step = "mapping " + std::to_string(mappings);
        auto m = h.slice(begin + 32 * j, 32), full = h.slice(extended + 56 * j, 56);
        const auto addr = m.u64(0), length = m.u64(8), offset = m.u64(16);
        const auto max = m.u32(24), prot = m.u32(28);
        if (!full.slice(0,24).same(m.slice(0,24)) || max != full.u32(48) || prot != full.u32(52) ||
            !(max == 1 || max == 3 || max == 5) || !(prot & 1) || (prot & ~max) ||
            addr < cursor || addr >= dynamic || !length || length > dynamic - addr ||
            offset > signature || length > signature - offset || (j == 0 && offset != 0)) return false;
        if (addr != cursor) {
            error = memory.map(cursor, addr - cursor, 0);
            if (error) return false;
            ++holes;
        }
        error = memory.map(addr, length, prot, f.fd, offset, max);
        if (error) return false;
        if (!j && !memory.view(addr, kPage).same(h)) return false;
        if (full.u64(40) & 8) { // DYLD_CACHE_MAPPING_TEXT_STUBS
            if (max != 5 || prot != 5) return false;
            stubs.push_back(memory.view(addr, length, 5));
        }
        const auto off = full.u64(24), n = full.u64(32);
        if (off || n) {
            if (max != 3 || off >= signature || n > signature - off || n < 24 ||
                n > 24 + 2 * (length / kPage) + 7) return false;
            SlideTable table{addr, length, full.u64(40), std::vector<uint8_t>(n)};
            if (!f.read(table.info.data(), n, off)) return false;
            slides.push_back(std::move(table));
        }
        cursor = addr + length;
        bytes += length;
        ++mappings;
    }
    ++parts;
    return true;
}

uint64_t Cache::lookup(std::string_view name) const
{
    auto pos = images.find(name);
    if (pos != images.end()) return pos->second;
    Bytes value;
    uint64_t index = 0;
    size_t at = 0;
    if (terminal(paths, name, value) != Match::Found || !number(value, at, index) ||
        index >= ordinals.size()) return 0;
    return ordinals[index];
}

bool Cache::index(Bytes h)
{
    using namespace idroid::macho;
    step = "image table";
    auto begin = h.u32(448), count = h.u32(452);
    if (!count || count > 16384 || !h.contains(begin, 32 * count)) return false;
    images.reserve(count);
    ordinals.reserve(count);
    paths = memory.view(h.u64(264), h.u64(272));
    if (!paths) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const auto row = h.slice(begin + 32 * i, 32);
        const auto address = row.u64(0);
        const auto path = h.string(row.u32(24));
        const auto header = memory.view(address, kHeaderSize, 5);
        if (!path.starts_with('/') || !header || !images.emplace(path, address).second) return false;
        Bytes value;
        uint64_t numberInTrie = 0;
        size_t at = 0;
        if (terminal(paths, path, value) != Match::Found || !number(value, at, numberInTrie) ||
            numberInTrie != i) return false;
        ordinals.push_back(address);
        const auto mh = parse_header(header.data);
        if (mh.magic != kMagic64 || mh.cputype != kCpuTypeArm64 || (mh.cpusubtype & 0xffffff) != 2 ||
            mh.filetype != (address == dyld ? 7u : 6u) || !mh.ncmds || mh.sizeofcmds > 256 * 1024 ||
            !memory.view(address, kHeaderSize + mh.sizeofcmds, 5)) return false;
    }
    return lookup("/usr/lib/dyld") == dyld && memory.view(entry, 4, 5);
}

bool Cache::load(const RuntimeRoot& root)
{
    // The original firmware uses guest symlink metadata. Outside ikernel,
    // read the same cache directly from its mounted Cryptex directory.
    File folder(root.fd, root.installed ?
        "private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld" :
        "System/Library/Caches/com.apple.dyld", true);
    const auto dir = folder.fd;
    if (dir < 0) { step = "cache folder"; return false; }
    cursor = kSharedRegionBase;
    if (!loadFile(dir, mainName, {})) return false;
    const auto h = memory.view(kSharedRegionBase, bytes);
    const auto offset = h.u32(392), count = h.u32(396);
    step = "subcache directory";
    if (count != 81 || !h.contains(offset, 56 * count)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const auto record = h.slice(offset + 56 * i, 56);
        const auto suffix = record.string(24, 32);
        if (!validSuffix(suffix, i + 1) ||
            !loadFile(dir, std::string(mainName) + std::string(suffix), record)) return false;
    }
    step = "dynamic region";
    if (cursor != dynamic || (error = memory.map(dynamic, kPage, 1)) != 0) return false;
    // DynamicRegion v3, following iDroid kernel/loader.cpp. Keep the same
    // private file identity in this page and in the initial dyld_file tuple.
    const char volume[] = "/System/Cryptexes/OS";
    const auto& path = guestPath;
    auto region = reinterpret_cast<uint8_t*>(dynamic);
    if (mprotect(region, kPage, PROT_READ | PROT_WRITE) != 0) return false;
    const uint32_t offsets[] = {80, 256};
    memcpy(region, "dyld_data    v3", 16);
    memcpy(region + 16, &device, sizeof device);
    memcpy(region + 24, &inode, sizeof inode);
    memcpy(region + 32, offsets, sizeof offsets);
    memcpy(region + offsets[0], volume, sizeof volume);
    memcpy(region + offsets[1], path, sizeof path);
    if (mprotect(region, kPage, PROT_READ) != 0) return false;
    auto check = memory.view(dynamic, kPage);
    return check.u32(16) == device && check.u64(24) == inode &&
        check.string(check.u32(32)) == volume && check.string(check.u32(36)) == path && index(h);
}
}
