// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "guest-abi.h"
#include <cstdint>

namespace orchard::display {
// All window operations are serialized by the ArkUI thread.
bool present(uint64_t surface, const GuestFrame& frame);
void release(uint64_t surface);
}
