// SPDX-License-Identifier: MIT

// Bytes for the tests' files whose contents don't matter, only their place: each byte differs from the bytes beside it,
// so that a byte out of place shows.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ntdlib::testing
{

// `size` bytes in which byte i is `first` + i * `step`, cut to 8 bits.
inline std::vector<uint8_t> BytePattern(std::size_t size, uint32_t first, uint32_t step)
{
    std::vector<uint8_t> bytes(size);
    for (std::size_t i = 0; i < size; i++)
    {
        bytes[i] = static_cast<uint8_t>(first + i * step);
    }

    return bytes;
}

} // namespace ntdlib::testing
