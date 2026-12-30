// SPDX-License-Identifier: GPL-3.0-or-later
#include "startup_bus.h"
#include "commpage.h"
#include "ipc.h"

namespace orchard::runtime {
using namespace idroid::vm;
StartupBus::StartupBus(const Boot& boot, const Cache& cache, Slides& slides) : boot(boot), cache(cache), slides(slides), loader(boot.pc - boot.loader.image.entry)
{
    // Fields used by the early clock request. The interpreted counter
    // already has the 24 MHz guest frequency and needs no offset.
    comm[0x25] = 14;
    comm[0x90] = 1;
    // All three spans are immutable throughout this interpreter session.
    // Resolve them once, retaining the checked Mach-O segment limits.
    for (const auto& s : boot.loader.image.segments)
        if (s.prot == 5 && !s.address) diskText = boot.memory.view(loader, s.size, 5);
    for (const auto& s : boot.inCache.segments)
        if (s.prot == 5 && s.address == cache.dyld) cacheText = cache.memory.view(cache.dyld, s.size, 5);
    for (const auto& s : boot.program.image.segments)
        if (s.prot == 1 && boot.program.image.fixups &&
            s.contains(boot.program.image.base + (boot.program.image.fixups.data - boot.program.data.data()), 1))
            programLinkedit = boot.memory.view(s.address, s.size, 1);
}

bool StartupBus::enableHelper()
{
    constexpr auto name = "/usr/lib/system/libdyld.dylib";
    const auto address = cache.lookup(name);
    if (!restarted || !sealing || !address || !helper.fromCache(cache.memory, address) ||
        helper.installName != name || !helper.apiSlot || !helper.helperSlot) return false;
    for (const auto& s : helper.segments)
        if (s.prot == 5 && s.address == address) helperText = cache.memory.view(address, s.size, 5);
    constexpr auto library = "/usr/lib/libSystem.B.dylib";
    return helperText && system.fromCache(cache.memory, cache.lookup(library)) &&
        system.installName == library && system.initializer && system.contains(system.initializer, 5);
}

Bytes StartupBus::fetch(uint64_t address) const
{
    if (imageInfo && address >= kSharedRegionBase) {
        auto op = cacheText.slice(address - cache.dyld, 4);
        if (!op && helperText) {
            op = helperText.slice(address - helper.base, 4);
            if (op) ++helperFetches;
        }
        if (!op && (system.initializer == address || (allowSystem && system.contains(address, 5))))
            op = cache.memory.view(address, 4, 5);
        if (!op && allowSystem) {
            for (auto range : cache.stubs) {
                op = range.slice(address - uintptr_t(range.data), 4);
                if (op) { ++stubFetches; break; }
            }
        }
        return op;
    }
    if (restarted || address < loader) return {};
    return diskText.slice(address - loader, 4);
}

bool StartupBus::allowed(uint64_t page, unsigned bit) const
{
    if (removed.contains(page)) return false;
    auto p = permissions.find(page);
    return p == permissions.end() || (p->second & bit);
}

// Guest-only anonymous pages. No host VM calls, no executable or fixed mappings.
bool StartupBus::allocate(uint64_t* x, bool map)
{
    const auto flags = map ? x[4] : x[3], mask = map ? x[3] : 0, prot = map ? x[5] : 3;
    if (x[0] != idroid::ipc::kTaskName || (flags & ~0xff000000ull) != 1 ||
        mask >= heapLimit - kAllocHint || (mask & (mask + 1)) || (prot & ~3ull) || !x[2]) return false;
    const auto base = (next + mask) & ~mask;
    if (base >= heapLimit || x[2] > heapLimit - base) return false;
    const auto end = (base + x[2] + kPage - 1) & ~(kPage - 1);
    if (data.size() + (end - base) / kPage >= maxPages || !write(x[1], &base, sizeof base)) return false;
    for (auto page = base; page < end; page += kPage) {
        data.try_emplace(page);
        permissions[page] = prot;
    }
    next = end;
    ++allocations;
    x[0] = 0;
    return true;
}

bool StartupBus::release(uint64_t* x)
{
    if (x[0] != idroid::ipc::kTaskName || x[1] < kAllocHint || x[1] >= next ||
        !x[2] || x[2] > next - x[1]) return false;
    const auto begin = x[1] & ~(kPage - 1);
    const auto end = (x[1] + x[2] + kPage - 1) & ~(kPage - 1);
    for (auto page = begin; page < end; page += kPage)
        if (!data.contains(page)) return false;
    for (auto page = begin; page < end; page += kPage) {
        data.erase(page);
        permissions.erase(page);
    }
    ++releases;
    x[0] = 0;
    return true;
}

// The comparison loader retains a separate read-only reference. Remove
// only exact dyld segments from the interpreter's guest address space.
bool StartupBus::retire(uint64_t address, uint64_t length)
{
    if (!retiring || !restarted || !length || address < loader) return false;
    for (const auto& segment : boot.loader.image.segments) {
        if (segment.address != address - loader || segment.size != length) continue;
        for (auto page = address; page < address + length; page += kPage)
            if (removed.contains(page)) return false;
        for (auto page = address; page < address + length; page += kPage) {
            removed.insert(page);
            data.erase(page);
            permissions.erase(page);
        }
        ++retired;
        return true;
    }
    return false;
}

bool StartupBus::cacheData(uint64_t page) const
{
    return queries && page >= kSharedRegionBase && page < cache.dynamic &&
        cache.memory.privateDataPage(page);
}

// The interpreter changes only the protection map of private guest data.
bool StartupBus::protect(uint64_t* x)
{
    if (x[0] != idroid::ipc::kTaskName || !x[2] || x[1] >= heapLimit ||
        x[2] > heapLimit - x[1] || (x[4] & ~0x13ull) || x[3] != 0) return false;
    // A full cache data mapping may exceed the private heap budget.
    // Permission metadata alone never allocates any pages of its content.
    if (x[2] > heapLimit - kAllocHint) {
        const auto& ranges = cache.memory.regions();
        if (!queries || std::none_of(ranges.begin(), ranges.end(), [&](const Region& region) {
            return region.start == x[1] && region.end - region.start == x[2] && region.maximum == 3;
        })) return false;
    }
    const auto begin = x[1] & ~(kPage - 1);
    const auto end = (x[1] + x[2] + kPage - 1) & ~(kPage - 1);
    for (auto page = begin; page < end; page += kPage)
        if (removed.contains(page) || (!boot.memory.view(page, kPage, 3) && !cacheData(page) &&
            !(page >= kAllocHint && data.contains(page)))) return false;
    for (auto page = begin; page < end; page += kPage)
        permissions[page] = x[4] & 3;
    protectedCount += (end - begin) / kPage;
    x[0] = 0;
    return true;
}

bool StartupBus::read(uint64_t addr, void* out, size_t length)
{
    if (auto source = programLinkedit.slice(addr - uintptr_t(programLinkedit.data), length)) {
        last = addr;
        memcpy(out, source.data, length);
        return true;
    }
    auto dst = static_cast<uint8_t*>(out);
    while (length) {
        last = addr;
        const auto page = addr & ~(kPage - 1), offset = addr - page;
        const auto n = std::min<size_t>(length, kPage - offset);
        auto it = data.find(page);
        if (!allowed(page, 1)) return false;
        if (page == kCommpage || page == kCommpageRo) {
            memcpy(dst, comm.data() + offset, n);
        } else if (it != data.end()) {
            memcpy(dst, it->second.data() + offset, n);
        } else {
            auto bytes = boot.memory.view(addr, n);
            if (!bytes && queries) {
                bytes = cache.memory.view(addr, n);
                if (bytes) {
                    if (page != cache.dynamic && !slides.ensure(page)) return false;
                    ++cacheReads;
                    dynamicRead |= page == cache.dynamic;
                    loaderRead |= addr >= cache.dyld && addr < cache.dyld + kPage;
                }
            }
            if (!bytes && addr >= kAllocHint) {
                const auto it = std::find_if(views.begin(), views.end(),
                    [&](const View& f) { return addr >= f.base && addr < f.end; });
                if (it == views.end()) return false;
                const auto offset = addr - it->base;
                const auto used = offset >= it->bytes.size ? 0 : std::min(n, it->bytes.size - offset);
                if (used) memcpy(dst, it->bytes.data + offset, used);
                if (used < n) memset(dst + used, 0, n - used);
                ++fileReads;
            } else {
                if (!bytes) return false;
                memcpy(dst, bytes.data, n);
            }
        }
        if (addr >= boot.sp && addr < boot.sp + 72) stackRead = true;
        length -= n;
        dst += n;
        addr += n;
    }
    return true;
}

bool StartupBus::write(uint64_t addr, const void* input, size_t length)
{
    auto src = static_cast<const uint8_t*>(input);
    while (length) {
        last = addr;
        const auto page = addr & ~(kPage - 1), offset = addr - page;
        const auto n = std::min<size_t>(length, kPage - offset);
        auto it = data.find(page);
        if (!allowed(page, 2)) return false;
        if (page >= kSharedRegionBase && page < kAllocHint && !cacheData(page)) return false;
        if (it == data.end()) {
            auto raw = boot.memory.view(page, kPage, 3);
            if (!raw && cacheData(page)) {
                if (!slides.ensure(page)) return false;
                raw = cache.memory.view(page, kPage, permissions.contains(page) ? 1 : 3);
                if (raw) ++cachePages;
            }
            if (!raw || data.size() >= maxPages) return false;
            it = data.try_emplace(page).first;
            memcpy(it->second.data(), raw.data, kPage);
        }
        memcpy(it->second.data() + offset, src, n);
        ++stores;
        length -= n;
        src += n;
        addr += n;
    }
    return true;
}

bool StartupBus::pointer(uint64_t address) const
{
    if (removed.contains(address & ~(kPage - 1))) return false;
    if (address >= kAllocHint)
        for (const auto& f : views) if (address >= f.base && address < f.end) return true;
    return address == 0 || boot.memory.view(address, 1) || (queries && cache.memory.view(address, 1)) ||
        (address >= kAllocHint && data.contains(address & ~(kPage - 1)));
}

bool StartupBus::systemRegister(uint32_t op, uint64_t& value)
{
    last = op;
    switch (op) {
        case 0xde83: value = tsd; return true; // TPIDRRO_EL0
        case 0xdf00: value = idroid::commpage::kFrequency; return true;
        case 0xdf01: case 0xdf02: case 0xdf06:
            ++clocks;
            value = idroid::commpage::absolute_time();
            return true;
        default: return false;
    }
}

bool StartupBus::confirmRetired()
{
    if (!guarded || retired != boot.loader.image.segments.size() || !removed.size()) return false;
    uint8_t value = 0;
    for (auto page : removed) {
        uint64_t protectArgs[]{idroid::ipc::kTaskName, page, kPage, 0, 3};
        if (pointer(page) || fetch(page) || read(page, &value, 1) ||
            write(page, &value, 1) || protect(protectArgs)) return false;
    }
    return !retire(loader, boot.loader.image.segments.front().size) &&
        !retire(boot.program.image.base, kPage) && fetch(cache.entry) &&
        read(boot.program.image.base, &value, 1);
}
}
