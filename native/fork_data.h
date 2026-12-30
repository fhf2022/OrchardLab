// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/memfd.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace orchard::boot {
// After the supervisor's second fork, before iDroid starts any threads.
// AppSpawn preloads hundreds of UI libraries. In this disposable worker their
// privately dirtied data otherwise costs page tables in *every* launchd child,
// even when no guest touches it. Give cold data a sealed, demand-paged backing
// store. Keep private COW semantics, contents, permissions and virtual addresses.
// No changes to the application, loaded files, code, read-only or shared areas.
inline bool coldData(const char *name, size_t bytes)
{
    return bytes && bytes <= 256 * 1024 && strstr(name, ".so") &&
        !strstr(name, "libc.") && !strstr(name, "libc++") && !strstr(name, "ld-musl") &&
        !strstr(name, "libhilog") && !strstr(name, "libhonguo") && !strstr(name, "liborchard") &&
        !strstr(name, "libunwind") && !strstr(name, "libclang") && !strstr(name, "libffrt");
}

inline void compactData()
{
    struct Region { void *at; size_t size; off_t offset; };
    static constexpr size_t limit = 24 * 1024 * 1024;
    static constexpr size_t count = 2048;
    if (sysconf(_SC_PAGESIZE) != 4096) return;
    FILE *maps = fopen("/proc/self/maps", "re");
    if (!maps) return;
    auto *regions = static_cast<Region *>(mmap(nullptr, count * sizeof(Region), PROT_READ | PROT_WRITE,
                                               MAP_ANONYMOUS | MAP_PRIVATE, -1, 0));
    if (regions == MAP_FAILED) { fclose(maps); return; }
    char line[1024];
    size_t n = 0, total = 0;
    while (n < count && fgets(line, sizeof line, maps)) {
        unsigned long long start, end;
        char prot[5];
        if (sscanf(line, "%llx-%llx %4s", &start, &end, prot) != 3 || strcmp(prot, "rw-p") != 0 ||
            start >= end || ((start | end) & 4095) || !coldData(line, end - start) ||
            end - start > limit - total) continue;
        regions[n++] = {reinterpret_cast<void *>(start), end - start, static_cast<off_t>(total)};
        total += end - start;
    }
    fclose(maps);
    const int fd = static_cast<int>(syscall(SYS_memfd_create, "orchard-cow", MFD_CLOEXEC | MFD_ALLOW_SEALING));
    size_t moved = 0, bytes = 0;
    int failure = 0;
    if (fd < 0 || !n || ftruncate(fd, static_cast<off_t>(total))) failure = errno ? errno : EINVAL;
    for (size_t i = 0; !failure && i < n; ++i) {
        const auto &r = regions[i];
        if (pwrite(fd, r.at, r.size, r.offset) != static_cast<ssize_t>(r.size)) failure = errno ? errno : EIO;
    }
    if (!failure && fcntl(fd, F_ADD_SEALS, F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_WRITE | F_SEAL_SEAL))
        failure = errno;
    for (size_t i = 0; !failure && i < n; ++i) {
        const auto &r = regions[i];
        void *copy = mmap(nullptr, r.size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, r.offset);
        if (copy == MAP_FAILED) { failure = errno; break; }
        if (memcmp(copy, r.at, r.size) != 0) { munmap(copy, r.size); continue; }
        if (mremap(copy, r.size, r.size, MREMAP_MAYMOVE | MREMAP_FIXED, r.at) == MAP_FAILED) {
            failure = errno;
            munmap(copy, r.size);
            break;
        }
        ++moved;
        bytes += r.size;
    }
    if (fd >= 0) close(fd);
    munmap(regions, count * sizeof(Region));
    dprintf(2, "host-compact data=%zu/%zu KiB=%zu/%zu error=%d\n", moved, n, bytes >> 10, total >> 10, failure);
}
} // namespace orchard::boot
