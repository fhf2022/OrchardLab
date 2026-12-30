// SPDX-License-Identifier: GPL-3.0-or-later
// iDroid kernel/avc.cpp speaks IAV1 over a per-session private Unix stream.
// Keep VideoToolbox, CoreVideo buffers and frame tokens in the iOS guest.
#include "video_link.h"
#include "video_frame.h"
#include <multimedia/player_framework/native_avbuffer.h>
#include <multimedia/player_framework/native_avcapability.h>
#include <multimedia/player_framework/native_avcodec_videodecoder.h>
#include <hilog/log.h>
#include <algorithm>
#include <type_traits>
#include <chrono>
#include <cerrno>
#include <memory>
#include <vector>
#include <arpa/inet.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace orchard::video {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using Bytes = std::vector<uint8_t>;
using Format = std::unique_ptr<OH_AVFormat, decltype(&OH_AVFormat_Destroy)>;
#define VLOG(...) OH_LOG_Print(LOG_APP, LOG_INFO, 0x3100, "OrchardVideo", __VA_ARGS__)

struct Channel {
    const int fd;
    const std::atomic<bool>& closing;
    template<bool Sending>
    bool transfer(std::conditional_t<Sending, const void*, void*> buf, size_t size, int timeout = 3500) const {
        auto* p = static_cast<std::conditional_t<Sending, const uint8_t*, uint8_t*>>(buf);
        const auto deadline = Clock::now() + std::chrono::milliseconds(timeout);
        while (size && !closing.load() && Clock::now() < deadline) {
            ssize_t n;
            if constexpr (Sending) n = send(fd, p, size, MSG_NOSIGNAL | MSG_DONTWAIT);
            else n = recv(fd, p, size, MSG_DONTWAIT);
            if (n > 0) { size -= size_t(n); p += n; continue; }
            if (!n) return false;
            if (errno == EINTR) continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK) return false;
            pollfd event{fd, Sending ? POLLOUT : POLLIN, 0};
            if (poll(&event, 1, 100) < 0 && errno != EINTR) return false;
        }
        return size == 0;
    }
    bool write32(uint32_t value) const {
        value = htonl(value);
        return transfer<true>(&value, 4);
    }
    bool read32(uint32_t& value, int timeout = 3500) const {
        uint32_t raw;
        if (!transfer<false>(&raw, 4, timeout)) return false;
        value = ntohl(raw);
        return true;
    }
    bool parameter(Bytes& dst, uint8_t type) const {
        uint32_t length;
        if (!read32(length) || length < 2 || length > kMaxParameter) return false;
        dst.insert(dst.end(), {0, 0, 0, 1});
        const auto pos = dst.size();
        dst.resize(pos + length);
        return transfer<false>(dst.data() + pos, length) && !(dst[pos] & 0x80) && (dst[pos] & 31) == type;
    }
};

struct Data {
    const uint8_t* ptr;
    size_t length;
    const uint8_t* data() const { return ptr; }
    size_t size() const { return length; }
};

static OH_AVCapability* hardware() {
    auto* cap = OH_AVCodec_GetCapabilityByCategory(OH_AVCODEC_MIMETYPE_VIDEO_AVC, false, HARDWARE);
    if (!cap || !OH_AVCapability_IsHardware(cap) || !OH_AVCapability_GetName(cap)) return nullptr;
    const int32_t* formats = nullptr;
    uint32_t count = 0;
    if (OH_AVCapability_GetVideoSupportedPixelFormats(cap, &formats, &count) != AV_ERR_OK || !formats)
        return nullptr;
    return std::find(formats, formats + count, AV_PIXEL_FORMAT_NV12) == formats + count ? nullptr : cap;
}

class Decoder {
    Channel io;
    OH_AVCodec* codec = nullptr;
    bool started = false, finished = false, layoutKnown = false;
    Frame frame{};
    Tickets pending;
    uint32_t inputs = 0, outputs = 0;
    Bytes image;
    int32_t error = 0;
    const char* step = "admit";

