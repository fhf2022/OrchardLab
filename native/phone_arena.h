// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace orchard::arena {
// Harmony's shared message header overlays the port generation and the
// next-free link. Use a spare size bit to distinguish a free block (even
// the last one) from a live allocation. Bit 0 still belongs to MADV_REMOVE.
// Only size-class chains use this bit. Their lock is held on entry.
constexpr uint64_t freeBit = 2;
constexpr uint64_t punchedBit = 1;

template<class Block>
bool release(Block *&head, Block *block, uint64_t size, bool punched)
{
    if (block->size != size || head == block) return false;
    block->size = size | freeBit | (punched ? punchedBit : 0);
    block->next = head;
    head = block;
    return true;
}

template<class Block>
Block *take(Block *&head, uintptr_t base, size_t header, size_t capacity,
            uint64_t size, bool &punched, bool &detached)
{
    static_assert(sizeof(Block) == 16 && sizeof(uintptr_t) == 8);
    punched = detached = false;
    if (!head) return nullptr;
    auto fits = [=](uintptr_t addr) {
        const auto off = addr - base;
        return !(off & 31) && off >= header && size <= capacity && off <= capacity - size;
    };
    Block *block = head;
    // A process can die under a shared lock. Check the address before
    // reading even the header. Never follow a live queue tag as a link.
    if (fits(reinterpret_cast<uintptr_t>(block))) {
        uint64_t words[2];
        std::memcpy(words, block, sizeof words);
        if ((words[0] & ~punchedBit) == (size | freeBit) &&
            words[1] != reinterpret_cast<uintptr_t>(block) && (!words[1] || fits(words[1]))) {
            head = reinterpret_cast<Block *>(words[1]);
            punched = (words[0] & punchedBit) != 0;
            block->size = size;
            block->next = nullptr;
            return block;
        }
    }
    // Do not free or traverse the suspect suffix. The session owns all
    // of its storage. A fresh batch can still come from the bump pointer.
    head = nullptr;
    detached = true;
    return nullptr;
}
} // namespace orchard::arena
