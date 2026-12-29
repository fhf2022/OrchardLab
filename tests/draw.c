// SPDX-License-Identifier: GPL-3.0-or-later
// A separate, self-contained iOS ARM64 dynamic library with one export.
#if !defined(__APPLE__) || !defined(__aarch64__)
#error Expected the iOS ARM64 target
#endif
#include "guest-abi.h"

// Seven-segment display rendered entirely by the iOS target, with no fonts
// or external data. Each cell is 52 pixels wide, aligned to the frame center.
int orchard_draw(struct GuestFrame* frame, int value, const void* callerLocal)
{
    // Both images must execute on the same, downward-growing guest stack.
    const volatile int marker = value;
    const unsigned long here = (unsigned long)&marker;
    const unsigned long parent = (unsigned long)callerLocal;
    if (!frame || value < 0 || value > 19998 || parent <= here || parent - here > 4096) return -1;
    for (int y = 0; y < ORCHARD_HEIGHT; ++y)
        for (int x = 0; x < ORCHARD_WIDTH; ++x) frame->pixels[y][x] = ORCHARD_DARK;
    int count = 1;
    for (int v = value; v >= 10; v /= 10) ++count;
    int left = (ORCHARD_WIDTH + count * 52) / 2 - 52;
    for (int i = 0; i < count; i++, left -= 52, value /= 10) {
        const int d = value % 10;
        const int top = d != 1 && d != 4;
        const int middle = d != 0 && d != 1 && d != 7;
        const int bottom = top && d != 7;
        const int upperLeft = d == 0 || d == 4 || d == 5 || d == 6 || d == 8 || d == 9;
        const int upperRight = d != 5 && d != 6;
        const int lowerLeft = d == 0 || d == 2 || d == 6 || d == 8;
        const int lowerRight = d != 2;
        for (int y = 6; y < 90; ++y) {
            for (int x = 4; x < 48; ++x) {
                int lit;
                if (y < 15 || (y >= 44 && y < 52) || y >= 81) {
                    lit = x >= 9 && x < 43 && (y < 15 ? top : y < 52 ? middle : bottom);
                } else {
                    lit = (x < 13 && (y < 44 ? upperLeft : lowerLeft)) ||
                          (x >= 39 && (y < 44 ? upperRight : lowerRight));
                }
                if (lit) frame->pixels[y][left + x] = ORCHARD_LIGHT;
            }
        }
    }
    return 0;
}