    bool ok(OH_AVErrCode status) {
        if (status == AV_ERR_OK) return true;
        error = status;
        return false;
    }
    bool configure() {
        step = "create";
        auto* cap = hardware();
        if (!cap || !OH_AVCapability_IsVideoSizeSupported(cap, frame.width, frame.height)) return false;
        codec = OH_VideoDecoder_CreateByName(OH_AVCapability_GetName(cap));
        if (!codec) return false;
        Format f(OH_AVFormat_CreateVideoFormat(OH_AVCODEC_MIMETYPE_VIDEO_AVC, frame.width, frame.height),
                 OH_AVFormat_Destroy);
        step = "configure";
        if (!f || !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_PIXEL_FORMAT, AV_PIXEL_FORMAT_NV12) ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_ENABLE_SYNC_MODE, 1) ||
            !OH_AVFormat_SetIntValue(f.get(), OH_MD_KEY_MAX_INPUT_SIZE, int32_t(kMaxSample)) ||
            !ok(OH_VideoDecoder_Configure(codec, f.get()))) return false;
        step = "prepare";
        if (!ok(OH_VideoDecoder_Prepare(codec))) return false;
        step = "start";
        if (!ok(OH_VideoDecoder_Start(codec))) return false;
        started = true;
        image.resize(size_t(frame.width) * frame.height * 3 / 2);
        return true;
    }
    bool layout() {
        step = "layout";
        Format fmt(OH_VideoDecoder_GetOutputDescription(codec), OH_AVFormat_Destroy);
        if (!fmt) return false;
        auto field = [&](const char* key, int32_t fallback) {
            int32_t value;
            return OH_AVFormat_GetIntValue(fmt.get(), key, &value) ? value : fallback;
        };
        const int32_t format = field(OH_MD_KEY_PIXEL_FORMAT, -1);
        if (format == AV_PIXEL_FORMAT_NV12) frame.pixels = Pixels::NV12;
        else if (format == AV_PIXEL_FORMAT_NV21) frame.pixels = Pixels::NV21;
        else if (format == AV_PIXEL_FORMAT_YUVI420) frame.pixels = Pixels::I420;
        else { error = format; return false; }
        const int32_t w = field(OH_MD_KEY_WIDTH, 0), h = field(OH_MD_KEY_HEIGHT, 0);
        frame.stride = field(OH_MD_KEY_VIDEO_STRIDE, 0);
        frame.rows = field(OH_MD_KEY_VIDEO_SLICE_HEIGHT, 0);
        frame.left = field(OH_MD_KEY_VIDEO_CROP_LEFT, 0);
        frame.top = field(OH_MD_KEY_VIDEO_CROP_TOP, 0);
        const int32_t right = field(OH_MD_KEY_VIDEO_CROP_RIGHT, w - 1);
        const int32_t bottom = field(OH_MD_KEY_VIDEO_CROP_BOTTOM, h - 1);
        frame.full = field(OH_MD_KEY_RANGE_FLAG, 0) == 1;
        VLOG("format %{public}dx%{public}d px=%{public}d stride=%{public}u rows=%{public}u crop=%{public}u,%{public}u..%{public}d,%{public}d",
             w, h, format, frame.stride, frame.rows, frame.left, frame.top, right, bottom);
        layoutKnown = frame.stride && frame.rows && right >= 0 && bottom >= 0 &&
            int64_t(right) + 1 - frame.left == frame.width && int64_t(bottom) + 1 - frame.top == frame.height;
        return layoutKnown;
    }
    bool deliver(OH_AVBuffer* output) {
        step = "output";
        OH_AVCodecBufferAttr a{};
        if (!output || !ok(OH_AVBuffer_GetBufferAttr(output, &a))) return false;
        if (a.flags & AVCODEC_BUFFER_FLAGS_EOS) finished = true;
        if (!a.size && finished) return true;
        if (a.pts <= 0 || a.pts % 1000 || a.pts / 1000 > UINT32_MAX) return false;
        const uint32_t token = uint32_t(a.pts / 1000);
        if (!pending.take(token) || (!layoutKnown && !layout())) return false;
        step = "pack";
        const auto* data = OH_AVBuffer_GetAddr(output);
        const auto available = OH_AVBuffer_GetCapacity(output);
        if (!data || a.offset < 0 || a.size <= 0 || a.size > available ||
            a.offset > available - a.size || !pack(frame, Data{data + a.offset, size_t(a.size)}, image)) {
            VLOG("bad output size=%{public}d offset=%{public}d cap=%{public}d", a.size, a.offset, available);
            return false;
        }
        step = "return";
        if (!io.write32(token) || !io.transfer<true>(image.data(), image.size())) return false;
        if (!outputs++) VLOG("first returned frame %{public}ux%{public}u NV12 bytes=%{public}zu",
                             frame.width, frame.height, image.size());
        return true;
    }
    bool drain(int waitUs, bool final) {
        const auto deadline = Clock::now() + 3250ms;
        while (!finished && !io.closing.load() && Clock::now() < deadline) {
            step = "query-output";
            uint32_t index = 0;
            auto rc = OH_VideoDecoder_QueryOutputBuffer(codec, &index, waitUs);
            if (rc == AV_ERR_STREAM_CHANGED) {
                layoutKnown = false;
                continue;
            }
            if (rc == AV_ERR_TRY_AGAIN_LATER) {
                if (final) continue;
                return true;
            }
            if (!ok(rc)) return false;
            bool delivered = deliver(OH_VideoDecoder_GetOutputBuffer(codec, index));
            if (!ok(OH_VideoDecoder_FreeOutputBuffer(codec, index)) || !delivered) return false;
            if (!final) waitUs = 0;
        }
        return final && finished && pending.empty();
    }
    bool submit(const Bytes& bytes, uint32_t token, uint32_t flags) {
        const auto deadline = Clock::now() + 3100ms;
        while (!io.closing.load() && Clock::now() < deadline) {
            step = "query-input";
            uint32_t index;
            auto rc = OH_VideoDecoder_QueryInputBuffer(codec, &index, 12000);
            if (rc == AV_ERR_TRY_AGAIN_LATER) {
                if (!drain(0, false)) return false;
                continue;
            }
            if (!ok(rc)) return false;
            step = "input";
            auto* buf = OH_VideoDecoder_GetInputBuffer(codec, index);
            if (!buf || OH_AVBuffer_GetCapacity(buf) < int32_t(bytes.size())) return false;
            if (!bytes.empty()) {
                uint8_t* dst = OH_AVBuffer_GetAddr(buf);
                if (!dst) return false;
                std::memcpy(dst, bytes.data(), bytes.size());
            }
            OH_AVCodecBufferAttr a{int64_t(token) * 1000, int32_t(bytes.size()), 0, flags};
            return ok(OH_AVBuffer_SetBufferAttr(buf, &a)) && ok(OH_VideoDecoder_PushInputBuffer(codec, index));
        }
        return false;
    }
