// SPDX-License-Identifier: MIT

// The music files of the modified build of Krawall: each one contains a packed module that the game unpacks into RAM
// before it plays it.

#pragma once

#include <cstdint>
#include <vector>

#include "xsflib/mapped_bytes.h"

namespace ntdlib::krawall
{

// A music file of the modified build lists the samples that the game unpacks into RAM before it plays the module: a
// byte of their count, then a byte for each sample's number in the game's table. The module's data follow, packed, at
// the next multiple of 4 (see Unpack()). They end with a byte of the instruments' count and one of the patterns'.
// Before them come the patterns' data, the module's header, the patterns' offsets in the data and the instruments.
// The game's loader turns the offsets into addresses.
struct MusicFile
{
    uint32_t file = 0;
    uint32_t samples = 0;      // the samples that it lists
    std::vector<uint8_t> data; // its module's data, unpacked
    uint32_t module = 0;       // the module's offset in `data`
};

// The most bytes of a module's data: the GBA's EWRAM contains no more.
constexpr uint32_t kMaxModuleData = 0x40000;

// The counts at the end of a module's data.
constexpr uint32_t kModuleDataCounts = 2;

// Unpacks the music file at `file`. Returns false if it isn't one that the game's loader reads.
bool ReadMusicFile(xsflib::MappedBytes image, uint32_t file, MusicFile& music);

// Lays out the module of `music` at `base`. The game's loader does the same at the address that its malloc() gives.
// The patterns' offsets become addresses, and the header gets the address of the instruments.
void PlaceModule(MusicFile& music, uint32_t base);

} // namespace ntdlib::krawall
