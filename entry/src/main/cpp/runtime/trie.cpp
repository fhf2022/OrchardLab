// SPDX-License-Identifier: GPL-3.0-or-later
#include "trie.h"

namespace orchard::runtime {
// Bounded ULEB128 and prefix-compressed tries as documented in mach-o/loader.h.
bool number(Bytes bytes, size_t& offset, uint64_t& value)
{
    value = 0;
    for (unsigned shift = 0; shift < 64 && offset < bytes.size; shift += 7) {
        uint8_t octet = bytes.data[offset++];
        if (shift == 63 && octet > 1) return false;
        value |= uint64_t(octet & 127) << shift;
        if (octet < 128) return true;
    }
    return false;
}

Match terminal(Bytes trie, std::string_view key, Bytes& result)
{
    result = {};
    if (!trie || key.empty()) return Match::Missing;
    size_t node = 0;
    // Every step must consume a non-empty part of the bounded key. A corrupt
    // edge may not make the reader chase pointers forever.
    for (;;) {
        uint64_t length = 0;
        size_t pos = node;
        if (!number(trie, pos, length) || !trie.contains(pos, length)) return Match::Malformed;
        if (key.empty()) {
            if (!length) return Match::Missing;
            result = trie.slice(pos, length);
            return Match::Found;
        }
        pos += length;
        if (pos >= trie.size) return Match::Malformed;
        auto count = trie.data[pos++];
        bool found = false;
        for (unsigned i = 0; i < count; ++i) {
            auto prefix = trie.string(pos);
            if (prefix.empty()) return Match::Malformed;
            pos += prefix.size() + 1;
            uint64_t child = 0;
            if (!number(trie, pos, child) || !child || child == node || child >= trie.size)
                return Match::Malformed;
            if (!key.starts_with(prefix)) continue;
            key.remove_prefix(prefix.size());
            node = child;
            found = true;
            break;
        }
        if (!found) return Match::Missing;
    }
}
}
