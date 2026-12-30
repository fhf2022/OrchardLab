// SPDX-License-Identifier: GPL-3.0-or-later
#include "mapping.h"
#include "vm.h"
#include <sys/mman.h>
#include <sys/stat.h>
#include <algorithm>
#include <cerrno>

namespace orchard::runtime {
using namespace idroid::vm;
RuntimeRoot::RuntimeRoot() : File(AT_FDCWD, runtimeDir, true)
{
    if (fd < 0) { error = errno; return; }
    File system(fd, "system", true);
    installed = system.fd >= 0;
    if (!installed && errno != ENOENT) { error = errno; return; }
    // fwprep publishes system/ atomically. Do not mix a broken installation
    // with an older copy of dyld kept by diagnostic-only builds.
    File root(installed ? system.fd : fd, "root", true);
    if (root.fd < 0) error = (installed && errno == ENOENT) ? ENOTDIR : errno;
    std::swap(fd, root.fd);
}

File::File(int parent, const char* name, bool directory)
    : fd(openat(parent, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | (directory ? O_DIRECTORY : O_NONBLOCK)))
{
    if (fd < 0 || directory) return;
    struct stat s{};
    if (!fstat(fd, &s) && S_ISREG(s.st_mode) && s.st_size > 0) {
        length = static_cast<uint64_t>(s.st_size);
        inode = s.st_ino;
        return;
    }
    close(fd);
    fd = -1;
    errno = EINVAL;
}

bool File::read(void* out, size_t bytes, uint64_t offset) const
{
    if (offset > length || bytes > length - offset) return false;
    auto p = static_cast<uint8_t*>(out);
    while (bytes) {
        auto n = pread(fd, p, bytes, offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        bytes -= n;
        offset += n;
        p += n;
    }
    return true;
}

int Space::map(uint64_t addr, uint64_t size, unsigned guestProt, int fd, uint64_t offset, unsigned maximum)
{
    if (!maximum) maximum = guestProt;
    if ((guestProt & ~maximum) || (maximum & ~7u) || (maximum & 6u) == 6u) return EINVAL;
    if (!size || (addr | size | offset) % kPage || addr < kGuestLo || addr >= kAllocHint ||
        size > kAllocHint - addr || (guestProt && !(guestProt & 1))) return EINVAL;
    const int flags = MAP_PRIVATE | MAP_FIXED_NOREPLACE | (fd < 0 ? MAP_ANONYMOUS | MAP_NORESERVE : 0);
    auto requested = reinterpret_cast<void*>(addr);
    auto p = mmap(requested, size, guestProt ? PROT_READ : PROT_NONE, flags, fd, offset);
    if (p == MAP_FAILED) return errno;
    if (p != requested) {
        munmap(p, size);
        return EEXIST;
    }
    if (fd >= 0) madvise(p, size, MADV_RANDOM);
    auto at = std::lower_bound(ranges.begin(), ranges.end(), addr,
        [](const Region& r, uint64_t a) { return r.start < a; });
    ranges.insert(at, {addr, addr + size, guestProt, maximum, !guestProt});
    return 0;
}

bool Space::privateDataPage(uint64_t page) const
{
    if (page % kPage) return false;
    auto at = std::upper_bound(ranges.begin(), ranges.end(), page,
        [](uint64_t a, const Region& r) { return a < r.start; });
    if (at == ranges.begin()) return false;
    const auto& r = *--at;
    return !r.guard && r.maximum == 3 && page < r.end && kPage <= r.end - page;
}

Bytes Space::view(uint64_t addr, size_t count, unsigned required) const
{
    auto at = std::upper_bound(ranges.begin(), ranges.end(), addr,
        [](uint64_t a, const Region& r) { return a < r.start; });
    if (at == ranges.begin()) return {};
    const auto& r = *--at;
    if (r.guard || (r.guestProt & required) != required || addr >= r.end || count > r.end - addr) return {};
    return {reinterpret_cast<const uint8_t*>(addr), count};
}

bool Space::clear()
{
    bool result = true;
    for (const auto& r : ranges)
        if (munmap(reinterpret_cast<void*>(r.start), r.end - r.start) != 0) result = false;
    ranges.clear();
    return result;
}
}
