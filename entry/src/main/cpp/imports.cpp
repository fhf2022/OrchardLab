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
    Table symbols, strings, indirect, literals;
    uint32_t firstUndefined = 0, undefinedCount = 0;
    uint32_t stubs = UINT32_MAX, lazy = UINT32_MAX;
    unsigned libraries = 0;
    uint8_t services = 0, drawing = 0;
};

constexpr char drawingName[] = "@rpath/OrchardDraw.dylib";
constexpr char drawingSymbol[] = "_orchard_draw";

// Support only the two dependencies emitted for our own sample.
// No dependency path or symbol is passed to the host's dynamic linker.
bool tables(Bytes file, uint64_t codeEnd, Imports& out, unsigned count = importCount)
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
            if (length < 24 || out.libraries >= 2 || read<uint32_t>(c + 8) != 24) return false;
            const auto ordinal = static_cast<uint8_t>(++out.libraries);
            if (named({c, length}, 24, "@rpath/OrchardTime.dylib")) out.services = ordinal;
            else if (named({c, length}, 24, drawingName)) out.drawing = ordinal;
            else return false;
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
                if (s[64] == 2) { // S_CSTRING_LITERALS
                    if (out.literals.count || !size || size > 256 || !named({s, 16}, 0, "__cstring") ||
                        !named({s + 16, 16}, 0, "__TEXT")) return false;
                    out.literals = {offset, static_cast<uint32_t>(size)};
                } else if (s[64] == 8) { // S_SYMBOL_STUBS
                    if (out.stubs != UINT32_MAX || !named({s, 16}, 0, "__stubs") ||
                        !named({s + 16, 16}, 0, "__TEXT") || codeEnd != offset ||
                        size != count * 12 || read<uint32_t>(s + 72) != 12) return false;
                    out.stubs = read<uint32_t>(s + 68);
                } else if (s[64] == 7) { // S_LAZY_SYMBOL_POINTERS
                    if (out.lazy != UINT32_MAX || !named({s, 16}, 0, "__la_symbol_ptr") ||
                        !named({s + 16, 16}, 0, "__DATA") || size != count * 8) return false;
                    out.lazy = read<uint32_t>(s + 68);
                } else continue;
                if (offset > file.size() || size > file.size() - offset ||
                    read<uint64_t>(s + 32) != 0x100000000ull + offset) return false;
            }
        }
    }
    const bool dependencies = count == importCount ? out.services && out.drawing :
        count == helloImports && out.services && out.libraries == 1 && out.literals.count;
    return dependencies && cursor == h.sizeofcmds && out.symbols.fits(file, 16) &&
        out.strings.fits(file, 1) && out.indirect.fits(file, 4) && out.indirect.count >= 2 * count &&
        out.firstUndefined <= out.symbols.count && out.undefinedCount == count + 1 &&
        out.undefinedCount <= out.symbols.count - out.firstUndefined &&
        out.stubs <= out.indirect.count - count && out.lazy <= out.indirect.count - count &&
        out.stubs + count <= out.lazy;
}

bool resolve(Bytes file, const Imports& t, std::span<GuestImport> slots)
{
    const auto strings = file.subspan(t.strings.offset, t.strings.count);
    const auto* indirect = file.data() + t.indirect.offset;
    for (unsigned i = 0; i < slots.size(); ++i) {
        const auto index = read<uint32_t>(indirect + 4ull * (t.stubs + i));
        if (index != read<uint32_t>(indirect + 4ull * (t.lazy + i)) ||
            index < t.firstUndefined || index - t.firstUndefined >= t.undefinedCount) return false;
        const auto* n = file.data() + t.symbols.offset + index * 16ull;
        // Each external symbol must belong to the named library at its ordinal.
        if (n[4] != 1 || n[5] != 0) return false;
        const auto offset = read<uint32_t>(n);
        const bool drawing = named(strings, offset, drawingSymbol);
        if (n[7] != (drawing ? t.drawing : t.services)) return false;
        if (drawing) slots[i] = GuestImport::Draw;
        else if (named(strings, offset, "_gettimeofday")) slots[i] = GuestImport::Clock;
        else if (named(strings, offset, "_mach_timebase_info")) slots[i] = GuestImport::Scale;
        else if (named(strings, offset, "_getpid")) slots[i] = GuestImport::Pid;
        else if (named(strings, offset, "_getppid")) slots[i] = GuestImport::Parent;
        else if (named(strings, offset, "_write")) slots[i] = GuestImport::Write;
        else if (named(strings, offset, "_orchard_framebuffer")) slots[i] = GuestImport::Frame;
        else return false;
        if (slots.size() == helloImports && slots[i] != GuestImport::Pid && slots[i] != GuestImport::Write)
            return false;
        for (unsigned j = 0; j < i; ++j) if (slots[j] == slots[i]) return false;
    }
    return true;
}

