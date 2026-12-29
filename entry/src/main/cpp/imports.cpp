// SPDX-License-Identifier: GPL-3.0-or-later
#include "layout.h"
#include "macho.h"
#include <cstring>
#include <vector>

namespace orchard {
namespace {
using Bytes = std::span<const uint8_t>;
template<class T> T read(const uint8_t* at)
{
    T result;
    memcpy(&result, at, sizeof result);
    return result;
}

template<size_t N> bool named(Bytes bytes, uint64_t offset, const char (&name)[N])
{
    return offset <= bytes.size() && N <= bytes.size() - offset &&
        !memcmp(bytes.data() + offset, name, N);
}

struct Table {
    uint32_t offset = 0, count = 0;
    bool fits(Bytes file, size_t stride) const
    {
        return count && offset <= file.size() && count <= (file.size() - offset) / stride;
    }
};

struct Imports {
    Table symbols, strings, indirect;
    uint32_t firstUndefined = 0, undefinedCount = 0;
    uint32_t stubs = UINT32_MAX, lazy = UINT32_MAX;
    bool library = false;
};

// Only the layout emitted for this project's tiny three-function tbd is supported.
// No dependency path or symbol is passed to the host's dynamic linker.
bool tables(Bytes file, uint64_t codeEnd, Imports& out)
{
    namespace m = idroid::macho;
    if (file.size() < m::kHeaderSize) return false;
    const auto h = m::parse_header(file.data());
    if (h.magic != m::kMagic64 || h.cputype != m::kCpuTypeArm64 || h.filetype != 2 ||
        !m::commands_in_file(h.sizeofcmds, file.size())) return false;
    const auto* cmds = file.data() + m::kHeaderSize;
    uint32_t cursor = 0;
    for (uint32_t i = 0; i < h.ncmds; ++i) {
        uint32_t kind;
        const auto length = m::command_at(cmds, h.sizeofcmds, cursor, &kind);
        if (!length) return false;
        const auto* c = cmds + cursor;
        cursor += length;
        if (kind == 0xc) { // LC_LOAD_DYLIB
            if (length < 24 || out.library || read<uint32_t>(c + 8) != 24 ||
                !named({c, length}, 24, "@rpath/OrchardTime.dylib")) return false;
            out.library = true;
        } else if (kind == 0x2) { // LC_SYMTAB
            if (length != 24 || out.symbols.count) return false;
            out.symbols = {read<uint32_t>(c + 8), read<uint32_t>(c + 12)};
            out.strings = {read<uint32_t>(c + 16), read<uint32_t>(c + 20)};
        } else if (kind == 0xb) { // LC_DYSYMTAB
            if (length != 80 || out.indirect.count) return false;
            out.firstUndefined = read<uint32_t>(c + 24);
            out.undefinedCount = read<uint32_t>(c + 28);
            out.indirect = {read<uint32_t>(c + 56), read<uint32_t>(c + 60)};
        } else if (kind == 0x19) { // LC_SEGMENT_64
            if (length < 72) return false;
            const auto n = read<uint32_t>(c + 64);
            if (n > (length - 72) / 80) return false;
            for (uint32_t j = 0; j < n; ++j) {
                const auto* s = c + 72 + j * 80;
                const auto size = read<uint64_t>(s + 40);
                const auto offset = read<uint32_t>(s + 48);
                if (s[64] == 8) { // S_SYMBOL_STUBS
                    if (out.stubs != UINT32_MAX || !named({s, 16}, 0, "__stubs") ||
                        !named({s + 16, 16}, 0, "__TEXT") || codeEnd != offset ||
                        size != importCount * 12 || read<uint32_t>(s + 72) != 12) return false;
                    out.stubs = read<uint32_t>(s + 68);
                } else if (s[64] == 7) { // S_LAZY_SYMBOL_POINTERS
                    if (out.lazy != UINT32_MAX || !named({s, 16}, 0, "__la_symbol_ptr") ||
                        !named({s + 16, 16}, 0, "__DATA") || size != importCount * 8) return false;
                    out.lazy = read<uint32_t>(s + 68);
                } else continue;
                if (offset > file.size() || size > file.size() - offset ||
                    read<uint64_t>(s + 32) != 0x100000000ull + offset) return false;
            }
        }
    }
    return out.library && cursor == h.sizeofcmds && out.symbols.fits(file, 16) &&
        out.strings.fits(file, 1) && out.indirect.fits(file, 4) && out.indirect.count >= 2 * importCount &&
        out.firstUndefined <= out.symbols.count && out.undefinedCount == importCount + 1 &&
        out.undefinedCount <= out.symbols.count - out.firstUndefined &&
        out.stubs <= out.indirect.count - importCount && out.lazy <= out.indirect.count - importCount &&
        out.stubs + importCount <= out.lazy;
}

bool resolve(Bytes file, const Imports& t, GuestImport (&slots)[importCount])
{
    const auto strings = file.subspan(t.strings.offset, t.strings.count);
    const auto* indirect = file.data() + t.indirect.offset;
    for (unsigned i = 0; i < importCount; ++i) {
        const auto index = read<uint32_t>(indirect + 4ull * (t.stubs + i));
        if (index != read<uint32_t>(indirect + 4ull * (t.lazy + i)) ||
            index < t.firstUndefined || index - t.firstUndefined >= t.undefinedCount) return false;
        const auto* n = file.data() + t.symbols.offset + index * 16ull;
        // External undefined symbol, no section, first and only library.
        if (n[4] != 1 || n[5] != 0 || n[7] != 1) return false;
        const auto offset = read<uint32_t>(n);
        if (named(strings, offset, "_gettimeofday")) slots[i] = GuestImport::Clock;
        else if (named(strings, offset, "_mach_timebase_info")) slots[i] = GuestImport::Scale;
        else if (named(strings, offset, "_getpid")) slots[i] = GuestImport::Pid;
        else if (named(strings, offset, "_getppid")) slots[i] = GuestImport::Parent;
        else if (named(strings, offset, "_write")) slots[i] = GuestImport::Write;
        else if (named(strings, offset, "_orchard_framebuffer")) slots[i] = GuestImport::Frame;
        else return false;
        for (unsigned j = 0; j < i; ++j) if (slots[j] == slots[i]) return false;
    }
    return true;
}
}

bool bindImports(Bytes file, uint64_t codeEnd, GuestImport (&slots)[importCount])
{
    Imports t;
    return tables(file, codeEnd, t) && resolve(file, t, slots);
}

bool testImportErrors(Bytes file, uint64_t codeEnd)
{
    Imports t;
    GuestImport slots[importCount];
    if (!tables(file, codeEnd, t) || !resolve(file, t, slots)) return false;
    // Negative tests operate on a short-lived data copy of the built-in fixture.
    std::vector<uint8_t> copy(file.begin(), file.end());
    const auto stub = t.indirect.offset + 4ull * t.stubs;
    const auto lazy = t.indirect.offset + 4ull * t.lazy;
    const auto index = read<uint32_t>(copy.data() + stub);
    const auto symbol = t.symbols.offset + 16ull * index;
    const auto name = t.strings.offset + read<uint32_t>(copy.data() + symbol);
    copy[name] = '?';
    if (bindImports(copy, codeEnd, slots)) return false;
    copy[name] = file[name];
    memcpy(copy.data() + stub, &t.symbols.count, 4);
    memcpy(copy.data() + lazy, &t.symbols.count, 4);
    if (bindImports(copy, codeEnd, slots)) return false;
    memcpy(copy.data() + stub, file.data() + stub, 4);
    return !bindImports(copy, codeEnd, slots) && !bindImports(file, codeEnd + 4, slots);
}
} // namespace orchard
