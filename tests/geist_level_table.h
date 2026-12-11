// SPDX-License-Identifier: MIT

// The table of levels in Geist's main.dol, for the tests of the readers of Geist's levels.

#pragma once

#include <cstdint>
#include <vector>

#include "ntdlib/testing/big_endian_bytes.h"
#include "ntdlib/testing/dol_files.h"

namespace ntdlib::testing
{

// A main.dol whose table of levels at `table` names the level `first`, then the level `second`. Each entry of the table
// is 20 bytes and starts with the address of the level's name. An entry whose address is 0 ends the table. The names
// follow at `table` + 0x40 and + 0x50.
inline std::vector<uint8_t> GeistLevelTableDol(uint32_t table, const char* first, const char* second)
{
    BigEndianBytes bytes;
    bytes.U32(table + 0x40).PadTo(20).U32(table + 0x50).PadTo(40).U32(0).PadTo(0x40);
    bytes.Text(first).U8(0).PadTo(0x50).Text(second).U8(0);

    return DolWithData(table, bytes.Data());
}

} // namespace ntdlib::testing
