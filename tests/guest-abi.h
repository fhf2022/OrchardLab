// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Minimal data layouts shared by our freestanding iOS test and its own ABI adapter.
struct GuestTime { long seconds; int micros; int padding; };
struct GuestTimebase { unsigned numer, denom; };
