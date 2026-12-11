// SPDX-License-Identifier: MIT

// The MMF file of n-Space's sound engine over MusyX, in Geist. One MMF holds a game's MusyX pool, project and sample
// directory, with the names of the effects, the groups and the songs. A fourth table names the song group of a song.
// The samples are in a file of their own.
//
// The layout is that of the loader in Geist's main.dol (0x801738D8). A header of nine big-endian words gives the
// version (3), the number of effects, of groups and of songs, the number of words in the table of song groups, and the
// sizes of the names, the pool, the project and the sample directory. The parts follow from 0x40, in that order: the
// four tables of words, the names, the pool, the project and the sample directory. Each part starts on a multiple of
// 32 bytes. A word of a table is the offset of a name from the start of the names. Each name ends with a zero byte.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ntdlib::musyx
{

// An entry of an MMF's table of song groups: a song's name and the name of the group that plays it. A song that the
// table doesn't name takes the group of the song "Default".
struct MmfSongGroup
{
    std::string song;
    std::string group;
};

// The parts of an MMF file. A name's index in its table is the effect's ID, the group's ID or the song's ID. Each name
// keeps the case of the file. The game compares the names of groups and songs in upper case. The pool, the project
// and the sample directory are parts of the file that CutMmf read.
struct Mmf
{
    std::vector<std::string> effects;
    std::vector<std::string> groups;
    std::vector<std::string> songs;
    std::vector<MmfSongGroup> song_groups;
    std::span<const uint8_t> pool;
    std::span<const uint8_t> project;
    std::span<const uint8_t> sdir;
};

// The parts of the MMF file `file`. The game's loader requires version 3. Throws xsflib::FormatError if the file has
// another version, if a part runs past the file's end, or if a name runs past the end of the names.
Mmf CutMmf(std::span<const uint8_t> file);

} // namespace ntdlib::musyx
