// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Minimal data layouts shared by our freestanding iOS test and its own ABI adapter.
struct GuestTime { long seconds; int micros; int padding; };
struct GuestTimebase { unsigned numer, denom; };

// BGRA8888, top row first. The native window may have a wider row stride.
enum { ORCHARD_WIDTH = 272, ORCHARD_HEIGHT = 96 };
#define ORCHARD_DARK 0xff123d34u
#define ORCHARD_LIGHT 0xffd4ff97u
struct GuestFrame {
    unsigned pixels[ORCHARD_HEIGHT][ORCHARD_WIDTH];
};
