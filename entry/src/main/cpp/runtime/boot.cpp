// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot.h"
#include "loader.h"
#include "vm.h"
#include "../layout.h"
#include <sys/mman.h>
#include <cstdio>

namespace orchard::runtime {
using namespace idroid::vm;

bool Boot::buildStack(const Cache& cache)
{
    constexpr uint64_t length = 8ull << 20, low = stackTop - length;
    if (memory.map(low - kPage, kPage, 0) || memory.map(low, length, 3)) return false;
    auto p = reinterpret_cast<void*>(stackTop - kPage);
    if (mprotect(p, kPage, PROT_READ | PROT_WRITE) != 0) return false;
    const char* argv[] = {"/sbin/launchd"};
    const char* env[] = {"PATH=/usr/bin:/bin:/usr/sbin:/sbin"};
    char executable[96], dyld[96];
    snprintf(executable, sizeof executable, "executable_file=0x%x,0x%llx", program.device,
        static_cast<unsigned long long>(program.inode));
    snprintf(dyld, sizeof dyld, "dyld_file=0x%x,0x%llx", cache.device,
        static_cast<unsigned long long>(cache.inode));
    const char* apple[] = {"arm64e_abi=os", executable, dyld};
    constexpr size_t words = 8 + std::size(apple);
    constexpr char path[] = "executable_path=/sbin/launchd";
    sp = idroid::loader::layout_stack_args(stackTop - kPage, stackTop, program.image.base,
        path, 1, argv, 1, env, std::size(apple), apple);
    if (mprotect(p, kPage, PROT_READ) != 0 || sp % 16 || sp < stackTop - kPage || sp > stackTop - 8 * words)
        return false;
    auto args = memory.view(sp, stackTop - sp);
    auto argument = [&](unsigned index) {
        auto pos = args.u64(index * 8);
        return pos >= sp + 8 * words ? args.string(pos - sp) : std::string_view{};
    };
    return args.u64(0) == program.image.base && args.u64(8) == 1 && argument(2) == argv[0] &&
        !args.u64(24) && argument(4) == env[0] && !args.u64(40) && argument(6) == path &&
        argument(7) == apple[0] && argument(8) == executable && argument(9) == dyld && !args.u64(80);
}

const char* Boot::prepare(int dir, const Cache& cache)
{
    // Use iDroid loader.cpp's initial allocation hint for a zero-based MH_DYLINKER.
    constexpr uint64_t loadAt = 0x104000000ull;
    const auto& exe = program.image;
    const auto& ld = loader.image;
    if (!program.read(dir, "sbin/launchd", 2) || exe.linker != "/usr/lib/dyld" || exe.base != kGuestLo)
        return "launchd header";
    if (!loader.read(dir, "usr/lib/dyld", 7) || ld.installName != exe.linker || ld.base)
        return "dyld header";
    if (!inCache.fromCache(cache.memory, cache.dyld) || inCache.type != ld.type ||
        inCache.installName != ld.installName || !inCache.uuid.same(ld.uuid) ||
        inCache.entry != cache.entry || inCache.entry - inCache.base != ld.entry) return "cache dyld";
    if (!exe.stage(memory, 0)) return "launchd layout";
    if (!ld.stage(memory, loadAt)) return "dyld layout";
    pc = loadAt + ld.entry;
    if (!buildStack(cache)) return "stack";
    for (const auto& dep : exe.libraries) {
        auto address = cache.lookup(dep.path);
        auto& image = direct.emplace_back();
        if (!address || !image.fromCache(cache.memory, address) || image.type != 6 ||
            image.installName != dep.path || !image.exports) return "dependency metadata";
    }
    return nullptr;
}
}
