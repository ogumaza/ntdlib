// SPDX-License-Identifier: MIT

// What an encoder of a driver's commands gives.

#pragma once

#include <cstdint>
#include <vector>

namespace ntdlib::commands
{

// The bytes of a sequence, and each item's offset in them. `offsets` has one more entry than the sequence has items:
// the end.
struct Encoded
{
    std::vector<uint8_t> bytes;
    std::vector<uint32_t> offsets;
};

} // namespace ntdlib::commands
