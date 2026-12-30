// SPDX-License-Identifier: GPL-3.0-or-later
#include "startup_bus.h"
#include "darwin.h"
#include "gen/trap_names.inc"

namespace orchard::runtime {
using namespace idroid::vm;
bool StartupBus::readString(uint64_t addr, std::string& dst)
{
    dst.clear();
    while (dst.size() < 1024) {
        char ch = 0;
        if (!read(addr++, &ch, 1)) return false;
        if (!ch) return true;
        dst.push_back(ch);
    }
    return false;
}

const char* StartupBus::pathOf(Node node)
{
    switch (node) {
        case Node::Root: return "/";
        case Node::OS: return "/System/Cryptexes/OS";
        case Node::Null: return "/dev/null";
        case Node::Program: return "/sbin/launchd";
        case Node::Loader: return "/usr/lib/dyld";
        case Node::Shared: return Cache::guestPath;
        default: return nullptr;
    }
}

StartupBus::Node StartupBus::lookup(std::string_view path) const
{
    for (auto node : {Node::Root, Node::OS, Node::Null, Node::Program, Node::Loader, Node::Shared})
        if (path == pathOf(node)) return node;
    return Node::Empty;
}

bool StartupBus::fileCall(uint64_t* x, uint32_t& flags)
{
    const auto number = int32_t(x[16]);
    const BsdReply bsd{x, flags};
    if (number == idroid::gen::B_munmap) {
        if (x[0] < kAllocHint) return retire(x[0], x[1]) && bsd(0);
        for (auto it = views.begin(); it != views.end(); ++it) {
            if (it->base != x[0] || (it->bytes.size != x[1] && it->end - it->base != x[1])) continue;
            views.erase(it);
            ++fileReleases;
            return bsd(0);
        }
        return false;
    }
    if (number == idroid::gen::B_mmap) {
        using namespace idroid::darwin;
        if (x[4] >= files.size() || files[x[4]] == Node::Empty) return bsd(EBADF_, true);
        const auto node = files[x[4]];
        if (node != Node::Program && node != Node::Loader) return false;
        const auto& file = node == Node::Program ? boot.program.data : boot.loader.data;
        if (x[0] || x[2] != 1 || (x[3] & ~0x40000ull) != MAP_PRIVATE_ ||
            (x[5] % kPage) || !x[1] || x[5] >= file.size() || x[1] > file.size() - x[5]) return false;
        if (views.size() >= 8 || x[1] > heapLimit - next) return bsd(ENOMEM_, true);
        const auto start = next;
        next += (x[1] + kPage - 1) & ~(kPage - 1);
        views.push_back({start, next, {file.data() + x[5], static_cast<size_t>(x[1])}});
        if (node == Node::Program) ++programViews;
        return bsd(start);
    }
    if (number == idroid::gen::B_open || number == idroid::gen::B_open_nocancel) {
        using namespace idroid::darwin;
        std::string path;
        if (!readString(x[0], path)) return bsd(EFAULT_, true);
        const auto node = lookup(path);
        if (node == Node::Empty) return bsd(ENOENT_, true);
        if ((x[1] & (O_CREAT_ | O_TRUNC_)) || ((x[1] & O_ACCMODE_) && node != Node::Null))
            return bsd(EROFS_, true);
        if ((x[1] & O_DIRECTORY_) && node != Node::Root && node != Node::OS)
            return bsd(ENOTDIR_, true);
        for (size_t i = 0; i < files.size(); ++i) {
            if (files[i] != Node::Empty) continue;
            files[i] = node;
            if (node == Node::Null) ++nullOpens;
            if (node == Node::Root) ++rootOpens;
            return bsd(i);
        }
        return bsd(EMFILE_, true);
    }
    if (number == idroid::gen::B_fcntl || number == idroid::gen::B_fcntl_nocancel) {
        if (x[0] >= files.size() || files[x[0]] == Node::Empty) return bsd(idroid::darwin::EBADF_, true);
        if (x[1] != 50 && x[1] != 102) return false; // F_GETPATH / F_GETPATH_NOFIRMLINK
        const auto path = pathOf(files[x[0]]);
        if (!path) return bsd(idroid::darwin::ENOENT_, true);
        if (!write(x[2], path, strlen(path) + 1)) return bsd(idroid::darwin::EFAULT_, true);
        if (files[x[0]] == Node::Program) ++programPaths;
        return bsd(0);
    }
    if (number == idroid::gen::B_dup2) {
        if (x[0] >= files.size() || x[1] >= files.size() || files[x[0]] == Node::Empty)
            return bsd(idroid::darwin::EBADF_, true);
        files[x[1]] = files[x[0]];
        if (files[x[1]] == Node::Null && x[1] < 3) redirected |= 1u << x[1];
        return bsd(x[1]);
    }
    if (number == idroid::gen::B_write || number == idroid::gen::B_write_nocancel ||
        number == idroid::gen::B_read || number == idroid::gen::B_read_nocancel) {
        if (x[0] >= files.size() || files[x[0]] == Node::Empty) return bsd(idroid::darwin::EBADF_, true);
        if (files[x[0]] != Node::Null) return false;
        if (x[2] > INT64_MAX) return bsd(idroid::darwin::EINVAL_, true);
        return bsd(number == idroid::gen::B_write || number == idroid::gen::B_write_nocancel ? x[2] : 0);
    }
    if (number == idroid::gen::B_close || number == idroid::gen::B_close_nocancel) {
        if (x[0] >= files.size() || files[x[0]] == Node::Empty) return bsd(idroid::darwin::EBADF_, true);
        if (files[x[0]] == Node::Null) ++nullCloses;
        files[x[0]] = Node::Empty;
        return bsd(0);
    }
    if (number == idroid::gen::B_stat64 || number == idroid::gen::B_lstat64 ||
        number == idroid::gen::B_fstat64) {
        using namespace idroid::darwin;
        Node node{};
        if (number == idroid::gen::B_fstat64) {
            if (x[0] >= files.size() || files[x[0]] == Node::Empty) return bsd(EBADF_, true);
            node = files[x[0]];
        } else {
            std::string path;
            if (!readString(x[0], path)) return bsd(EFAULT_, true);
            node = lookup(path);
        }
        stat64_ stat{};
        stat.dev = node == Node::OS || node == Node::Shared ? cache.device : boot.program.device;
        stat.blksize = 4096;
        stat.nlink = 1;
        switch (node) {
            case Node::Program:
                stat.mode = 0100555;
                stat.ino = boot.program.inode;
                stat.size = boot.program.data.size();
                ++programStats;
                break;
            case Node::Loader:
                stat.mode = 0100555;
                stat.ino = boot.loader.inode;
                stat.size = boot.loader.data.size();
                break;
            case Node::Shared:
                stat.mode = 0100444;
                stat.ino = cache.inode;
                stat.size = cache.fileSize;
                break;
            case Node::Root: case Node::OS:
                stat.mode = 0040555;
                stat.ino = 2;
                stat.nlink = 2;
                break;
            case Node::Null:
                stat.mode = 0020666;
                stat.ino = 3;
                stat.dev = 0x2000002;
                break;
            default: return bsd(ENOENT_, true);
        }
        stat.blocks = (stat.size + 511) / 512;
        if (!write(x[1], &stat, sizeof stat)) return bsd(EFAULT_, true);
        return bsd(0);
    }
    if (number == idroid::gen::B_statfs64) {
        std::string path;
        if (!readString(x[0], path)) return bsd(idroid::darwin::EFAULT_, true);
        const auto node = lookup(path);
        const bool os = path == "/System/Cryptexes/OS" || node == Node::Shared;
        if (!os && path != "/" && node != Node::Program && node != Node::Loader)
            return bsd(idroid::darwin::ENOENT_, true);
        // Darwin statfs64 layout and mount IDs from iDroid bsd_fs.cpp.
        // Only describe our two read-only guest volumes, never host mounts.
        std::array<uint8_t, 2168> out{};
        auto field = [&](size_t offset, auto value) { memcpy(out.data() + offset, &value, sizeof value); };
        const uint64_t size = os ? cache.bytes : boot.program.data.size() + boot.loader.data.size();
        field(0, 4096u);
        field(4, 1u << 20);
        field(8, (size + 4095) / 4096);
        field(32, uint64_t(os ? cache.parts : 2));
        field(48, os ? cache.device : boot.program.device);
        field(52, 0x1au);
        field(60, 0x1au);
        field(64, os ? 0x109019u : 0x4080d001u);
        memcpy(out.data() + 72, "apfs", 5);
        const char* mount = os ? "/System/Cryptexes/OS" : "/";
        const char* from = os ? "/dev/disk2s1" : "/dev/disk0s1s1";
        memcpy(out.data() + 88, mount, strlen(mount) + 1);
        memcpy(out.data() + 1112, from, strlen(from) + 1);
        if (!write(x[1], out.data(), out.size())) return bsd(idroid::darwin::EFAULT_, true);
        ++mountQueries;
        return bsd(0);
    }
    if (number == idroid::gen::B_fsctl) {
        // The private image namespace is not an APFS volume.
        std::string path;
        if (!readString(x[0], path)) return bsd(idroid::darwin::EFAULT_, true);
        // iDroid bsd_fs.cpp defines an empty device status for its virtual
        // root. This session has no backing APFS block device or snapshot.
        if (path == "/" && x[1] == 0x40084a6a && !x[3]) {
            const uint64_t rootStatus = 0;
            if (!write(x[2], &rootStatus, sizeof rootStatus)) return bsd(idroid::darwin::EFAULT_, true);
            ++rootQueries;
            return bsd(0);
        }
        if (path != "/" && lookup(path) == Node::Empty) return bsd(idroid::darwin::ENOENT_, true);
        return bsd(idroid::darwin::ENOTSUP_, true);
    }
    if (number == idroid::gen::B_fsgetpath || number == idroid::gen::B_fsgetpath_ext) {
        uint32_t volume[2]{};
        if (!read(x[2], volume, sizeof volume)) return bsd(idroid::darwin::EFAULT_, true);
        const char* path = nullptr;
        if (volume[0] == boot.program.device && x[3] == boot.program.inode) path = "/sbin/launchd";
        if (volume[0] == boot.loader.device && x[3] == boot.loader.inode) path = "/usr/lib/dyld";
        if (volume[0] == cache.device && x[3] == cache.inode) path = Cache::guestPath;
        if (!path) return bsd(idroid::darwin::ENOENT_, true);
        const size_t length = strlen(path) + 1;
        if (length > x[1]) return bsd(idroid::darwin::ENOSPC_, true);
        if (!write(x[0], path, length)) return bsd(idroid::darwin::EFAULT_, true);
        fileID = true;
        return bsd(length);
    }
    return false;
}
}
