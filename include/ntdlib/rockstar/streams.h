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
// A stream of IMA-ADPCM is a run of blocks of 0x804 bytes: the block's first sample (16 bits) and step index (8 bits,
// then 8 bits of 0), and 4,096 samples of 4 bits, the low nibble first. The game decodes each block, and keeps the high
// byte of each sample in a buffer that a hardware channel plays as 8-bit PCM. Another stream is 8-bit PCM, which a
// channel plays as stored.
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

// The first `samples` samples of the stream of `record` as the game's channel plays them, from `bytes`, the stream's
// bytes from its offset. The set-up sets every record's bits to 8, and the channel plays 8-bit PCM. A sample of
// IMA-ADPCM is decoded with IMA's step, each block from its header, and the channel plays its high byte. A sample of
// 8-bit PCM plays as stored. Stops at the end of `bytes`. A stream of more than one channel isn't known: throws
// xsflib::FormatError for one.
std::vector<int8_t> PlayedSamples(const StreamRecord& record, std::span<const uint8_t> bytes, uint32_t samples);

} // namespace ntdlib::rockstar
