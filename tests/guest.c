// SPDX-License-Identifier: GPL-3.0-or-later
// Freestanding iOS command-line program. This file is never compiled for OHOS.
// main returns the sum of two decimal numbers or -1 for invalid input.
#if !defined(__APPLE__) || !defined(__aarch64__)
#error Expected the iOS ARM64 target
#endif
#include "guest-abi.h"
extern int gettimeofday(struct GuestTime*, void*);
extern int mach_timebase_info(struct GuestTimebase*);
extern long write(int, const void*, unsigned long);
extern int getpid(void);
extern int getppid(void);
extern struct GuestFrame* orchard_framebuffer(void);

extern int orchard_draw(struct GuestFrame*, int, const void*);

int main(int argc, const char* const* argv, const char* const* envp, const char* const* apple)
{
    if (argc != 3 || !argv[0] || argv[0][0] != '/' || argv[3] ||
        !envp[0] || envp[0][0] != 'L' || envp[1] ||
        !apple[0] || apple[0][0] != 'e' || apple[1]) return -1;
    int sum = 0;
    for (int i = 1; i <= 2; ++i) {
        const char* p = argv[i];
        if (!p || !*p) return -1;
        int number = 0;
        for (; *p; ++p) {
            if (*p < '0' || *p > '9' || number > 999) return -1;
            number = number * 10 + (*p - '0');
        }
        sum += number;
    }
    struct GuestTime time;
    struct GuestTimebase scale;
    if (gettimeofday(&time, (void*)0) || time.seconds <= 0 ||
        time.micros < 0 || time.micros >= 1000000) return -2;
    if (mach_timebase_info(&scale) || scale.numer != 125 || scale.denom != 3) return -3;
    const int pid = getpid();
    const int parent = getppid();
    if (pid <= 0 || parent <= 0 || pid == parent) return -5;
    char line[6];
    line[5] = '\n';
    int start = 5, rest = sum;
    do {
        line[--start] = (char)('0' + rest % 10);
        rest /= 10;
    } while (rest);
    if (write(1, line + start, sizeof line - start) != (long)(sizeof line - start)) return -6;
    struct GuestFrame* frame = orchard_framebuffer();
    if (!frame) return -4;
    if (orchard_draw(frame, sum, &time)) return -7;
    return sum;
}
