// SPDX-License-Identifier: GPL-3.0-or-later
#include "image.h"
#include "macho.h"
#include "vm.h"
#include <sys/mman.h>
#include <limits>

namespace orchard::runtime {
using namespace idroid::macho;
using namespace idroid::vm;
namespace {
// Command numbers and field offsets: mach-o/loader.h and ARM_THREAD_STATE64
// in mach/arm/thread_status.h. Only 64-bit iOS Mach-O is accepted.
constexpr uint32_t segment64 = 0x19, uuidCommand = 0x1b, mainCommand = 0x80000028;
constexpr uint32_t chainedCommand = 0x80000034, exportsCommand = 0x80000033;
constexpr uint32_t dylib = 0xc, identity = 0xd, loadDyld = 0xe, idDyld = 0xf;
constexpr uint32_t weakLib = 0x80000018, reexport = 0x8000001f, upward = 0x80000023;
}

bool Image::contains(uint64_t a, unsigned prot) const
{
    for (const auto& s : segments)
        if ((s.prot & prot) == prot && s.contains(a, 1)) return true;
    return false;
}

Bytes Image::at(uint64_t a, size_t length) const
{
    for (const auto& s : segments) {
        if (!s.contains(a, length) || length > s.fileSize || a - s.address > s.fileSize - length) continue;
        return file.slice(s.offset + (a - s.address), length);
    }
    return {};
}

bool Image::fromCache(const Space& cache, uint64_t address)
{
    auto head = cache.view(address, kHeaderSize, 5);
    if (!head || head.u32(20) > 256 * 1024) return false;
    auto bytes = cache.view(address, kHeaderSize + head.u32(20), 5);
    return parse(bytes, &cache) && base == address;
}

bool Image::parse(Bytes bytes, const Space* cache)
{
    if (!bytes.contains(0, kHeaderSize)) return false;
    const auto h = parse_header(bytes.data);
    if (h.magic != kMagic64 || h.cputype != kCpuTypeArm64 || !h.ncmds || h.ncmds > 4096 ||
        !commands_in_file(h.sizeofcmds, bytes.size) || h.sizeofcmds > 256 * 1024) return false;
    type = h.filetype;
    subtype = h.cpusubtype & 0x00ffffff;
    if ((type != 2 && type != 6 && type != 7) || (subtype != 0 && subtype != 2)) return false;
    if (!cache) file = bytes;
    const auto commands = bytes.slice(kHeaderSize, h.sizeofcmds);
    uint32_t off = 0;
    uint64_t start = 0;
    Bytes exportInfo, chainInfo, legacy;
    bool text = false, pc = false, relative = false;
    Segment link{};
    for (unsigned i = 0; i < h.ncmds; ++i) {
        uint32_t cmd = 0;
        auto n = command_at(commands.data, h.sizeofcmds, off, &cmd);
        if (!n || n % 8) return false;
        auto c = commands.slice(off, n);
        off += n;
        switch (cmd) {
            case segment64: {
                if (n < 72 || c.u32(64) > (n - 72) / 80 || segments.size() >= 64) return false;
                Segment s{c.u64(24), c.u64(32), c.u64(40), c.u64(48), c.u32(60)};
                if (s.size > UINT64_MAX - s.address || s.fileSize > s.size ||
                    s.fileSize > UINT64_MAX - s.offset || (!cache && !file.contains(s.offset, s.fileSize)) ||
                    (s.prot & ~7u) || (s.prot & 6) == 6) return false;
                auto name = c.string(8, 16);
                if (name == "__TEXT") {
                    if (text || s.prot != 5 || s.fileSize < kHeaderSize + h.sizeofcmds ||
                        (!cache && s.offset)) return false;
                    base = s.address;
                    text = true;
                } else if (name == "__LINKEDIT") {
                    if (link.fileSize || s.prot != 1) return false;
                    link = s;
                }
                if (cache && (name == "__TPRO_CONST" || name == "__DATA_CONST" || name == "__TEXT")) {
                    for (uint32_t j = 0; j < c.u32(64); ++j) {
                        const auto section = c.slice(72 + 80 * j, 80);
                        const auto kind = section.string(0, 16);
                        if (kind == "__init_offsets" && name == "__TEXT" &&
                            section.string(16, 16) == name && section.u64(40) == 4 &&
                            (section.u32(64) & 255) == 0x16 && s.contains(section.u64(32), 4)) {
                            auto entry = cache->view(section.u64(32), 4);
                            if (!entry || (entry.u32(0) & 3) || entry.u32(0) > s.size - 4) return false;
                            initializer = s.address + entry.u32(0);
                        }
                        if (section.string(16, 16) != name || section.u64(40) != 8 ||
                            !s.contains(section.u64(32), 8)) continue;
                        if (name == "__TPRO_CONST" && kind == "__dyld_apis") apiSlot = section.u64(32);
                        if (name == "__DATA_CONST" && kind == "__helper") helperSlot = section.u64(32);
                    }
                }
                segments.push_back(s);
                break;
            }
            case dylib: case weakLib: case reexport: case upward: case identity:
            case loadDyld: case idDyld: {
                const unsigned min = (cmd == loadDyld || cmd == idDyld) ? 12 : 24;
                if (n < min || c.u32(8) < min) return false;
                const auto path = c.string(c.u32(8));
                if (path.empty()) return false;
                if (cmd == identity || cmd == idDyld) {
                    if (!installName.empty()) return false;
                    installName = path;
                } else if (cmd == loadDyld) {
                    if (!linker.empty()) return false;
                    linker = path;
                } else {
                    libraries.push_back({path, cmd == reexport, cmd == weakLib});
                }
                break;
            }
            case 5: // LC_UNIXTHREAD
                if (n < 288 || c.u32(8) != 6 || c.u32(12) != 68 || pc) return false;
                start = c.u64(272);
                pc = true;
                break;
            case mainCommand:
                if (n != 24 || pc) return false;
                start = c.u64(8);
                relative = pc = true;
                break;
            case uuidCommand:
                if (n != 24 || uuid) return false;
                uuid = c.slice(8, 16);
                break;
            case 0x80000022: // LC_DYLD_INFO_ONLY
                if (n != 48 || legacy) return false;
                legacy = c;
                break;
            case chainedCommand: case exportsCommand: {
                auto& info = cmd == chainedCommand ? chainInfo : exportInfo;
                if (n != 16 || info) return false;
                info = c;
                break;
            }
            case 0x32: // LC_BUILD_VERSION
                if (n < 24 || c.u32(8) != 2) return false;
                break;
            case kEncryptionInfo: case kEncryptionInfo64:
                if (n < kEncryptionInfoSize || c.u32(16) != 0) return false;
                break;
        }
    }
    if (off != h.sizeofcmds || !text || !link.fileSize || (relative && start > UINT64_MAX - base)) return false;
    entry = relative ? base + start : start;
    if (type != 6 && (!pc || !entry || (entry & 3) || !contains(entry, 5))) return false;
    auto payload = [&](Bytes record, unsigned field = 8) -> Bytes {
        auto pos = record.u32(field), length = record.u32(field + 4);
        if (pos < link.offset || length > link.fileSize || pos - link.offset > link.fileSize - length) return {};
        return cache ? cache->view(link.address + (pos - link.offset), length) : file.slice(pos, length);
    };
    if (legacy && !cache) {
        if (chainInfo || legacy.u32(28)) return false;
        rebases = payload(legacy);
        binds = payload(legacy, 16);
        lazyBinds = payload(legacy, 32);
        exports = payload(legacy, 40);
    }
    if (exportInfo) exports = payload(exportInfo);
    if (chainInfo) fixups = payload(chainInfo);
    return (!exportInfo || !exportInfo.u32(12) || exports) && (!chainInfo || fixups);
}

bool DiskImage::read(int dir, const char* name, unsigned type)
{
    File f(dir, name);
    if (!f.length || f.length > 8 * 1024 * 1024) return false;
    inode = f.inode;
    device = 0x1000001; // iDroid read-only APFS system volume.
    data.resize(f.length);
    return f.read(data.data(), data.size()) && image.parse({data.data(), data.size()}) &&
        image.type == type && image.subtype == 2 && image.uuid && image.fixups;
}

// Stage a private, byte-exact data view at the guest addresses. Keep __PAGEZERO
// absent, zero every BSS tail, and return all readable segments to read-only.
bool Image::stage(Space& space, uint64_t slide) const
{
    if (!file) return false;
    for (const auto& s : segments) {
        if (!s.prot && !s.fileSize && !s.address && s.size == kGuestLo) continue;
        if (!s.prot || s.address > UINT64_MAX - slide || s.size > 16 * 1024 * 1024) return false;
        const auto addr = s.address + slide;
        if (addr >= kSharedRegionBase || s.size > kSharedRegionBase - addr ||
            space.map(addr, s.size, s.prot)) return false;
        auto p = reinterpret_cast<void*>(addr);
        if (mprotect(p, s.size, PROT_READ | PROT_WRITE) != 0) return false;
        memcpy(p, file.data + s.offset, s.fileSize);
        if (mprotect(p, s.size, PROT_READ) != 0 ||
            (s.fileSize && !space.view(addr, s.fileSize).same(file.slice(s.offset, s.fileSize)))) return false;
        if (s.fileSize < s.size && !space.view(addr + s.fileSize, s.size - s.fileSize)) return false;
    }
    return space.view(entry + slide, 4, 5).same(at(entry, 4));
}
}