public:
    explicit Decoder(Channel channel) : io(channel) {}
    ~Decoder() {
        if (started) OH_VideoDecoder_Stop(codec);
        if (codec) OH_VideoDecoder_Destroy(codec);
        VLOG("close stage=%{public}s error=%{public}d inputs=%{public}u returned=%{public}u eos=%{public}d",
             step, error, inputs, outputs, int(finished));
    }
    void run() {
        constexpr uint8_t admission = 0x81; // H.264 only, no surface or HEVC features
        uint32_t magic = 0;
        Bytes bytes;
        if (!io.transfer<true>(&admission, 1) || !io.read32(magic) || magic != kAvcMagic ||
            !io.read32(frame.width) || !io.read32(frame.height) || !dimensions(frame.width, frame.height) ||
            !io.parameter(bytes, 7) || !io.parameter(bytes, 8) || !configure() ||
            !submit(bytes, 0, AVCODEC_BUFFER_FLAGS_CODEC_DATA) || !io.write32(0)) return;
        while (!io.closing.load()) {
            step = "next";
            uint32_t n, token;
            if (!io.read32(n, 180000)) return;
            if (!n) {
                if (submit({}, 0, AVCODEC_BUFFER_FLAGS_EOS) && drain(20000, true) && io.write32(0))
                    step = "complete";
                return;
            }
            step = "sample";
            if (n > kMaxSample || !io.read32(token) || !pending.put(token)) return;
            bytes.resize(n);
            bool key;
            if (!io.transfer<false>(bytes.data(), n) || !annexSample(bytes, key) ||
                !submit(bytes, token, key ? AVCODEC_BUFFER_FLAGS_SYNC_FRAME : AVCODEC_BUFFER_FLAGS_NONE)) return;
            ++inputs;
            // Delayed pictures retain their own tokens. A zero ends this reply,
            // even if the hardware needs more compressed input to deliver a frame.
            if (!drain(inputs == 1 ? 24000 : 5000, false) || !io.write32(0)) return;
        }
    }
};
} // namespace

