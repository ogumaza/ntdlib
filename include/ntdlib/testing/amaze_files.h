// SPDX-License-Identifier: MIT

// The sound data of Amaze Entertainment's module player for tests (amaze/sound_data.h): a writer of `SoundData.rom`
// files with songs, sample descriptors, patterns and samples. The layout is the one of LEGO Star Wars II's file: ten
// words with the offsets of the sections' tables at 0, the tables from 0x28 on, then the records. The offsets of the
// fields are literal. The writer uses none of the reader's layout code. No game data.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "xsflib/bytes.h"

namespace ntdlib::testing::amaze_files
{

using Bytes = std::vector<uint8_t>;

// A song's record: the 12 bytes of its header, a volume and a pan for each channel, the orders, then the lists of its
// instruments, samples and patterns, a halfword for each.
struct TestSong
{
    uint8_t global_volume = 128;
    uint8_t tempo = 125;
    uint8_t speed = 6;
    uint8_t flags = 0x0D;
    uint16_t extra = 0;
    std::vector<uint8_t> volumes = {64, 64};
    std::vector<uint8_t> pans = {16, 48};
    std::vector<uint8_t> orders = {0, 0xFF};
    std::vector<uint16_t> instruments;
    std::vector<uint16_t> samples;
    std::vector<uint16_t> patterns;
};

// A sample descriptor's 36 bytes: the sample, the flags, the default volume, the length and the loop in words, the
// rate, then 12 bytes of 0.
struct TestSampleInfo
{
    uint32_t sample = 0;
    uint16_t flags = 0;
    uint16_t volume = 64;
    uint32_t length = 0;
    uint32_t loop_start = 0;
    uint32_t loop_end = 0;
    uint32_t rate = 22050;
};

inline Bytes SongRecord(const TestSong& song)
{
    Bytes record = {song.global_volume,
                    song.tempo,
                    song.speed,
                    song.flags,
                    static_cast<uint8_t>(song.orders.size()),
                    static_cast<uint8_t>(song.instruments.size()),
                    static_cast<uint8_t>(song.samples.size()),
                    static_cast<uint8_t>(song.patterns.size())};
    xsflib::AppendLe16(record, song.extra);
    record.push_back(static_cast<uint8_t>(song.volumes.size()));
    record.push_back(0);
    record.insert(record.end(), song.volumes.begin(), song.volumes.end());
    record.insert(record.end(), song.pans.begin(), song.pans.end());
    record.insert(record.end(), song.orders.begin(), song.orders.end());
    for (const std::vector<uint16_t>* list : {&song.instruments, &song.samples, &song.patterns})
    {
        for (const uint16_t entry : *list)
        {
            xsflib::AppendLe16(record, entry);
        }
    }

    return record;
}

inline Bytes SampleInfoRecord(const TestSampleInfo& info)
{
    Bytes record;
    xsflib::AppendLe32(record, info.sample);
    xsflib::AppendLe16(record, info.flags);
    xsflib::AppendLe16(record, info.volume);
    xsflib::AppendLe32(record, info.length);
    xsflib::AppendLe32(record, info.loop_start);
    xsflib::AppendLe32(record, info.loop_end);
    xsflib::AppendLe32(record, info.rate);
    record.resize(36, 0);

    return record;
}

// A pattern's record of section 3: the record's size in a word, then the count of its rows less 1. The record has no
// rows: no reader reads them.
inline Bytes PatternRecord(int rows)
{
    Bytes record;
    xsflib::AppendLe32(record, 5);
    record.push_back(static_cast<uint8_t>(rows - 1));

    return record;
}

// The file with `sections[s]` as the records of section s, in the order of the sections. A section with no records
// has an empty table.
inline Bytes SoundDataFile(const std::array<std::vector<Bytes>, 10>& sections)
{
    std::size_t tables = 0x28;
    std::array<std::size_t, 10> table_at = {};
    for (std::size_t s = 0; s < sections.size(); s++)
    {
        table_at[s] = tables;
        tables += 4 * sections[s].size();
    }

    Bytes file(tables, 0);
    for (std::size_t s = 0; s < sections.size(); s++)
    {
        xsflib::StoreLe32(&file[4 * s], static_cast<uint32_t>(table_at[s]));
        for (std::size_t r = 0; r < sections[s].size(); r++)
        {
            xsflib::StoreLe32(&file[table_at[s] + 4 * r], static_cast<uint32_t>(file.size()));
            file.insert(file.end(), sections[s][r].begin(), sections[s][r].end());
        }
    }

    return file;
}

// The file with `songs` in section 0, `infos` in section 2 and `samples` in section 4.
inline Bytes SoundDataFile(const std::vector<TestSong>& songs, const std::vector<TestSampleInfo>& infos,
                           const std::vector<Bytes>& samples)
{
    std::array<std::vector<Bytes>, 10> sections;
    for (const TestSong& song : songs)
    {
        sections[0].push_back(SongRecord(song));
    }
    for (const TestSampleInfo& info : infos)
    {
        sections[2].push_back(SampleInfoRecord(info));
    }
    sections[4] = samples;

    return SoundDataFile(sections);
}

} // namespace ntdlib::testing::amaze_files
