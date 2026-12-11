// SPDX-License-Identifier: MIT

// The tests' writer of the stream table strippedwavheader.bin (ntdlib/rockstar/streams.h), by hand. Its layout comes
// from Grand Theft Auto: Chinatown Wars's table (USA), with literal offsets: a record of 40 bytes for each stream, each
// field little-endian at its offset, and zeros between. It calls none of ntdlib's code of the layout. The library's
// writer is rockstar::StreamTableBytes. A test that reads this file's bytes through the library's reader therefore
// fails on a mistake that the reader and the library's writer share.

#pragma once

#include <cstdint>
#include <vector>

#include "xsflib/bytes.h"

#include "ntdlib/rockstar/streams.h"

namespace ntdlib::testing::rockstar_files
{

// A record of the table, 40 bytes: the fields that streams.h names, at their offsets, and zeros between.
inline std::vector<uint8_t> StreamTableRecord(const ntdlib::rockstar::StreamRecord& record)
{
    std::vector<uint8_t> bytes(40);
    xsflib::StoreLe16(&bytes[0x00], record.format_tag);
    xsflib::StoreLe16(&bytes[0x02], record.channels);
    xsflib::StoreLe32(&bytes[0x04], record.rate);
    xsflib::StoreLe32(&bytes[0x08], record.bytes_per_second);
    xsflib::StoreLe16(&bytes[0x0C], record.block_align);
    xsflib::StoreLe16(&bytes[0x0E], record.bits);
    xsflib::StoreLe32(&bytes[0x10], record.offset);
    xsflib::StoreLe32(&bytes[0x14], record.size);
    xsflib::StoreLe32(&bytes[0x18], record.sector_size);
    xsflib::StoreLe16(&bytes[0x1C], record.adpcm ? 1 : 0);
    xsflib::StoreLe32(&bytes[0x24], record.blocks);

    return bytes;
}

// The table of `records`, in their order.
inline std::vector<uint8_t> StreamTable(const std::vector<ntdlib::rockstar::StreamRecord>& records)
{
    std::vector<uint8_t> table;
    for (const ntdlib::rockstar::StreamRecord& record : records)
    {
        const std::vector<uint8_t> bytes = StreamTableRecord(record);
        table.insert(table.end(), bytes.begin(), bytes.end());
    }

    return table;
}

} // namespace ntdlib::testing::rockstar_files
