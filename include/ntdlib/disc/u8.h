// SPDX-License-Identifier: MIT

// The header of a U8 archive, which the loader of titles reads and game mode writes (WiiBrew's "U8 archive"): the
// magic word, the file system table's offset (0x20, right after the header), the table's size and the offset of the
// first file's data, each a big-endian word.

#pragma once

#include <cstdint>

namespace ntdlib::disc
{

constexpr uint32_t kU8Magic = 0x55AA382D;
constexpr uint32_t kU8HeaderSize = 0x20;

} // namespace ntdlib::disc