struct Drawing {
    uint32_t name = 0;
    Table text, exports, symbols, strings;
};

// Only a single regular, non-reexported symbol is expected. Validate the
// one-edge dyld export trie and its variable-length section address.
bool exported(Bytes trie, uint32_t address)
{
    constexpr size_t child = 2 + sizeof(drawingSymbol);
    if (trie.size() < child + 5 || trie[0] || trie[1] != 1 || !named(trie, 2, drawingSymbol) ||
        trie[child] != child + 1) return false;
    size_t pos = child + 1;
    const size_t terminal = trie[pos++];
    if (terminal < 2 || terminal > 6 || terminal >= trie.size() - pos || trie[pos]) return false;
    const size_t end = pos + terminal;
    ++pos; // flags = EXPORT_SYMBOL_FLAGS_KIND_REGULAR
    uint64_t value = 0;
    for (unsigned shift = 0; pos < end; shift += 7) {
        const uint8_t b = trie[pos++];
        value |= static_cast<uint64_t>(b & 127) << shift;
        if (!(b & 128)) return pos == end && !trie[pos] && value == address;
    }
    return false;
}

bool validateDrawing(Bytes file, Drawing& out)
{
    namespace m = idroid::macho;
    if (file.size() < m::kHeaderSize) return false;
    const auto h = m::parse_header(file.data());
    if (h.magic != m::kMagic64 || h.cputype != m::kCpuTypeArm64 || h.filetype != 6 ||
        !m::commands_in_file(h.sizeofcmds, file.size())) return false;
    const auto* commands = file.data() + m::kHeaderSize;
    uint32_t cursor = 0;
    uint64_t linkEdit = 0, end = 0;
    bool ios = false;
    for (uint32_t i = 0; i < h.ncmds; ++i) {
        uint32_t kind = 0;
        const auto length = m::command_at(commands, h.sizeofcmds, cursor, &kind);
        if (!length) return false;
        const auto* c = commands + cursor;
        cursor += length;
        if (kind == 0x19) { // LC_SEGMENT_64
            if (length < 72) return false;
            const auto addr = read<uint64_t>(c + 24), size = read<uint64_t>(c + 32);
            if (!size || addr != end || size > file.size() - end ||
                read<uint64_t>(c + 40) != addr || read<uint64_t>(c + 48) != size ||
                (read<uint32_t>(c + 60) & 2)) return false;
            end += size;
            if (!addr) {
                if (!named({c, length}, 8, "__TEXT") || length != 152 || read<uint32_t>(c + 64) != 1) return false;
                const auto* s = c + 72;
                const auto bytes = read<uint64_t>(s + 40);
                const auto offset = read<uint32_t>(s + 48);
                if (!named({s, 16}, 0, "__text") || !named({s + 16, 16}, 0, "__TEXT") ||
                    offset < m::kHeaderSize + h.sizeofcmds || offset % 4 || offset >= size ||
                    read<uint64_t>(s + 32) != offset || !bytes || bytes % 4 || bytes > size - offset ||
                    read<uint32_t>(s + 60)) return false;
                out.text = {offset, static_cast<uint32_t>(bytes)};
            } else {
                if (linkEdit || !named({c, length}, 8, "__LINKEDIT") || read<uint32_t>(c + 64)) return false;
                linkEdit = addr;
            }
        } else if (kind == 0xd) { // LC_ID_DYLIB
            if (out.name || length < 24 || read<uint32_t>(c + 8) != 24 ||
                !named({c, length}, 24, drawingName)) return false;
            out.name = static_cast<uint32_t>(c + 24 - file.data());
        } else if (kind == 0x80000022) { // LC_DYLD_INFO_ONLY, no binds or rebases
            if (length != 48 || out.exports.count) return false;
            for (unsigned j = 8; j < 40; j += 4) if (read<uint32_t>(c + j)) return false;
            out.exports = {read<uint32_t>(c + 40), read<uint32_t>(c + 44)};
        } else if (kind == 2) {
            if (length != 24 || out.symbols.count) return false;
            out.symbols = {read<uint32_t>(c + 8), read<uint32_t>(c + 12)};
            out.strings = {read<uint32_t>(c + 16), read<uint32_t>(c + 20)};
        } else if (kind == 0x32) {
            ios = length >= 24 && read<uint32_t>(c + 8) == 2;
        } else if (kind == m::kEncryptionInfo64) {
            if (length < 24 || read<uint32_t>(c + 16)) return false;
        } else if (kind != 0xb && kind != 0x1b && kind != 0x26 && kind != 0x29) {
            return false;
        }
    }
    if (!ios || cursor != h.sizeofcmds || !out.name || !linkEdit || end != file.size() ||
        out.symbols.count != 1 || out.symbols.offset < linkEdit || !out.symbols.fits(file, 16) ||
        out.strings.offset < linkEdit || !out.strings.fits(file, 1) ||
        out.exports.offset < linkEdit || !out.exports.fits(file, 1)) return false;
    const auto* symbol = file.data() + out.symbols.offset;
    return symbol[4] == 0xf && symbol[5] == 1 && read<uint64_t>(symbol + 8) == out.text.offset &&
        named(file.subspan(out.strings.offset, out.strings.count), read<uint32_t>(symbol), drawingSymbol) &&
        exported(file.subspan(out.exports.offset, out.exports.count), out.text.offset);
}
}

