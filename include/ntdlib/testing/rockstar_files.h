// SPDX-License-Identifier: MIT

// A cartridge image with the file container ROM.TOC and ROM.WAD (ntdlib/rockstar/wad.h), its streams and their table
// (ntdlib/rockstar/streams.h), for the tests of the library and of the programs that use it. No game data. It writes
// the index and the table with the tests' writers, rockstar_toc.h and rockstar_stream_table.h.

#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "ntdlib/rockstar/streams.h"
#include "ntdlib/rounding.h"
#include "ntdlib/testing/nds_files.h"
#include "ntdlib/testing/rockstar_stream_table.h"
#include "ntdlib/testing/rockstar_toc.h"

namespace ntdlib::testing::rockstar_files
{

using Bytes = std::vector<uint8_t>;

// The hashes of the names that the tests use (rockstar::NameHash), in the order of the index.
inline constexpr uint32_t kUtilityHash = 0xB179AF;     // utility.bin
inline constexpr uint32_t kStreamTableHash = 0xBDBAC8; // strippedwavheader.bin
inline constexpr uint32_t kStreamFileHash = 0xF9AB08;  // strippedwav.bin

// A cartridge image with the container in its root, as Grand Theft Auto: Chinatown Wars lays it out. ROM.WAD holds
// strippedwav.bin (`streams`) at 0, strippedwavheader.bin (the table of `records`) on the next 512 bytes, then
// utility.bin (`other`) on the next 512, with zeros between. `game.pak` (`after`) follows ROM.WAD in the file system.
// The image's files are ROM.TOC, ROM.WAD and game.pak, in that order. The ARM9 binary at 0x02000000 is `arm9`, such as
// the bytes of testing/game_words.h's CodeWithWords with the words of the game's row (rockstar/game.h).
inline Bytes StreamImage(const Bytes& streams, const std::vector<ntdlib::rockstar::StreamRecord>& records,
                         const Bytes& arm9 = nds_files::Image{}.arm9, const Bytes& other = Bytes(0x40, 0x5A),
                         const Bytes& after = Bytes(0x300, 0xA5))
{
    const Bytes table = StreamTable(records);
    const uint32_t table_at = AlignUp(static_cast<uint32_t>(streams.size()), 512);
    const uint32_t other_at = AlignUp(table_at + static_cast<uint32_t>(table.size()), 512);
    Bytes wad(other_at + other.size(), 0);
    std::copy(streams.begin(), streams.end(), wad.begin());
    std::copy(table.begin(), table.end(), wad.begin() + table_at);
    std::copy(other.begin(), other.end(), wad.begin() + other_at);

    const std::vector<uint32_t> sizes = {static_cast<uint32_t>(streams.size()), static_cast<uint32_t>(table.size()),
                                         static_cast<uint32_t>(other.size())};
    const std::vector<TocRecord> toc = {
        {.hash = kUtilityHash, .offset = other_at, .size_index = 2},
        {.hash = kStreamTableHash, .offset = table_at, .size_index = 1},
        {.hash = kStreamFileHash, .offset = 0, .size_index = 0},
    };

    nds_files::Image spec;
    spec.game_code = "YGXE";
    spec.arm9 = arm9;
    spec.files = {{"ROM.TOC", Toc(toc, sizes)}, {"ROM.WAD", wad}, {"game.pak", after}};

    return nds_files::BuildImage(spec).first;
}

} // namespace ntdlib::testing::rockstar_files
