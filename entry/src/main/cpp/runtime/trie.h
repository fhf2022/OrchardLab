// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "bytes.h"

namespace orchard::runtime {
enum class Match { Found, Missing, Malformed };
bool number(Bytes bytes, size_t& offset, uint64_t& value);
Match terminal(Bytes trie, std::string_view key, Bytes& result);
}
