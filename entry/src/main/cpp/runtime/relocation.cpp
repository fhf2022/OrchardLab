// SPDX-License-Identifier: GPL-3.0-or-later
#include "relocation.h"
#include "vm.h"
#include <sys/mman.h>
#include <algorithm>
#include <array>

namespace orchard::runtime {
using namespace idroid::vm;
namespace {
// arm64e ABI, Clang Pointer Authentication documentation. The pinned launch
// set declares IA and DA fixups only. The CPU manages the process keys.
// Authenticate each local result before accepting the new private page.
bool protect(uint64_t address, uint64_t target, unsigned key, bool useAddress, uint16_t diversity,
             uint64_t& result, Relocations& stats)
{
    if (address >= kAllocHint || target < kGuestLo || target >= kAllocHint) return false;
    const uint64_t discriminator = useAddress ? address | (uint64_t(diversity) << 48) : diversity;
    uint64_t word = target;
    uint64_t verified;
    if (key == 0) {
        asm volatile("pacia %0, %1" : "+r"(word) : "r"(discriminator));
        verified = word;
        asm volatile("autia %0, %1" : "+r"(verified) : "r"(discriminator));
        stats.signedCode |= word != target;
    } else if (key == 2) {
        asm volatile("pacda %0, %1" : "+r"(word) : "r"(discriminator));
        verified = word;
        asm volatile("autda %0, %1" : "+r"(verified) : "r"(discriminator));
        stats.signedData |= word != target;
    } else {
        return false;
    }
    if (verified != target) return false;
    ++stats.authenticated;
    result = word;
    return true;
}

// Modify a scratch page, then publish it into a previously owned MAP_PRIVATE
// data mapping. Any error discards the session. No executable page is writable.
struct Page {
    std::array<uint8_t, kPage> bytes;
    uint64_t address;
    bool load(const Space& space, uint64_t location) {
        address = location & ~(kPage - 1);
        auto raw = space.view(address, kPage);
        if (!raw || space.view(address, kPage, 5)) return false;
        memcpy(bytes.data(), raw.data, kPage);
        return true;
    }
    uint64_t get(uint64_t offset) const {
        uint64_t result;
        memcpy(&result, bytes.data() + offset, 8);
        return result;
    }
    void put(uint64_t offset, uint64_t value) { memcpy(bytes.data() + offset, &value, 8); }
    bool publish() const {
        auto data = reinterpret_cast<void*>(address);
        if (mprotect(data, kPage, PROT_READ | PROT_WRITE)) return false;
        memcpy(data, bytes.data(), kPage);
        return !mprotect(data, kPage, PROT_READ) && !memcmp(data, bytes.data(), kPage);
    }
};
}

bool Relocations::apply(const Cache& cache, const Space& staged, const Image& image, uint64_t slide,
                        const Chains& chains, const Resolution& bindings)
{
    if (bindings.symbols.size() != chains.imports.size() || slide >= kSharedRegionBase) return false;
    Page page;
    uint64_t previous = 0;
    for (const auto& site : chains.sites) {
        if (site.location >= kSharedRegionBase - slide || !image.contains(site.location, 3)) return false;
        auto location = site.location + slide;
        const auto offset = location & (kPage - 1);
        if (offset > kPage - 8 || location < previous + 8) return false;
        if (!previous || location - offset != page.address) {
            if (previous && !page.publish()) return false;
            if (!page.load(staged, location)) return false;
        }
        if (page.get(offset) != site.raw) return false;
        previous = location;
        uint64_t value;
        if (site.bind) {
            if (site.target >= bindings.symbols.size() || site.addend || chains.imports[site.target].addend)
                return false;
            const auto& symbol = bindings.symbols[site.target];
            // Keep a valid stub target for a resolver symbol. Its final
            // implementation is only knowable after running the guest resolver.
            value = symbol.address;
            if (symbol.resolver) ++deferred;
            if (!cache.memory.view(value, 1)) return false;
        } else {
            if (site.target >= kSharedRegionBase - slide) return false;
            value = site.target + slide;
            if (!staged.view(value, 1)) return false;
        }
        if (site.authenticated) {
            auto raw = site.raw;
            if (!protect(location, value, (raw >> 49) & 3, (raw >> 48) & 1,
                         (raw >> 32) & 0xffff, value, *this)) return false;
        } else if (!site.bind) {
            value |= ((site.raw >> 43) & 255) << 56;
        }
        page.put(offset, value);
        ++updated;
    }
    return previous && page.publish();
}

bool Relocations::matchesStub(const Site& site, const Symbol& symbol, uint64_t actual)
{
    if (!site.bind || !symbol.resolver || !symbol.address || site.addend) return false;
    uint64_t wanted = symbol.address;
    Relocations check;
    const auto raw = site.raw;
    if (site.authenticated && !protect(site.location, wanted, (raw >> 49) & 3, (raw >> 48) & 1,
        (raw >> 32) & 0xffff, wanted, check)) return false;
    return actual == wanted;
}

bool Relocations::cachePage(const Cache& cache, uint64_t address, uint16_t start)
{
    Page page;
    if ((address | start) % 8 || address % kPage || !page.load(cache.memory, address)) return false;
    uint32_t offset = start;
    for (;;) {
        if (offset > kPage - 8) return false;
        auto value = page.get(offset);
        uint64_t target = kSharedRegionBase + (value & ((1ull << 34) - 1));
        if (target >= cache.dynamic || !cache.memory.view(target, 1)) return false;
        if (value >> 63) {
            unsigned key = (value >> 51) & 1 ? 2 : 0;
            if (!protect(address + offset, target, key, (value >> 50) & 1,
                         (value >> 34) & 0xffff, target, *this)) return false;
        } else {
            target |= ((value >> 34) & 255) << 56;
        }
        page.put(offset, target);
        ++updated;
        const auto next = (value >> 52) & 2047;
        if (!next) break;
        offset += next * 8;
    }
    return page.publish();
}
}
