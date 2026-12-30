// SPDX-License-Identifier: GPL-3.0-or-later
#include "lazy.h"
#include "resolver.h"
#include "vm.h"
#include <array>

extern "C" const uint8_t dynamic_image[], dynamic_image_end[], orchard_dynamic_main[];
extern "C" volatile uintptr_t orchard_dynamic_got[], orchard_lazy_table[];
extern "C" void orchard_lazy_bind();

namespace orchard::runtime {
namespace {
using namespace idroid::vm;
constexpr std::string_view systemLibrary = "/usr/lib/libSystem.B.dylib";
constexpr std::string_view kernel = "/usr/lib/system/libsystem_kernel.dylib";

struct Record {
    size_t streamOffset = 0;
    uint64_t address = 0;
    std::string_view name;
};

// The ld64.lld 15 stream for this fixed guest uses pointer binds, immediate
// library ordinals and segment + ULEB offsets (mach-o/loader.h). Each lazy
// program is separately terminated and has an independent initial state.
bool record(const Image& image, Bytes stream, size_t& pos, Record& out)
{
    unsigned ordinal = 0;
    bool bound = false;
    out.streamOffset = pos;
    while (pos < stream.size) {
        uint8_t op = stream.data[pos++];
        unsigned arg = op & 15;
        if (!op) return bound;
        if (bound) return false;
        switch (op & 0xf0) {
            case 0x10:
                if (ordinal || arg != 1) return false;
                ordinal = arg;
                break;
            case 0x40:
                if (arg || !out.name.empty()) return false;
                out.name = stream.string(pos);
                if (out.name.empty()) return false;
                pos += out.name.size() + 1;
                break;
            case 0x50:
                if (arg != 1) return false;
                break;
            case 0x70: {
                uint64_t offset = 0;
                if (out.address || arg >= image.segments.size() || !number(stream, pos, offset)) return false;
                const auto& seg = image.segments[arg];
                if (seg.prot != 3 || seg.fileSize < 8 || offset > seg.fileSize - 8 || offset % 8) return false;
                out.address = seg.address + offset;
                break;
            }
            case 0x90:
                if (arg || !ordinal || !out.address || out.name.empty()) return false;
                bound = true;
                break;
            default: return false;
        }
    }
    return false;
}

bool onlyPadding(Bytes b, size_t at)
{
    if (at > b.size) return false;
    while (at < b.size) if (b.data[at++]) return false;
    return true;
}

struct Plan {
    Record got, lazy[helloImports];
    bool decode(const Image& image) {
        if (!image.binds || !image.lazyBinds || !image.rebases || image.libraries.size() != 1 ||
            image.libraries[0].path != systemLibrary || image.linker != "/usr/lib/dyld" ||
            image.entry != kGuestLo + kPage || image.segments.size() != 5) return false;
        size_t pos = 0;
        if (!record(image, image.binds, pos, got) || !onlyPadding(image.binds, pos) ||
            got.address != image.entry + kPage || got.name != "dyld_stub_binder") return false;
        pos = 0;
        for (size_t i = 0; i < helloImports; ++i) {
            if (!record(image, image.lazyBinds, pos, lazy[i]) ||
                lazy[i].address != image.entry + 2 * kPage + i * 8) return false;
        }
        if (!onlyPadding(image.lazyBinds, pos) || lazy[0].name != "_getpid" || lazy[1].name != "_write")
            return false;
        // REBASE_TYPE_POINTER, SET_SEGMENT_AND_OFFSET_ULEB, DO_REBASE_IMM_TIMES, DONE.
        auto b = image.rebases;
        if (b.size < 5 || b.data[0] != 0x11 || b.data[1] != 0x23) return false;
        uint64_t offset;
        pos = 2;
        return number(b, pos, offset) && offset == 0 && b.contains(pos, 2) &&
            b.data[pos] == (0x50 | helloImports) && onlyPadding(b, pos + 1) &&
            image.segments[3].address == lazy[0].address;
    }
};

bool rejectMalformed(const Image& image)
{
    auto sample = image;
    sample.lazyBinds = image.lazyBinds.slice(0, 4);
    if (Plan{}.decode(sample)) return false;
    sample = image;
    sample.binds = {};
    if (Plan{}.decode(sample)) return false;
    sample = image;
    sample.libraries[0].path = "/wrong/library";
    if (Plan{}.decode(sample)) return false;
    sample = image;
    sample.rebases = image.rebases.slice(0, 3);
    return !Plan{}.decode(sample);
}
}

bool LazyGuest::prepare(const RuntimeRoot& directory, GuestLaunch& launch, LazyCheck& check)
{
    check.present = true;
    const auto entry = reinterpret_cast<uintptr_t>(orchard_dynamic_main);
    auto size = reinterpret_cast<uintptr_t>(dynamic_image_end) - reinterpret_cast<uintptr_t>(dynamic_image);
    Image image;
    Plan plan;
    if (!image.parse({dynamic_image, size}) || image.type != 2 || image.subtype || !plan.decode(image) ||
        !image.at(image.entry, kPage).same({orchard_dynamic_main, kPage}) ||
        entry + kPage != reinterpret_cast<uintptr_t>(orchard_dynamic_got) ||
        entry + 2 * kPage != reinterpret_cast<uintptr_t>(orchard_lazy_table)) return false;
    check.metadata = true;
    check.invalid = rejectMalformed(image);
    Resolver resolver(cache);
    if (!check.invalid || !cache.load(directory) || !resolver.load(image)) return false;
    auto comesFrom = [&](const Record& item, std::string_view provider, Symbol& symbol) {
        return resolver.lookup(systemLibrary, item.name, symbol) == Match::Found &&
            symbol.depth && !symbol.resolver && symbol.provider == cache.lookup(provider) &&
            cache.memory.view(symbol.address, 4, 5);
    };
    Symbol binder, symbols[helloImports];
    if (!comesFrom(plan.got, "/usr/lib/system/libdyld.dylib", binder)) return false;
    for (unsigned i = 0; i < helloImports; ++i) {
        auto& ref = plan.lazy[i];
        if (!comesFrom(ref, kernel, symbols[i])) return false;
        const auto helper = image.at(ref.address, 8).u64(0);
        if (helper < image.entry || helper > image.entry + kPage - 12 || (helper & 3) ||
            image.at(helper + 8, 4).u32(0) != ref.streamOffset) return false;
        helpers[i] = entry + (helper - image.entry);
        launch.offsets[i] = ref.streamOffset;
        launch.imports[i] = ref.name == "_getpid" ? GuestImport::Pid : GuestImport::Write;
    }
    auto lib = resolver.libraries().find(symbols[0].provider);
    if (lib == resolver.libraries().end() ||
        !functions.bind(cache.memory, lib->second, symbols[0].address, symbols[1].address)) return false;
    launch.functions = &functions;
    check.providers = true;
    // The only executable endpoints are static, hidden symbols of this HAP.
    // Each child's first call goes through its own COW lazy pointer table.
    orchard_dynamic_got[0] = reinterpret_cast<uintptr_t>(&orchard_lazy_bind);
    for (unsigned i = 0; i < helloImports; ++i) orchard_lazy_table[i] = helpers[i];
    launch.lazy = active = true;
    return true;
}

bool LazyGuest::unchanged() const
{
    return active && orchard_dynamic_got[0] == reinterpret_cast<uintptr_t>(&orchard_lazy_bind) &&
        orchard_lazy_table[0] == helpers[0] && orchard_lazy_table[1] == helpers[1];
}

LazyGuest::~LazyGuest()
{
    if (!active) return;
    orchard_dynamic_got[0] = 0;
    for (unsigned i = 0; i < helloImports; ++i) orchard_lazy_table[i] = 0;
}
}
