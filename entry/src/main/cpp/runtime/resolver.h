// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "cache.h"
#include "chains.h"
#include "trie.h"
#include <array>

namespace orchard::runtime {
struct Symbol {
    uint64_t provider = 0, address = 0, resolver = 0;
    unsigned depth = 0;
};
struct Resolution {
    std::vector<Symbol> symbols;
    unsigned reexports = 0, deferred = 0, weak = 0, optional = 0;
};

// Two-level lookup by the importing image's library ordinal followed by the
// named export. Never search unrelated images for a convenient name match.
class Resolver {
    const Cache& cache;
    std::unordered_map<uint64_t, Image> loaded;
    struct Search {
        std::array<std::pair<uint64_t, std::string_view>, 48> path;
        unsigned budget = 4096;
    };
    Match find(uint64_t address, std::string_view name, Search& path, unsigned depth, Symbol& out) const;
public:
    explicit Resolver(const Cache& cache) : cache(cache) {}
    unsigned missingWeak = 0, edges = 0;
    const auto& libraries() const { return loaded; }
    size_t imageCount() const { return loaded.size(); }
    bool load(const Image& root);
    Match lookup(std::string_view library, std::string_view name, Symbol& out) const;
    bool resolve(const Image& root, const Chains& table, Resolution& result) const;
};
}
