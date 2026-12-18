// SPDX-License-Identifier: MIT

#include "ntdlib/amaze/sound_data.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/binary.h"

#include "ntdlib/ntr/main_memory.h"

namespace ntdlib::amaze
{

namespace
{

// The places in a sample descriptor.
constexpr std::size_t kInfoFlags = 4;
constexpr std::size_t kInfoVolume = 6;
constexpr std::size_t kInfoLength = 8;
constexpr std::size_t kInfoLoopStart = 12;
constexpr std::size_t kInfoLoopEnd = 16;
constexpr std::size_t kInfoRate = 20;

// The places in a song's header.
constexpr std::size_t kHeaderExtra = 8;
constexpr std::size_t kHeaderChannels = 10;

// The byte of a pattern's record that gives its rows less 1, after the record's size.
constexpr std::size_t kPatternRows = 4;

} // namespace

int Song::Markers() const
{
    const auto end = std::find(orders.begin(), orders.end(), kEndMarker);

    return static_cast<int>(std::count(orders.begin(), end, kSectionMarker));
}

SoundData::SoundData(std::span<const uint8_t> file) : file_(file)
{
    const xsflib::Reader reader(file);
    std::array<uint32_t, kSections + 1> starts = {};
    for (std::size_t s = 0; s < kSections; s++)
    {
        starts[s] = reader.U32(4 * s);
    }

    // The last table ends at the first record of section 0.
    starts[kSections] = reader.U32(starts[0]);
    for (std::size_t s = 0; s < kSections; s++)
    {
        if (starts[s + 1] < starts[s] || (starts[s + 1] - starts[s]) % 4 != 0)
        {
            throw xsflib::FormatError("the table of section " + std::to_string(s) + " of the sound data is damaged");
        }

        for (uint32_t at = starts[s]; at < starts[s + 1]; at += 4)
        {
            const uint32_t offset = reader.U32(at);
            if (offset > file.size())
            {
                throw xsflib::FormatError("a record of section " + std::to_string(s) +
                                          " of the sound data is outside the file");
            }
            tables_[s].push_back(offset);
            starts_.push_back(offset);
        }
        starts_.push_back(starts[s]);
    }

    starts_.push_back(static_cast<uint32_t>(file.size()));
    std::sort(starts_.begin(), starts_.end());
}

std::span<const uint8_t> SoundData::File() const
{
    return file_;
}

std::size_t SoundData::Count(std::size_t section) const
{
    return tables_.at(section).size();
}

std::span<const uint8_t> SoundData::Record(std::size_t section, std::size_t index) const
{
    // The file's size is the last start, so a record at the file's end ends there.
    const uint32_t offset = tables_.at(section).at(index);
    const auto next = std::upper_bound(starts_.begin(), starts_.end(), offset);
    const uint32_t end = next == starts_.end() ? offset : *next;

    return file_.subspan(offset, end - offset);
}

Song SoundData::ReadSong(std::size_t index) const
{
    const xsflib::Reader reader(Record(kSongSection, index));
    Song song;
    SongHeader& h = song.header;
    h.global_volume = reader.U8(0);
    h.tempo = reader.U8(1);
    h.speed = reader.U8(2);
    h.flags = reader.U8(3);
    h.order_count = reader.U8(4);
    h.instrument_count = reader.U8(5);
    h.sample_count = reader.U8(6);
    h.pattern_count = reader.U8(7);
    h.extra = reader.U16(kHeaderExtra);
    h.channel_count = reader.U8(kHeaderChannels);

    // The volumes, the pans and the orders follow the header, a byte each.
    const std::span<const uint8_t> volumes = reader.Sub(kSongHeaderBytes, h.channel_count);
    const std::span<const uint8_t> pans = reader.Sub(kSongHeaderBytes + h.channel_count, h.channel_count);
    const std::span<const uint8_t> orders =
        reader.Sub(kSongHeaderBytes + 2 * static_cast<std::size_t>(h.channel_count), h.order_count);
    song.volumes.assign(volumes.begin(), volumes.end());
    song.pans.assign(pans.begin(), pans.end());
    song.orders.assign(orders.begin(), orders.end());

    // The lists of the instruments, the samples and the patterns follow the orders, a halfword each.
    std::size_t at = kSongHeaderBytes + 2 * static_cast<std::size_t>(h.channel_count) + h.order_count;
    for (const auto& [list, count] :
         {std::pair{&song.instruments, h.instrument_count}, std::pair{&song.samples, h.sample_count},
          std::pair{&song.patterns, h.pattern_count}})
    {
        reader.Sub(at, std::size_t{count} * 2);
        for (uint8_t i = 0; i < count; i++, at += 2)
        {
            list->push_back(reader.U16(at));
        }
    }

    return song;
}

int SoundData::PatternRows(std::size_t index) const
{
    const xsflib::Reader reader(Record(kPatternSection, index));

    return reader.U8(kPatternRows) + 1;
}

SampleInfo SoundData::ReadSampleInfo(std::size_t index) const
{
    const xsflib::Reader reader(Record(kSampleInfoSection, index));
    reader.Sub(0, kSampleInfoBytes);

    return {.sample = reader.U32(0),
            .flags = reader.U16(kInfoFlags),
            .volume = reader.U16(kInfoVolume),
            .length = reader.U32(kInfoLength),
            .loop_start = reader.U32(kInfoLoopStart),
            .loop_end = reader.U32(kInfoLoopEnd),
            .rate = reader.U32(kInfoRate)};
}

std::span<const uint8_t> SoundData::Sample(std::size_t index) const
{
    return Record(kSampleSection, index);
}

SampleMap::SampleMap(const SoundData& sound_data) : sound_data_(sound_data)
{
}

std::optional<uint32_t> SampleMap::Number(std::span<const uint8_t> memory, uint32_t address)
{
    if (const auto it = numbers_.find(address); it != numbers_.end())
    {
        return it->second;
    }

    std::optional<uint32_t> found;
    std::size_t longest = 0;
    for (std::size_t i = 0; i < sound_data_.Count(kSampleSection); i++)
    {
        const std::span<const uint8_t> sample = sound_data_.Sample(i);
        std::size_t matched = 0;
        while (matched < sample.size() && ntr::InMainMemory(memory, address + static_cast<uint32_t>(matched)) &&
               memory[address - ntr::kMainMemory + matched] == sample[matched])
        {
            matched++;
        }

        if (matched >= std::min(kHeadBytes, sample.size()) && matched > longest)
        {
            found = static_cast<uint32_t>(i);
            longest = matched;
        }
    }

    numbers_[address] = found;

    return found;
}

} // namespace ntdlib::amaze
