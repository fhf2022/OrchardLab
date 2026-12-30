// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "boot.h"
#include "slides.h"
#include "a64.h"
#include "vm.h"
#include <unordered_map>
#include <unordered_set>

namespace orchard::runtime {
// Private state for one interpreted boot. Never exposes host pointers to the guest.
struct StartupBus final : a64::Bus {
    using Page = std::array<uint8_t, idroid::vm::kPage>;
    const Boot& boot;
    const Cache& cache;
    Slides& slides;
    const uint64_t loader;
    Bytes diskText{}, cacheText{}, programLinkedit{}, helperText{};
    Image helper, system;
    bool allowSystem = false;
    bool enableHelper();
    mutable unsigned helperFetches = 0, stubFetches = 0;
    std::unordered_map<uint64_t, Page> data;
    std::unordered_map<uint64_t, unsigned> permissions;
    std::unordered_set<uint64_t> removed;
    Page comm{};
    static constexpr uint64_t heapLimit = idroid::vm::kAllocHint + 16 * 1024 * 1024;
    static constexpr size_t maxPages = 1024;
    uint64_t next = idroid::vm::kAllocHint;
    unsigned allocations = 0, releases = 0, protectedCount = 0, cachePages = 0;
    bool imageInfo = false;
    bool fileID = false, dynamicRead = false, loaderRead = false;
    uint64_t last = 0;
    bool restarted = false;
    unsigned stores = 0, clocks = 0;
    std::array<uint32_t, 8> replies{}, constructed{};
    unsigned created = 0;
    unsigned sandboxChecks = 0, policyQueries = 0;
    unsigned replyCount = 0;
    unsigned entropyCalls = 0, queries = 0, cacheReads = 0;
    uint64_t tsd = 0;
    bool stackRead = false, enabled = false;

    bool retiring = false;
    unsigned retired = 0;
    bool guarded = false, sealing = false;
    enum class Node { Empty, Stdio, Null, Program, Loader, Shared, Root, OS };
    std::array<Node, 32> files{Node::Stdio, Node::Stdio, Node::Stdio};
    unsigned nullOpens = 0, nullCloses = 0, redirected = 0;
    bool readString(uint64_t address, std::string& dst);
    static const char* pathOf(Node node);
    unsigned programPaths = 0;
    Node lookup(std::string_view path) const;
    struct View { uint64_t base, end; Bytes bytes; };
    std::vector<View> views;
    unsigned programStats = 0, programViews = 0, fileReads = 0, fileReleases = 0;
    unsigned rootQueries = 0, mountQueries = 0, rootOpens = 0;
    uint32_t signalMask = 0;
    Space staging;
    std::vector<std::vector<int32_t>> permitted;
    unsigned queriesByName = 0, queriesById = 0, missingNames = 0;

    StartupBus(const Boot& boot, const Cache& cache, Slides& slides);
    Bytes fetch(uint64_t address) const override;
    bool allowed(uint64_t page, unsigned bit) const;
    bool allocate(uint64_t* x, bool map);
    bool release(uint64_t* x);
    bool retire(uint64_t address, uint64_t length);
    bool cacheData(uint64_t page) const;
    bool protect(uint64_t* x);
    bool read(uint64_t addr, void* out, size_t length) override;
    bool write(uint64_t addr, const void* input, size_t length) override;
    bool pointer(uint64_t address) const override;
    bool systemRegister(uint32_t op, uint64_t& value) override;
    bool confirmRetired();
    bool reserveLoader(uint64_t* x);
    int sysctl(const uint64_t* x);
    struct BsdReply {
        uint64_t* x;
        uint32_t& flags;
        bool operator()(uint64_t result, bool error = false) const {
            x[0] = result;
            if (error) flags |= 1u << 29;
            else flags &= ~(1u << 29);
            return true;
        }
    };
    bool fileCall(uint64_t* x, uint32_t& flags);
    bool service(uint64_t* x, uint32_t& flags) override;
};
}
