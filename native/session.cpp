// SPDX-License-Identifier: GPL-3.0-or-later
#include "macos/session.h"
#include "phone_frames.h"
#include "fixtures/ikernel_root.h"
#include "kernel/vm.h"
#include "kernel/darwin.h"
#include <AbilityKit/native_child_process.h>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <cstdio>
#include <string>
#include <fcntl.h>
#include <unistd.h>

int honguo_ikernel_main(int argc, char** argv);

// Called only on the isolated worker before starting the supervisor.
extern "C" __attribute__((visibility("default"))) void OrchardAttachFrames(orchard::frames::Pool* pool)
{
    orchard::frames::current.store(pool, std::memory_order_release);
}

extern "C" __attribute__((visibility("default"))) bool OrchardHasGraphics()
{
#ifdef ORCHARD_HAS_GRAPHICS
    return true;
#else
    return false;
#endif
}

namespace {
// PLR-AL30's app environment occupies the 75 GiB area. Preserve the
// standard low address, commpage, heap ranges, native traps and loader.
constexpr uint64_t phoneTop = 72ull << 30;
static_assert(phoneTop >= idroid::vm::kNestingEnd && phoneTop < idroid::vm::kGuestHiDefault &&
              !(phoneTop & 0xffffffffu));

constexpr char images[] = "/data/storage/el2/base/haps/entry/files/orchard-runtime/24B156";
bool bootFiles(const std::string& root)
{
    for (auto dir : {"", "/sbin", "/usr", "/usr/lib", "/System", "/System/Library", "/System/Library/Caches",
            "/System/Library/Caches/idroid", "/System/Library/Caches/com.apple.dyld", "/private", "/private/var",
            "/private/var/tmp", "/private/var/run", "/private/tmp", "/dev"}) {
        const auto path = root + dir;
        if (mkdir(path.c_str(), 0700) && errno != EEXIST) return false;
        struct stat st{};
        if (lstat(path.c_str(), &st) || !S_ISDIR(st.st_mode)) return false;
    }
    for (auto path : {"var", "tmp"})
        if (symlink((std::string("private/") + path).c_str(), (root + "/" + path).c_str()) && errno != EEXIST)
            return false;
    auto* source = opendir(images);
    if (!source) return false;
    // Migrate the original on-device flat layout once. A power loss is
    // recoverable: each file sits entirely at the old or the new path.
    bool ok = true;
    while (auto* part = readdir(source)) {
        const std::string name(part->d_name);
        std::string prefix;
        if (name == "dyld") prefix = "/usr/lib/";
        else if (name == "launchd") prefix = "/sbin/";
        else if (name.starts_with("dyld_shared_cache_arm64e") || name.starts_with("idroid-tsd-"))
            prefix = "/System/Library/Caches/com.apple.dyld/";
        else continue;
        struct stat st{};
        if (fstatat(dirfd(source), name.c_str(), &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode) ||
            renameat2(dirfd(source), name.c_str(), AT_FDCWD, (root + prefix + name).c_str(), RENAME_NOREPLACE)) {
            dprintf(2, "layout move errno=%d\n", errno);
            ok = false;
            break;
        }
    }
    closedir(source);
    // The HDC staging protocol does not carry the source volume's mode.
    // Use the same file mode API as the guest filesystem. A complete
    // fwprep image already has modes and does not need staging.
    for (auto path : {"/sbin/launchd", "/sbin/fsck", "/sbin/mount", "/sbin/newfs_apfs",
                      "/sbin/fsck_apfs", "/sbin/mount_apfs"}) {
        int file = open((root + path).c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (file < 0 && errno == ENOENT) continue;
        if (file < 0) return false;
        struct stat info{};
        int result = fstat(file, &info);
        if (!result && S_ISREG(info.st_mode) && !(info.st_mode & 0111))
            result = idroid::darwin::set_guest_mode(nullptr, file, 0755);
        close(file);
        if (result) {
            dprintf(2, "guest mode %s error=%d errno=%d\n", path, result, errno);
            return false;
        }
    }
    return ok && !access((root + "/usr/lib/dyld").c_str(), R_OK) && !access((root + "/sbin/launchd").c_str(), R_OK) &&
        !access((root + "/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e").c_str(), R_OK);
}

int phoneEntry(int argc, char** argv)
{
    if (argc < 5 || strcmp(argv[1], "--root")) return 123;
    const bool format = argc >= 12 && !strcmp(argv[argc - 5], "/sbin/newfs_apfs");
    if (format || !strcmp(argv[argc - 1], "/sbin/launchd")) {
        const std::string installed = std::string(images) + "/system";
        const bool full = format || !access(installed.c_str(), F_OK);
        const std::string home = format ? std::string(images) + "/.staging" : full ? installed : images;
        std::string root = home + "/root";
        argv[2] = root.data();
        if (full) {
            struct stat st{};
            if (lstat(root.c_str(), &st) || !S_ISDIR(st.st_mode) ||
                access((root + (format ? "/sbin/newfs_apfs" : "/.system-volume")).c_str(), R_OK)) return 124;
            if (format) {
                // An empty sparse file can have allocated metadata on this
                // filesystem. Only fwprep's private, blank image is eligible.
                const int folder = open((home + "/disks").c_str(), O_DIRECTORY | O_NOFOLLOW | O_RDONLY | O_CLOEXEC);
                if (folder < 0) return 124;
                const int disk = openat(folder, "disk0s1", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
                close(folder);
                if (disk < 0) return 124;
                char page[4096], zeros[sizeof page]{};
                bool blank = !fstat(disk, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
                    st.st_size == (128LL << 30) && pread(disk, page, sizeof page, 0) == sizeof page &&
                    !memcmp(page, zeros, sizeof page);
                close(disk);
                if (!blank) return 124;
            }
        } else if (!bootFiles(root)) {
            dprintf(2, "orchard-root errno=%d\n", errno);
            return 124;
        }
        if (chdir(home.c_str())) return 124;
        idroid::vm::g_guest_hi = phoneTop;
        dprintf(2, "orchard-root type=%s top=72\n", format ? "staging" : full ? "system" : "diagnostic");
        return honguo_ikernel_main(argc, argv);
    }
    if (strcmp(argv[argc - 2], HONGUO_GUEST_PROGRAM)) return 123;
    // Only the scratch fixture's persona changes. The bootstrap, sample
    // and empty shared cache are from Honguo's original self-test.
    const auto path = std::string(argv[2]) + "/System/Library/Caches/idroid/identity";
    const int fd = open(path.c_str(), O_WRONLY | O_TRUNC | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return 123;
    static constexpr char ios[] = "machine=iPhone14,7\nos_build=24B156\nos_version=27.2.1\n";
    auto size = write(fd, ios, sizeof ios - 1);
    close(fd);
    if (size != sizeof ios - 1) return 123;
    idroid::vm::g_guest_hi = phoneTop;
    return honguo_ikernel_main(argc, argv);
}
}

extern "C" __attribute__((visibility("default"))) void RunOrchardPhone(NativeChildProcess_Args args)
{
    auto fd = args.fdList.head;
    if (!fd || fd->fd < 0 || !fd->fdName || strcmp(fd->fdName, honguo::kControl) ||
        !args.entryParams || args.entryParams[0] != '/') return;
    honguo::supervise(fd->fd, args.entryParams, phoneEntry);
    close(fd->fd);
}