bool Link::start(const std::string& home) {
    if (listener >= 0) return false;
    auto* cap = hardware();
    if (!cap) {
        VLOG("No hardware H264 NV12 capability");
        return false;
    }
    path = home + "/avc.sock";
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (path.size() >= sizeof(addr.sun_path)) return false;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    struct stat st{};
    if (!lstat(path.c_str(), &st)) {
        if (!S_ISSOCK(st.st_mode) || st.st_uid != getuid() || st.st_nlink != 1 || unlink(path.c_str())) return false;
    } else if (errno != ENOENT) return false;
    listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (listener < 0 || bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) ||
        lstat(path.c_str(), &st) || !S_ISSOCK(st.st_mode) || st.st_uid != getuid()) {
        VLOG("bind failed errno=%{public}d", errno);
        return false;
    }
    device = st.st_dev;
    inode = st.st_ino;
    if (chmod(path.c_str(), 0600) || listen(listener, 2)) return false;
    const int count = std::clamp(OH_AVCapability_GetMaxSupportedInstances(cap), 1, 2);
    for (int i = 0; i < count; ++i) workers[i] = std::thread(&Link::acceptLoop, this);
    VLOG("ready codec=%{public}s hardware=1 slots=%{public}d", OH_AVCapability_GetName(cap), count);
    return true;
}

void Link::acceptLoop() {
    pthread_setname_np(pthread_self(), "orchard-video");
    while (!closing.load()) {
        pollfd event{listener, POLLIN, 0};
        const int rc = poll(&event, 1, 120);
        if (!rc || (rc < 0 && errno == EINTR)) continue;
        if (rc < 0 || !(event.revents & POLLIN)) break;
        const int fd = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (fd < 0) {
            if (errno == EAGAIN || errno == EINTR || errno == ECONNABORTED) continue;
            break;
        }
        ucred peer{};
        socklen_t len = sizeof(peer);
        if (!getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &len) && len == sizeof(peer) && peer.uid == getuid()) {
            VLOG("client pid=%{public}d", int(peer.pid));
            Decoder({fd, closing}).run();
        }
        close(fd);
    }
}

Link::~Link() {
    closing.store(true);
    for (auto& thread : workers) if (thread.joinable()) thread.join();
    if (listener >= 0) close(listener);
    struct stat st{};
    if (inode && !lstat(path.c_str(), &st) && S_ISSOCK(st.st_mode) && st.st_dev == device &&
        st.st_ino == inode && st.st_uid == getuid()) unlink(path.c_str());
}
} // namespace orchard::video
