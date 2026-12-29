// SPDX-License-Identifier: GPL-3.0-or-later
// A tiny, bounded printf for the pinned upstream hello test. Compiled for
// the iOS ABI, including its stack-based variadic calling convention.
#if !defined(__APPLE__) || !defined(__aarch64__)
#error Expected the iOS ARM64 target
#endif
#include <stdio.h>
#include <unistd.h>

int printf(const char* fmt, ...)
{
    char output[96];
    unsigned used = 0;
    __builtin_va_list args;
    __builtin_va_start(args, fmt);
    while (*fmt) {
        if (used == sizeof output) goto invalid;
        if (*fmt != '%') {
            output[used++] = *fmt++;
            continue;
        }
        ++fmt;
        if (*fmt == 'd') {
            int value = __builtin_va_arg(args, int);
            if (value < 0) output[used++] = '-';
            unsigned n = value < 0 ? 0u - (unsigned)value : (unsigned)value;
            char digits[10];
            unsigned count = 0;
            do {
                digits[count++] = (char)('0' + n % 10);
                n /= 10;
            } while (n);
            if (count > sizeof output - used) goto invalid;
            while (count) output[used++] = digits[--count];
        } else if (*fmt == 's') {
            const char* text = __builtin_va_arg(args, const char*);
            if (!text) goto invalid;
            while (*text) {
                if (used == sizeof output) goto invalid;
                output[used++] = *text++;
            }
        } else if (*fmt == '%') output[used++] = '%';
        else goto invalid;
        ++fmt;
    }
    __builtin_va_end(args);
    return write(1, output, used) == (long)used ? (int)used : -1;
invalid:
    __builtin_va_end(args);
    return -1;
}
