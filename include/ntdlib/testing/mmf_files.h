// SPDX-License-Identifier: MIT

// Builders of the files of n-Space's sound engine over MusyX for tests: an MMF file (ntdlib/musyx/mmf.h) and an M3D
// file of effects' settings. The layouts are those of Geist's Fear.mmf and Fear.m3d. The game's loaders read them at
// 0x801738D8 and 0x80170B70 in its main.dol. The offsets are written out here, apart from the library's reader.
//
// An MMF starts with nine big-endian words: the version, the numbers of effects, groups and songs, the number of words
// in the table of song groups, and the sizes of the names, the pool, the project and the sample directory. Bytes 0x24
// to 0x3F hold 0xCC. The four tables, the names, the pool, the project and the sample directory follow from 0x40, each
// on a multiple of 32 bytes. A word of a table is the offset of a name from the start of the names.
//
// An M3D starts with the version and the number of records, in big-endian words. Each record has nine words: the 2D
// volume, the 2D pan, five words of 3D settings, the send to the reverb at +0x18, and two more words.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ntdlib/testing/big_endian_bytes.h"

namespace ntdlib::testing::mmf_files
{

// The contents of a test MMF.
struct MmfContents
{
    uint32_t version = 3;
    std::vector<std::string> effects, groups, songs;
    std::vector<std::pair<std::string, std::string>> song_groups; // a song's name and its group's name
    std::vector<uint8_t> pool, project, sdir;
};

// An MMF file of `contents`. The names follow each other in the order of the tables, each with its zero byte.
inline std::vector<uint8_t> Mmf(const MmfContents& contents)
{
    std::vector<std::string> pair_names;
    for (const auto& [song, group] : contents.song_groups)
    {
        pair_names.push_back(song);
        pair_names.push_back(group);
    }

    // The names, and each table's words.
    BigEndianBytes names;
    std::vector<std::vector<uint32_t>> tables;
    const std::vector<std::string>* const lists[] = {&contents.effects, &contents.groups, &contents.songs, &pair_names};
    for (const std::vector<std::string>* list : lists)
    {
        std::vector<uint32_t>& words = tables.emplace_back();
        for (const std::string& name : *list)
        {
            words.push_back(static_cast<uint32_t>(names.Size()));
            names.Text(name.c_str()).U8(0);
        }
    }

    BigEndianBytes b;
    b.U32(contents.version);
    for (const std::vector<uint32_t>& words : tables)
    {
        b.U32(static_cast<uint32_t>(words.size()));
    }
    b.U32(static_cast<uint32_t>(names.Size()));
    b.U32(static_cast<uint32_t>(contents.pool.size()));
    b.U32(static_cast<uint32_t>(contents.project.size()));
    b.U32(static_cast<uint32_t>(contents.sdir.size()));
    b.Fill(0x40 - b.Size(), 0xCC);
    for (const std::vector<uint32_t>& words : tables)
    {
        b.U32s(words).Align(32);
    }
    b.Append(names.Data()).Align(32);
    b.Append(contents.pool).Align(32);
    b.Append(contents.project).Align(32);
    b.Append(contents.sdir).Align(8);

    return b.Data();
}

// A record of an M3D file: the 2D volume, the 2D pan and the send to the reverb. The 3D words hold 0.
using M3dRecord = std::array<uint32_t, 9>;

inline M3dRecord M3dSettings(uint32_t volume, uint32_t pan, uint32_t reverb)
{
    M3dRecord record{};
    record[0] = volume;
    record[1] = pan;
    record[6] = reverb;

    return record;
}

// An M3D file of version 3 with `records`.
inline std::vector<uint8_t> M3d(const std::vector<M3dRecord>& records)
{
    BigEndianBytes b;
    b.U32(3).U32(static_cast<uint32_t>(records.size()));
    for (const M3dRecord& record : records)
    {
        b.U32s(record);
    }

    return b.Data();
}

} // namespace ntdlib::testing::mmf_files
