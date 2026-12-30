// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
#include "boot.h"
#include "slides.h"
#include "selector.h"
#include "startup.h"
#include "a64.h"
#include <sys/auxv.h>
#include <asm/hwcap.h>
#include "../layout.h"
#include "vm.h"
#include <cerrno>

namespace orchard::runtime {
using namespace idroid::vm;
using std::to_string;
std::vector<std::string> inspect()
{
    RuntimeRoot directory;
    if (directory.error) {
        if (directory.error == ENOENT) return {"info|runtime|absent"};
        return {"fail|runtime|directory errno=" + to_string(directory.error)};
    }
    Cache cache;
    if (!cache.load(directory)) {
        return {"fail|runtime|" + cache.step + (cache.error ? " errno=" + to_string(cache.error) : "")};
    }
    std::vector<std::string> report;
    auto check = [&](std::string name, bool ok, std::string message) {
        report.push_back((ok ? "ok|" : "fail|") + name + "|" + message);
    };
    check("runtime", cache.parts == 82, std::string(directory.installed ? "24B156 system · " : "24B156 · ") + to_string(cache.parts) + " files");
    check("cachemap", cache.mappings == 107 && cache.holes == 42 &&
        cache.memory.count() == cache.mappings + cache.holes + 1,
        to_string(cache.mappings) + " maps · " + to_string(cache.holes) + " guards");
    check("cacheindex", cache.images.size() == 4766 && !cache.lookup("/missing"),
        to_string(cache.images.size()) + " Mach-O");
    Space collision;
    check("cacheguard", collision.map(cache.dyld & ~(kPage - 1), kPage, 0) == EEXIST &&
        !cache.memory.view(kSharedRegionBase - 1, 1) && !cache.memory.view(cache.dynamic - 1, 2) &&
        !cache.memory.view(kSharedRegionBase + cache.size, 1) && !cache.memory.view(UINT64_MAX, 8) &&
        cache.memory.view(cache.dynamic, kPage).string(0, 16) == "dyld_data    v3", "EEXIST · 4 bounds");
    Boot boot;
    if (auto problem = boot.prepare(directory.fd, cache)) {
        check("dyld", false, problem);
    } else {
        check("dyld", boot.pc && boot.sp, "arm64e · UUID + LC_UNIXTHREAD");
        check("launchd", boot.memory.count() == 13, "LC_MAIN · LC_LOAD_DYLINKER · KernelArgs");
        check("linkdeps", boot.direct.size() == 10, to_string(boot.direct.size()) + " / 10");
        const auto& exe = boot.program.image;
        Chains main, loader;
        bool chains = main.read(exe) && loader.read(boot.loader.image);
        std::vector<bool> seen(main.imports.size(), false);
        for (const auto& site : main.sites) if (site.bind) seen[site.target] = true;
        check("chained", chains && main.imports.size() == 707 && loader.imports.empty() &&
            main.binds == 1025 && !loader.binds && std::count(seen.begin(), seen.end(), true) == 707,
            to_string(main.imports.size()) + " imports · " + to_string(main.binds) + " binds");
        check("fixups", chains && loader.sites.size() == 1837 && main.sites.size() == 2467 &&
            loader.authenticated + main.authenticated == 1956,
            to_string(loader.sites.size() + main.sites.size()) + " sites · " +
            to_string(loader.authenticated + main.authenticated) + " auth");
        Resolver resolver(cache);
        bool dependencies = resolver.load(exe);
        check("linkgraph", dependencies && resolver.edges == 473 && resolver.imageCount() == 56 &&
            resolver.missingWeak == 1, to_string(resolver.imageCount()) + " libs · " +
            to_string(resolver.edges) + " edges · " + to_string(resolver.missingWeak) + " weak absent");
        Resolution result;
        bool matched = dependencies && chains && resolver.resolve(exe, main, result);
        check("resolve", matched && !result.optional && result.weak == 1 && result.symbols.size() == 707,
            to_string(result.symbols.size()) + " / 707 · " + to_string(result.optional) + " unresolved");
        check("linkexports", result.reexports == 603 && result.deferred == 2,
            to_string(result.reexports) + " re-exports · " + to_string(result.deferred) + " resolvers");
        Symbol symbol;
        check("linkscope", cache.lookup("/usr/lib/libc.dylib") == cache.lookup("/usr/lib/libSystem.B.dylib") &&
            resolver.lookup("/usr/lib/libc.dylib", "_getpid", symbol) == Match::Found &&
            symbol.provider == cache.lookup("/usr/lib/system/libsystem_kernel.dylib") &&
            resolver.lookup("/usr/lib/libSystem.B.dylib", "_OrchardMissing", symbol) == Match::Missing &&
            resolver.lookup("/missing", "_getpid", symbol) == Match::Missing, "alias · 2 negative");
        Slides slides(cache);
        const bool scanned = matched && slides.inspect(resolver, boot.inCache);
        const auto& stats = slides.stats;
        check("slidepages", scanned && cache.slides.size() == 18 && stats.pages == 37866 && stats.nonempty == 28179,
            to_string(cache.slides.size()) + " v5 · " + to_string(stats.pages) + " pages");
        check("slidechains", scanned && stats.pointers == 32163879 && stats.authenticated == 12102541 &&
            stats.tagged == 101733, to_string(stats.pointers) + " sites · " + to_string(stats.authenticated) + " auth");
        check("slideguard", scanned && stats.outside == 37 && !stats.selectedOutside,
            to_string(stats.outside) + " outside · " + to_string(stats.selectedOutside) + " in launch set");
        check("slidelaunch", scanned && stats.selectedAuth && stats.selectedPointers > stats.selectedAuth,
            to_string(stats.selectedPages) + " pages · " + to_string(stats.selectedPointers) + " sites · " +
            to_string(stats.selectedAuth) + " auth");
        const bool hardware = getauxval(AT_HWCAP) & HWCAP_PACA;
        auto verified = a64::compareNative();
        check("bootcpu", verified == 256, to_string(verified) + " / 256");
        check("bootguard", a64::rejectsUnsupported(), "5 / 5");
        Relocations placed, pages;
        Startup startup;
        if (scanned && hardware) startup.run(boot, loader, cache, main, slides, resolver);
        const bool fixed = scanned && hardware && slides.materialize(pages);
        check("bootstart", startup.task && startup.calls && startup.stores,
            startup.task ? to_string(startup.firstSteps) + " A64 · task_self_trap" : startup.stop);
        check("bootipc", startup.dispatched && startup.reply && startup.detached,
            "task_self · reply_port · detach");
        check("bootservices", startup.protectedPages && startup.entropyCalls,
            to_string(startup.protectedPages) + " pages · " + to_string(startup.entropyCalls) + " getentropy");
        check("bootrequest", startup.cacheQueries != 0, "shared_region_check_np");
        const auto tests = a64::checkMemoryOps();
        check("boottest", tests == 7, to_string(tests) + " / 7");
        check("bootcache", startup.fileID && startup.cacheReads && startup.imageInfo,
            "DynamicRegion v3 · dyld_all_image_infos");
        check("bootentry", startup.cacheEntry && startup.cacheSteps && startup.reply >= 2,
            to_string(startup.restartSteps) + " A64 · KernelArgs + dyld + cache");
        check("bootheap", startup.allocated && startup.allocated == startup.released,
            to_string(startup.released) + " / " + to_string(startup.allocated) + " released");
        check("bootunload", startup.unload, startup.stop);
        check("bootretire", startup.retired == 7, to_string(startup.retired) + " / 7");
        check("bootnoaccess", startup.isolated && startup.retiredPages == 89,
            to_string(startup.retiredPages) + " × 16 KiB · guard");
        check("bootconfig", startup.config && startup.processInfo, "sysctl · sandbox · restricted");
        check("bootpost", startup.firstFile, "stdin · stdout · stderr");
        check("bootvolumes", startup.volumes, "System + Cryptex");
        check("bootfile", startup.launchFile, "stat64 · mmap · F_GETPATH · munmap");
        check("bootpathguard", startup.fileGuard, "3 negative");
        check("bootsealed", startup.sealed, to_string(startup.bindSteps) + " A64 · 32 KiB R");
        check("bootpager", startup.pageCheck && startup.demandPages == 9 && startup.demandSites == 6631,
            to_string(startup.demandPages) + " pages · " + to_string(startup.demandSites) + " sites");
        check("bootapis", startup.apiLink, "libdyld · __dyld_apis + __helper");
        check("bootsystem", startup.systemEntry && startup.argsOk && startup.varsOk,
            to_string(startup.initStart) + " A64 · argv + envp + apple + ProgramVars");
        check("bootstubs", startup.stubs == 3 && cache.stubs.size() == 36, "3 A64 · " +
            to_string(cache.stubs.size()) + " stub regions");
        check("bootkernel", startup.kernelEntry && startup.initSteps == 22,
            to_string(startup.initSteps) + " A64 · __libkernel_init");
        const Resolution exported = result;
        Selectors selectors;
        const bool chosen = fixed && selectors.run(cache, resolver, result);
        check("linkselect", chosen && selectors.finished == 2 && selectors.reads == 2,
            to_string(selectors.finished) + " / 2 · " + to_string(selectors.steps) +
            " A64 · " + to_string(selectors.reads) + " loads");
        const bool staged = chosen &&
            placed.apply(cache, boot.memory, boot.loader.image, boot.pc - boot.loader.image.entry, loader, {}) &&
            placed.apply(cache, boot.memory, exe, 0, main, result);
        const auto identical = startup.matches(boot.memory);
        unsigned rebased = 0, bound = 0, authentic = 0, stubs = 0;
        if (staged && main.sites.size() == startup.launchValues.size()) {
            for (size_t i = 0; i < main.sites.size(); ++i) {
                const auto& site = main.sites[i];
                const auto value = startup.launchValues[i];
                auto view = boot.memory.view(site.location, 8);
                if (!view) continue;
                if (site.bind && exported.symbols[site.target].resolver) {
                    // dyld binds STUB_AND_RESOLVER to the stub. Independently
                    // validate that before comparing the selector's final target.
                    if (view.u64(0) == value ||
                        !Relocations::matchesStub(site, exported.symbols[site.target], value)) continue;
                    ++stubs;
                } else if (view.u64(0) != value) continue;
                if (site.bind) ++bound; else ++rebased;
                if (site.authenticated) ++authentic;
            }
        }
        check("bootrebase", rebased == 1442, to_string(rebased) + " / 1442");
        check("bootbind", bound == 1025 && stubs == 2, to_string(bound) + " / 1025 · " +
            to_string(stubs) + " stubs");
        check("bootappauth", authentic == main.authenticated && authentic > 0,
            to_string(authentic) + " / " + to_string(main.authenticated));
        check("bootcompare", staged && identical == loader.sites.size(),
            to_string(identical) + " / " + to_string(loader.sites.size()));
        check("fiximage", staged && placed.updated == 4304 && placed.authenticated == 1956 &&
            placed.deferred == 0, to_string(placed.updated) + " private · " +
            to_string(placed.authenticated) + " auth · " + to_string(placed.deferred) + " stub sites");
        check("fixcache", fixed && pages.updated == stats.selectedPointers &&
            pages.authenticated == stats.selectedAuth, to_string(pages.updated) + " private · " +
            to_string(pages.authenticated) + " auth");
        check("fixauth", staged && placed.signedCode && placed.signedData && pages.signedCode &&
            pages.signedData, "IA + DA · " + to_string(placed.authenticated + pages.authenticated));
    }
    cache.images.clear();
    check("cachefree", cache.memory.clear() &&
        !testReservation({kSharedRegionBase, cache.size, "", ""}),
        to_string(cache.size / 1024) + " KiB");
    return report;
}
}
