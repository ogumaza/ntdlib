// SPDX-License-Identifier: MIT

// Data compressed with literals only, for tests: the formats with a flag byte before each 8 items, and LZ77 (type
// 0x10). The BIOS of the GBA and the DS and the CX library decompress LZ77. LZO1X streams of literals are in
// lzo1x_literals.h.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ntdlib::testing
{

// Appends `bytes` to `out` as literals: `flag`, whose bits all mark literals, before each 8 bytes.
inline void AppendLiterals(std::vector<uint8_t>& out, const std::vector<uint8_t>& bytes, uint8_t flag)
{
    for (std::size_t at = 0; at < bytes.size(); at += 8)
    {
        out.push_back(flag);
        out.insert(out.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at),
                   bytes.begin() + static_cast<std::ptrdiff_t>(std::min(at + 8, bytes.size())));
    }
}

// `bytes` in LZ77: the type 0x10 and the size, then a flag byte of 0 before each 8 bytes.
inline std::vector<uint8_t> Lz77Literals(const std::vector<uint8_t>& bytes)
{
    std::vector<uint8_t> out = {0x10, static_cast<uint8_t>(bytes.size()), static_cast<uint8_t>(bytes.size() >> 8),
                                static_cast<uint8_t>(bytes.size() >> 16)};
    AppendLiterals(out, bytes, 0);

    return out;
}

} // namespace ntdlib::testing
