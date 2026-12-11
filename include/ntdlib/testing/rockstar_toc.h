// SPDX-License-Identifier: MIT

// The tests' writer of the index ROM.TOC of the file container ROM.TOC and ROM.WAD (ntdlib/rockstar/wad.h), by hand.
// Its layout comes from Grand Theft Auto: Chinatown Wars's ROM.TOC (USA), with literal offsets: the count of the
// records' bytes, the 8-byte records (a 24-bit hash, a 24-bit offset in units of 256 bytes and a 16-bit size index),
// the count of sizes and the 32-bit sizes, each little-endian. It calls none of ntdlib's code of the layout. The
// library's writer is rockstar::IndexBytes. A test that reads this file's bytes through the library's reader therefore
// fails on a mistake that the reader and the library's writer share.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "xsflib/bytes.h"

namespace ntdlib::testing::rockstar_files
{

// A record of an index: a 24-bit hash, an offset in ROM.WAD and an index into the table of sizes.
struct TocRecord
{
    uint32_t hash = 0;
    uint32_t offset = 0; // in bytes, a multiple of 256
    uint16_t size_index = 0;
};

// An index file of `records`, in their order, and `sizes`.
inline std::vector<uint8_t> Toc(const std::vector<TocRecord>& records, const std::vector<uint32_t>& sizes)
{
    std::vector<uint8_t> toc(4 + 8 * records.size() + 4 + 4 * sizes.size());
    xsflib::StoreLe32(&toc[0], static_cast<uint32_t>(8 * records.size()));
    std::size_t at = 4;
    for (const TocRecord& record : records)
    {
        const uint32_t units = record.offset / 256;
        toc[at] = static_cast<uint8_t>(record.hash);
        toc[at + 1] = static_cast<uint8_t>(record.hash >> 8);
        toc[at + 2] = static_cast<uint8_t>(record.hash >> 16);
        toc[at + 3] = static_cast<uint8_t>(units);
        toc[at + 4] = static_cast<uint8_t>(units >> 8);
        toc[at + 5] = static_cast<uint8_t>(units >> 16);
        xsflib::StoreLe16(&toc[at + 6], record.size_index);
        at += 8;
    }

    xsflib::StoreLe32(&toc[at], static_cast<uint32_t>(sizes.size()));
    at += 4;
    for (const uint32_t size : sizes)
    {
        xsflib::StoreLe32(&toc[at], size);
        at += 4;
    }

    return toc;
}

} // namespace ntdlib::testing::rockstar_files
