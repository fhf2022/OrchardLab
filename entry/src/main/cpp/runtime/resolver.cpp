// SPDX-License-Identifier: GPL-3.0-or-later
#include "resolver.h"

namespace orchard::runtime {
bool Resolver::load(const Image& root)
{
    std::vector<const Image*> queue{&root};
    for (size_t i = 0; i < queue.size(); ++i) {
        for (const auto& dep : queue[i]->libraries) {
            if (++edges > 65536) return false;
            const auto addr = cache.lookup(dep.path);
            if (!addr) {
                if (!dep.weak) return false;
                ++missingWeak;
                continue;
            }
            auto [p, inserted] = loaded.try_emplace(addr);
            if (!inserted) continue;
            auto& image = p->second;
            if (!image.fromCache(cache.memory, addr) || image.type != 6 ||
                cache.lookup(image.installName) != addr) return false;
            queue.push_back(&image);
        }
    }
    return true;
}

Match Resolver::lookup(std::string_view library, std::string_view name, Symbol& out) const
{
    Search search{};
    out = {};
    return find(cache.lookup(library), name, search, 0, out);
}

Match Resolver::find(uint64_t address, std::string_view name, Search& search, unsigned depth, Symbol& out) const
{
    if (depth >= search.path.size() || !search.budget) return Match::Malformed;
    --search.budget;
    auto loadedImage = loaded.find(address);
    if (loadedImage == loaded.end()) return Match::Missing;
    auto pair = std::make_pair(address, name);
    for (unsigned i = 0; i < depth; ++i)
        if (search.path[i] == pair) return Match::Missing;
    search.path[depth] = pair;
    const Image& image = loadedImage->second;
    Bytes value;
    auto result = terminal(image.exports, name, value);
    if (result == Match::Malformed) return result;
    if (result == Match::Missing) {
        for (auto& dep : image.libraries) {
            if (!dep.reexport) continue;
            auto next = find(cache.lookup(dep.path), name, search, depth + 1, out);
            if (next != Match::Missing) return next;
        }
        return Match::Missing;
    }

    // EXPORT_SYMBOL_FLAGS_* in mach-o/loader.h. Resolvers are recorded as
    // deferred operations and are never called from the host process.
    size_t pos = 0;
    uint64_t flags = 0, offset = 0;
    if (!number(value, pos, flags) || !number(value, pos, offset)) return Match::Malformed;
    if (flags & 8) {
        if (!offset || offset > image.libraries.size() || pos == value.size) return Match::Malformed;
        auto alias = value.string(pos);
        if (pos + alias.size() + 1 != value.size || value.data[value.size - 1]) return Match::Malformed;
        auto source = image.libraries[offset - 1].path;
        return find(cache.lookup(source), alias.empty() ? name : alias, search, depth + 1, out);
    }
    if (flags & ~uint64_t{0x14}) return Match::Malformed;
    auto valid = [&](uint64_t delta, unsigned prot) {
        return delta <= UINT64_MAX - address && image.contains(address + delta, prot) &&
            cache.memory.view(address + delta, 1, prot);
    };
    if (!valid(offset, (flags & 16) ? 5 : 1)) return Match::Malformed;
    uint64_t resolver = 0;
    if (flags & 16) {
        if (!number(value, pos, resolver) || !valid(resolver, 5)) return Match::Malformed;
        resolver += address;
    }
    if (pos != value.size) return Match::Malformed;
    out = {address, address + offset, resolver, depth};
    return Match::Found;
}

bool Resolver::resolve(const Image& root, const Chains& table, Resolution& result) const
{
    result.symbols.reserve(table.imports.size());
    for (const auto& ref : table.imports) {
        if (!ref.library || ref.library > root.libraries.size()) return false;
        const auto& dep = root.libraries[ref.library - 1];
        Symbol symbol;
        auto status = lookup(dep.path, ref.name, symbol);
        if (status != Match::Found) {
            if (status != Match::Missing || !ref.weak) return false;
            ++result.optional;
        }
        if (symbol.depth) ++result.reexports;
        if (symbol.resolver) ++result.deferred;
        if (ref.weak) ++result.weak;
        result.symbols.push_back(symbol);
    }
    return true;
}
}
