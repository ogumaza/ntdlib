// SPDX-License-Identifier: MIT

// The streams of the container's file `strippedwav.bin` (wad.h) and their table, the file `strippedwavheader.bin`. The
// facts come from the ARM9 code of Grand Theft Auto: Chinatown Wars (USA): the stream manager's set-up 0x02014FB0 and
// its update 0x020151C8, which plays the radio stations and the other streams.
//
// The table has a record of 40 bytes for each stream, in the order of the streams' numbers: a 16-bit format tag, the
// 16-bit count of channels, the 32-bit sample rate, the 32-bit bytes a second, the 16-bit block alignment and the
// 16-bit bits of a sample, then the stream's 32-bit offset in strippedwav.bin (0x10), its 32-bit size (0x14), the size
// rounded up to a sector of 512 bytes (0x18), a 16-bit flag for IMA-ADPCM (0x1C), and the stream's count of IMA-ADPCM
// blocks less 12 (0x24). A stream starts on a sector.
//
// A stream of IMA-ADPCM is a run of blocks of 0x804 bytes, each of 4,096 samples: the block's first sample (16 bits)
// and step index (8 bits, then 8 bits of 0), and 2,048 bytes of nibbles for the other 4,095 (PlayedSamples gives their
// order). The game decodes each block, and keeps the high byte of each sample in a buffer that a hardware channel plays
// as 8-bit PCM. Another stream is 8-bit PCM, which a channel plays as stored.
//
// The update reads a stream in chunks: 12 blocks of IMA-ADPCM (49,152 samples) or 0x18000 bytes of PCM (98,304
// samples), and the channel plays each chunk as its data comes in. A pass of a stream plays whole chunks from the
// stream's start. A pass of IMA-ADPCM plays every chunk that ends within the stream's size: runs of the game on
// ntdlib's DS show passes of 286 chunks (stream 0) and 189 chunks (stream 11). The next pass starts at a block that the
// manager works out from the game's clock (0x02015688). The same runs started it 3 and 11 blocks in. Before the update
// reads a chunk of PCM, it goes back to the stream's start when the chunk would end past the size at 0x18 (0x02015464
// to 0x02015472).

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "xsflib/known_bugs.h"

#include "ntdlib/ntr/rom.h"

namespace ntdlib::rockstar
{

// The container's files of the streams and of their table.
inline constexpr std::string_view kStreamFile = "strippedwav.bin";
inline constexpr std::string_view kStreamTableFile = "strippedwavheader.bin";

// An IMA-ADPCM block: its bytes, its samples and the bytes of its header.
inline constexpr uint32_t kAdpcmBlockBytes = 0x804;
inline constexpr uint32_t kAdpcmBlockSamples = 4096;
inline constexpr uint32_t kAdpcmHeaderBytes = 4;

// The samples of a chunk that the update reads at once: 12 blocks of IMA-ADPCM, or 0x18000 bytes of 8-bit PCM.
inline constexpr uint32_t kAdpcmChunkBlocks = 12;
inline constexpr uint32_t kAdpcmChunkSamples = kAdpcmChunkBlocks * kAdpcmBlockSamples;
inline constexpr uint32_t kAdpcmChunkBytes = kAdpcmChunkBlocks * kAdpcmBlockBytes;
inline constexpr uint32_t kPcmChunkSamples = 0x18000;

// A record of the table, as stored.
struct StreamRecord
{
    friend bool operator==(const StreamRecord&, const StreamRecord&) = default;

    uint16_t format_tag = 0;
    uint16_t channels = 0;
    uint32_t rate = 0;
    uint32_t bytes_per_second = 0;
    uint16_t block_align = 0;
    uint16_t bits = 0;
    uint32_t offset = 0; // in strippedwav.bin
    uint32_t size = 0;
    uint32_t sector_size = 0;
    bool adpcm = false;
    uint32_t blocks = 0; // the field at 0x24: the stream's blocks less 12
};

// Reads the table, a record for every 40 bytes of `table`. Throws xsflib::FormatError when the table's size isn't a
// multiple of 40.
std::vector<StreamRecord> ParseStreamTable(std::span<const uint8_t> table);

// The table of `rom`'s container: every stream's record (ParseStreamTable). Nothing when the container has no table
// (FindWadFile). Throws xsflib::FormatError for a container or a table that doesn't parse.
std::optional<std::vector<StreamRecord>> ReadStreamTable(const ntr::Rom& rom);

// What the update plays of a stream in its first pass: whole chunks, each of kAdpcmChunkSamples or kPcmChunkSamples
// samples. `bytes` is what the chunks take in strippedwav.bin from the stream's
// offset: the blocks of IMA-ADPCM, or the bytes of PCM. A stream of PCM shorter than a chunk plays one chunk, which
// reads past the stream's size.
struct StreamPass
{
    friend bool operator==(const StreamPass&, const StreamPass&) = default;