extern "C" const uint8_t orchard_draw_end[];
size_t verifyDrawingLibrary(Bytes file, bool testErrors)
{
    Drawing parsed;
    if (!validateDrawing(file, parsed)) return 0;
    const auto* entry = reinterpret_cast<const uint8_t*>(&orchard_draw);
    if (!matchesNative(file.subspan(parsed.text.offset, parsed.text.count), entry,
                       orchard_draw_end, reinterpret_cast<uintptr_t>(entry))) return 0;
    if (testErrors) {
        std::vector<uint8_t> copy(file.begin(), file.end());
        for (auto at : {parsed.name, parsed.exports.offset + 2, parsed.symbols.offset + 8}) {
            Drawing invalid;
            copy[at] ^= 1;
            if (validateDrawing(copy, invalid)) return 0;
            copy[at] = file[at];
        }
        Drawing truncated;
        if (validateDrawing(file.first(file.size() - 1), truncated)) return 0;
    }
    return parsed.text.count;
}

extern "C" const uint8_t hello_strings[], hello_strings_end[];
bool bindHello(Bytes file, uint64_t codeStart, uint64_t codeEnd, GuestImport (&slots)[importCount])
{
    Imports t;
    if (!tables(file, codeEnd, t, helloImports) ||
        !resolve(file, t, {slots, helloImports}) || t.literals.offset < codeEnd + helloImports * 12) return false;
    const auto literals = reinterpret_cast<uintptr_t>(hello_strings);
    const auto entry = reinterpret_cast<uintptr_t>(&orchard_hello_main);
    if (literals <= entry || literals - entry != t.literals.offset - codeStart ||
        (entry & 4095) != (codeStart & 4095)) return false;
    return matchesNative(file.subspan(t.literals.offset, t.literals.count), hello_strings, hello_strings_end, literals);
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
    copy[symbol + 7] = file[symbol + 7] == t.drawing ? t.services : t.drawing;
    if (bindImports(copy, codeEnd, slots)) return false;
    copy[symbol + 7] = file[symbol + 7];
    memcpy(copy.data() + stub, &t.symbols.count, 4);
    memcpy(copy.data() + lazy, &t.symbols.count, 4);
    if (bindImports(copy, codeEnd, slots)) return false;
    memcpy(copy.data() + stub, file.data() + stub, 4);
    return !bindImports(copy, codeEnd, slots) && !bindImports(file, codeEnd + 4, slots);
}
} // namespace orchard
