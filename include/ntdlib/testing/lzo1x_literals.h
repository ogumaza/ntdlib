// SPDX-License-Identifier: MIT

// A writer of LZO1X streams that hold their bytes as literals only, for tests that require compressed data. The
// encoding comes from "LZO stream format as understood by Linux's LZO decompressor" (Documentation/staging/lzo.rst in
// the Linux kernel's source). A stream of 1 to 3 bytes starts with 17 + the count. A longer stream starts with a run of
// literals in state 0: 0000LLLL, with 3 + L bytes for L from 1 to 15. For more than 18 bytes, L is 0, and the bytes
// after the instruction give the rest of the count: each byte of 0 adds 255, and the first other byte adds its value,
// to 18. The document allows the first byte's count up to 238. The writer uses it only for 1 to 3 bytes, and the run of
// literals covers every larger count. The end marker follows the literals: 0x11 0x00 0x00, a repeat from 16384 back.
// An empty stream is the end marker alone.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ntdlib::testing
{

// A raw LZO1X stream that holds `bytes` as literals, then the end marker. DecompressLzo1x(stream, bytes.size()) gives
// `bytes`.
inline std::vector<uint8_t> Lzo1xLiterals(const std::vector<uint8_t>& bytes)
{
    constexpr std::size_t kFirstByteBias = 17;
    constexpr std::size_t kFirstByteMost = 3;
    constexpr std::size_t kRunBias = 3;
    constexpr std::size_t kFieldMost = 15;
    constexpr std::size_t kContinued = 255;

    const std::size_t count = bytes.size();
    std::vector<uint8_t> stream;
    stream.reserve(count + count / kContinued + 6);
    if (count > kRunBias + kFieldMost)
    {
        stream.push_back(0x00);
        std::size_t rest = count - kRunBias - kFieldMost;
        for (; rest > kContinued; rest -= kContinued)
        {
            stream.push_back(0x00);
        }

        stream.push_back(static_cast<uint8_t>(rest));
    }
    else if (count > kFirstByteMost)
    {
        stream.push_back(static_cast<uint8_t>(count - kRunBias));
    }
    else if (count > 0)
    {
        stream.push_back(static_cast<uint8_t>(kFirstByteBias + count));
    }

    stream.insert(stream.end(), bytes.begin(), bytes.end());
    stream.insert(stream.end(), {0x11, 0x00, 0x00});

    return stream;
}

} // namespace ntdlib::testing