    uint32_t chunks = 0;
    uint32_t samples = 0;
    uint32_t bytes = 0;
};

// The pass of the stream of `record` (StreamPass).
StreamPass PassOf(const StreamRecord& record);

// The samples that `bytes` bytes of data hold in the encoding of `record`: kAdpcmBlockSamples for each whole block of
// IMA-ADPCM, or one for each byte of 8-bit PCM.
constexpr uint64_t SamplesIn(const StreamRecord& record, uint64_t bytes)
{
    return record.adpcm ? bytes / kAdpcmBlockBytes * kAdpcmBlockSamples : bytes;
}

// The bytes that the stream manager's set-up (0x02014FB0) gives the stream of `record`, which the channel plays from
// the buffer: the size, or twice the size less a chunk's bytes for IMA-ADPCM, 0 where that is less. The channel's
// set-up compares them with the buffer (0x020159A4 to 0x020159CA).
constexpr uint64_t ChannelBytes(const StreamRecord& record)
{
    if (!record.adpcm)
    {
        return record.size;
    }

    return 2 * uint64_t{record.size} > kAdpcmChunkBytes ? 2 * uint64_t{record.size} - kAdpcmChunkBytes : 0;
}

// The first `samples` samples of the stream of `record` as the game's channel plays them, from `bytes`, the stream's
// bytes from its offset. The set-up sets every record's bits to 8, and the channel plays 8-bit PCM. The player's
// decoder of IMA-ADPCM (0x02173988 in the USA release, which runs from the ITCM at 0x01FFA4E8) gives the high byte of
// each sample. It plays a block's header first: the sample, then the index of the step in the next 16 bits. Sample k of
// the block's other samples, from 1 to 4,095, then decodes the nibble at byte k / 2 of the data after the header: the
// high nibble for an odd k, the low nibble for an even one. The low nibble of the first byte isn't read. The decoder
// steps as IMA does, but plays kAdpcmOverflow where `bugs` plays it (known_bugs.h). A byte at 0x021714A4 picks another
// order of the table of steps (0x02154F48 in place of 0x02154E94). No code was found that sets it, and the decoder here
// reads IMA's table. A header's index outside 0 to 88 makes the decoder read its first step from outside the table. The
// last block of the pass of stream 15 in the USA release has one. The decoder here reads the index's low byte, up to
// 88, and 4 of the block's samples differ from the game's. A sample of 8-bit PCM plays as stored. Stops at the end of
// `bytes`. A stream of more than one channel isn't known: throws xsflib::FormatError for one.
std::vector<int8_t> PlayedSamples(const StreamRecord& record, std::span<const uint8_t> bytes, uint32_t samples,
                                  xsflib::KnownBugs bugs = {});

// The streams on strippedwav.bin's sectors, as the game's files lay them out. Each stream starts on a sector, in the
// order of the streams' numbers, where the sectors of the stream before end, and zeros fill its sectors after its
// data. The size on sectors of a stream of IMA-ADPCM is its size, its blocks' bytes rounded up to a sector. The size
// on sectors of a stream of PCM is its size rounded down to a sector, and one sector more. Two streams of the USA
// release are shorter than their blocks: 14 and 15 keep 120,832 bytes of their 59 blocks.
inline constexpr uint32_t kSectorBytes = 512;

// The record of `record`'s stream with `bytes` bytes of data, in the stream's encoding and at its rate: the size, the
// size on sectors and the field of blocks follow the layout above. The format's fields and the offset stay. Throws
// std::invalid_argument for IMA-ADPCM that isn't whole blocks or is shorter than a chunk, the shortest stream whose
// field of blocks the game reads as a count. A stream of IMA-ADPCM of fewer than kLeastAdpcmChunks chunks fits the
// buffer, and the channel plays only part of it (ChannelBytes).
StreamRecord Resized(const StreamRecord& record, uint32_t bytes);

// The fewest chunks of a stream of IMA-ADPCM that doesn't fit the buffer of 0x18000 bytes that the channel plays. The
// channel plays a stream that fits from one fill of the buffer, and only ChannelBytes of its samples. A run of the
// stream manager's load (0x020152C4 and 0x02015968) on stream 17 of the USA release, 21 blocks, decoded all 86,016
// samples into the buffer, set the channel to 62,416 of them, and set no alarm to refill it.
inline constexpr uint32_t kLeastAdpcmChunks = 3;

// The data of a stream of `samples`, 16-bit samples of one channel at the stream's rate, padded with silence to whole
// chunks: at least kLeastAdpcmChunks of IMA-ADPCM, or one of PCM. The pass of the stream then plays every sample
// (PassOf). With `adpcm`, blocks of IMA-ADPCM in the layout that PlayedSamples reads, cut from one encoding of the
// samples with IMA's step (wave::EncodeImaAdpcm). The encoding takes no nibble whose sum passes 0x7FFF, the only sums
// that reach kAdpcmOverflow, and the decoder then steps as IMA's does. A block's header holds the decoder's state after
// the block's first sample. PlayedSamples, with the known bug played or fixed, then gives the high bytes of the
// encoding's decoded samples. Otherwise, 8-bit PCM, each sample rounded to its nearest byte (wave::EncodePcm8).
std::vector<uint8_t> EncodeStream(bool adpcm, std::span<const int16_t> samples);

// The bytes of a stream in strippedwav.bin, `stream_file`: from its offset, its size on sectors. Throws
// xsflib::FormatError when they pass the file's end.
std::span<const uint8_t> SectorsOf(const StreamRecord& record, std::span<const uint8_t> stream_file);

// The table of `records`: 40 bytes each, which ParseStreamTable reads back. The bytes that no field names are 0.
std::vector<uint8_t> StreamTableBytes(std::span<const StreamRecord> records);

// The two files of a set of streams.
struct StreamFiles
{
    std::vector<StreamRecord> records;
    std::vector<uint8_t> table;   // strippedwavheader.bin
    std::vector<uint8_t> streams; // strippedwav.bin
};

// The files of `records`, each record's stream holding `sectors`, the stream's bytes from its offset: its data, with or
// without the zeros after it. The streams follow the layout above: each record's offset becomes the end of the sectors
// of the stream before. A stream's bytes past its data, up to its size on sectors, are 0. The files of an image's
// records with their sectors (SectorsOf) are the image's files, byte for byte, when every stream ends where the next
// starts. Throws std::invalid_argument when the counts differ, or when a stream's bytes pass its size on sectors.
StreamFiles WriteStreams(std::span<const StreamRecord> records, std::span<const std::vector<uint8_t>> sectors);

} // namespace ntdlib::rockstar
