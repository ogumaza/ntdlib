// SPDX-License-Identifier: MIT

// The sound data of Amaze Entertainment's module player (game.h): the file `Sound/SoundData.rom`. The file starts with
// the offsets of kSections tables. Each table contains the file offset of each record of its section, a 32-bit word
// each, and the next table's start ends it. The last table ends at the first record of section 0. The game's sound
// set-up reads the offsets, and the player loads a song's records from the file when it plays the song.
//
// The reader reads what a run of the game's code, its checks and a conversion require: the songs' headers, the
// channels' volumes and pans, the orders (for the 0xFE markers that divide a song into sections) and the lists of
// instruments, samples and patterns, the count of each pattern's rows, the sample descriptors and the samples. The
// other sections contain the instruments, the patterns' rows and the instruments' keyboards and envelopes. The game's
// code reads those, and this reader doesn't.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace ntdlib::amaze
{

// The file's path in the file system (ntr::Rom::Find).
inline constexpr const char* kSoundDataPath = "Sound/SoundData.rom";

constexpr std::size_t kSections = 10;

// The sections that the reader reads.
constexpr std::size_t kSongSection = 0;
constexpr std::size_t kSampleInfoSection = 2;
constexpr std::size_t kPatternSection = 3;
constexpr std::size_t kSampleSection = 4;

// The orders' markers: 0xFE (+++) divides the song into sections, and 0xFF (---) ends the orders.
constexpr uint8_t kSectionMarker = 0xFE;
constexpr uint8_t kEndMarker = 0xFF;

// A song's header, 12 bytes. The game's loader keeps at most 100 instruments, 100 samples and 64 channels.
struct SongHeader
{
    uint8_t global_volume = 0; // 128 for full level
    uint8_t tempo = 0;         // the player ticks every 150 / tempo VBlanks
    uint8_t speed = 0;         // the ticks of a row
    uint8_t flags = 0;         // Impulse Tracker's flags: stereo, instruments, linear slides, old effects
    uint8_t order_count = 0;   // with the 0xFF that ends them
    uint8_t instrument_count = 0;
    uint8_t sample_count = 0;
    uint8_t pattern_count = 0;
    uint16_t extra = 0; // the halfword at 8, which the loader keeps in the player's record. Every song has 0.
    uint8_t channel_count = 0;
};

constexpr std::size_t kSongHeaderBytes = 12;

// A song: its header, a volume (0 to 64) and a pan (0 to 64) for each channel, the orders, and the records of its
// instruments, samples and patterns. An order is an index into `patterns`. A sample's entry is 0xFFFF for an
// instrument's slot without a sample.
struct Song
{
    SongHeader header;
    std::vector<uint8_t> volumes;
    std::vector<uint8_t> pans;
    std::vector<uint8_t> orders;
    std::vector<uint16_t> instruments;
    std::vector<uint16_t> samples;
    std::vector<uint16_t> patterns; // records of kPatternSection

    // The count of the 0xFE markers in the orders before the 0xFF. Section n of the song starts after the nth marker.
    int Markers() const;
};

// A sample descriptor, 36 bytes: the sample, the flags and the default volume, then the sample's length and its loop
// in words of the sample's data after its header, and its rate.
struct SampleInfo
{
    uint32_t sample = 0; // the sample's record in kSampleSection
    uint16_t flags = 0;
    uint16_t volume = 0; // 0 to 64
    uint32_t length = 0;
    uint32_t loop_start = 0;
    uint32_t loop_end = 0;
    uint32_t rate = 0; // in Hz

    bool Loops() const
    {
        return (flags & kLoopFlag) != 0;
    }

    // The flag of a sample that loops.
    static constexpr uint16_t kLoopFlag = 0x1000;
};

constexpr std::size_t kSampleInfoBytes = 36;

class SoundData
{
public:
    // Reads the tables of `file`, which has to outlive the object. Throws xsflib::FormatError for a file whose tables
    // don't fit in it, or whose records are outside it.
    explicit SoundData(std::span<const uint8_t> file);

    std::span<const uint8_t> File() const;

    // The count of the records of section `section`.
    std::size_t Count(std::size_t section) const;

    // The bytes of record `index` of section `section`: from its offset to the next offset of any record or table, or
    // to the file's end. Throws std::out_of_range for a record that the section doesn't have.
    std::span<const uint8_t> Record(std::size_t section, std::size_t index) const;

    // Song `index`. Throws std::out_of_range for a song that the file doesn't have, and xsflib::FormatError for a
    // record too short for its header, its channels, its orders and its lists.
    Song ReadSong(std::size_t index) const;

    // The count of the rows of pattern `index`: the byte after the record's 32-bit size, plus 1. Throws as ReadSong
    // does.
    int PatternRows(std::size_t index) const;

    // Sample descriptor `index`. Throws as ReadSong does.
    SampleInfo ReadSampleInfo(std::size_t index) const;

    // The data of sample `index`: IMA-ADPCM after the SDK's 4-byte header (the first sample and the step's index).
    // Throws std::out_of_range for a sample that the file doesn't have.
    std::span<const uint8_t> Sample(std::size_t index) const;

private:
    std::span<const uint8_t> file_;
    std::array<std::vector<uint32_t>, kSections> tables_;
    std::vector<uint32_t> starts_; // every table's and every record's offset, in order, and the file's size
};

// The samples that a run's PCM set-ups play, by their addresses in main memory. The game loads a sample's data without
// the bytes that its record has after the played points. The sample whose bytes match the memory longest from the
// address, at least its first kHeadBytes, is the one. Samples that match as long have the same bytes, and the first
// counts.
class SampleMap
{
public:
    // The bytes of a sample, or all of a shorter one, that have to match.
    static constexpr std::size_t kHeadBytes = 256;

    // A map of the samples of `sound_data`, which has to outlive it.
    explicit SampleMap(const SoundData& sound_data);

    // The number of the sample at `address` in `memory`, a copy of main memory (ntr/main_memory.h). Nothing when no
    // sample is there.
    std::optional<uint32_t> Number(std::span<const uint8_t> memory, uint32_t address);

private:
    const SoundData& sound_data_;
    std::map<uint32_t, std::optional<uint32_t>> numbers_;
};

} // namespace ntdlib::amaze
