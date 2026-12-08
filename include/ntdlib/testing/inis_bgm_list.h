// SPDX-License-Identifier: MIT

// The tests' writer of a list of `data/bgm` of iNiS's rhythm games (ntdlib/inis/song.h), by hand. Its layout comes from
// the lists of Elite Beat Agents (USA): the start and the length in ms, the count of streams and the streams, each a
// little-endian word. It calls none of ntdlib's code of the layout. The library's writer is inis::WriteBgmList. A test
// that reads this file's bytes through the library's reader therefore fails on a mistake that the reader and the
// library's writer share.

#pragma once

#include <cstdint>
#include <vector>

#include "xsflib/bytes.h"

namespace ntdlib::testing::inis_files
{

// A list of `data/bgm`: the start and the length in ms, then the count of streams and the streams.
inline std::vector<uint8_t> BgmList(uint32_t start_ms, uint32_t length_ms, const std::vector<uint32_t>& streams)
{
    std::vector<uint8_t> list;
    xsflib::AppendLe32(list, start_ms);
    xsflib::AppendLe32(list, length_ms);
    xsflib::AppendLe32(list, static_cast<uint32_t>(streams.size()));
    for (const uint32_t stream : streams)
    {
        xsflib::AppendLe32(list, stream);
    }

    return list;
}

} // namespace ntdlib::testing::inis_files
