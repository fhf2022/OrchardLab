// SPDX-License-Identifier: GPL-3.0-or-later
#include "display.h"
#include <native_buffer/native_buffer.h>
#include <native_window/external_window.h>
#include <hilog/log.h>
#include <poll.h>
#include <unistd.h>
#include <cstring>

namespace orchard::display {
namespace {
OHNativeWindow* window = nullptr;
uint64_t active = 0;

bool connect(uint64_t surface)
{
    if (window && active == surface) return true;
    release(active);
    if (OH_NativeWindow_CreateNativeWindowFromSurfaceId(surface, &window) || !window) return false;
    active = surface;
    constexpr uint64_t usage = NATIVEBUFFER_USAGE_CPU_READ | NATIVEBUFFER_USAGE_CPU_WRITE |
                               NATIVEBUFFER_USAGE_MEM_DMA;
    if (OH_NativeWindow_NativeWindowHandleOpt(window, SET_FORMAT, NATIVEBUFFER_PIXEL_FMT_BGRA_8888) ||
        OH_NativeWindow_NativeWindowHandleOpt(window, SET_USAGE, usage) ||
        OH_NativeWindow_NativeWindowHandleOpt(window, SET_BUFFER_GEOMETRY, ORCHARD_WIDTH, ORCHARD_HEIGHT) ||
        OH_NativeWindow_NativeWindowSetScalingModeV2(window, OH_SCALING_MODE_SCALE_TO_WINDOW_V2) ||
        OH_NativeWindow_NativeWindowHandleOpt(window, SET_TIMEOUT, 12)) {
        release(active);
        return false;
    }
    return true;
}

bool copyRows(OHNativeWindowBuffer* target, const GuestFrame& frame)
{
    const auto* handle = OH_NativeWindow_GetBufferHandleFromNative(target);
    constexpr int rowBytes = sizeof frame.pixels[0];
    if (!handle || handle->width != ORCHARD_WIDTH || handle->height != ORCHARD_HEIGHT ||
        handle->format != NATIVEBUFFER_PIXEL_FMT_BGRA_8888 || handle->stride < rowBytes ||
        handle->size < static_cast<int64_t>(handle->stride) * ORCHARD_HEIGHT) return false;
    OH_NativeBuffer* buffer = nullptr; // Borrowed from target until flush or abort.
    void* pixels = nullptr;
    if (OH_NativeBuffer_FromNativeWindowBuffer(target, &buffer) || !buffer ||
        OH_NativeBuffer_Map(buffer, &pixels)) return false;
    bool valid = pixels != nullptr;
    for (int y = 0; valid && y < ORCHARD_HEIGHT; ++y) {
        auto* out = static_cast<uint8_t*>(pixels) + static_cast<size_t>(y) * handle->stride;
        memcpy(out, frame.pixels[y], rowBytes);
        valid = memcmp(out, frame.pixels[y], rowBytes) == 0;
    }
    return OH_NativeBuffer_Unmap(buffer) == 0 && valid;
}
}

void release(uint64_t surface)
{
    if (window && surface == active) {
        OH_NativeWindow_DestroyNativeWindow(window);
        window = nullptr;
        active = 0;
    }
}

bool present(uint64_t surface, const GuestFrame& frame)
{
    if (!surface || !connect(surface)) {
        OH_LOG_Print(LOG_APP, LOG_ERROR, 0x3100, "OrchardFrame", "surface setup failed");
        return false;
    }
    OHNativeWindowBuffer* target = nullptr;
    int fence = -1;
    const int rc = OH_NativeWindow_NativeWindowRequestBuffer(window, &target, &fence);
    bool ready = !rc && target;
    if (fence >= 0) {
        pollfd item{fence, POLLIN, 0};
        ready = ready && poll(&item, 1, 12) > 0 && (item.revents & POLLIN);
        close(fence);
    }
    const bool copied = ready && copyRows(target, frame);
    if (!copied || OH_NativeWindow_NativeWindowFlushBuffer(window, target, -1, Region{})) {
        if (target) OH_NativeWindow_NativeWindowAbortBuffer(window, target);
        OH_LOG_Print(LOG_APP, LOG_ERROR, 0x3100, "OrchardFrame",
                     "submit failed rc=%{public}d ready=%{public}d copied=%{public}d", rc, ready, copied);
        return false;
    }
    OH_LOG_Print(LOG_APP, LOG_INFO, 0x3100, "OrchardFrame", "BGRA 272x96 verified and submitted");
    return true;
}
} // namespace orchard::display
