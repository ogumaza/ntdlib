// SPDX-License-Identifier: MIT

#include "ntdlib/rockstar/streams.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/known_bugs.h"

#include "ntdlib/rockstar/known_bugs.h"
#include "ntdlib/rockstar/wad.h"
#include "ntdlib/rounding.h"
#include "ntdlib/wave/adpcm.h"
#include "ntdlib/wave/encode_ima.h"
#include "ntdlib/wave/pcm.h"

namespace ntdlib::rockstar
{

namespace
{

constexpr std::size_t kRecordBytes = 40;

// The blocks' bytes of a block of IMA-ADPCM after its header.
constexpr uint32_t kAdpcmDataBytes = kAdpcmBlockBytes - kAdpcmHeaderBytes;

// A stream of kLeastAdpcmChunks chunks doesn't fit the buffer, which a chunk of PCM fills. One of a chunk less fits.
constexpr uint64_t AdpcmChannelBytes(uint32_t chunks)
{
    return ChannelBytes({.size = AlignUp(chunks * kAdpcmChunkBytes, kSectorBytes), .adpcm = true});
}

static_assert(AdpcmChannelBytes(kLeastAdpcmChunks) > kPcmChunkSamples &&
              AdpcmChannelBytes(kLeastAdpcmChunks - 1) <= kPcmChunkSamples);

// The data of `samples`, padded with silence to whole chunks of `chunk` samples, at least `least` of them.
std::vector<int16_t> PaddedToChunks(std::span<const int16_t> samples, uint32_t chunk, uint32_t least)
{
    std::vector<int16_t> padded(samples.begin(), samples.end());
    padded.resize(std::max<std::size_t>(std::size_t{least} * chunk, AlignUp(padded.size(), std::size_t{chunk})), 0);

    return padded;
}

// The state of the player's decoder in a block. The decoder keeps the sample in a 32-bit register: the difference that
// kAdpcmOverflow plays may pass 0x7FFF. The output is the sample's bits 8 to 15.
struct PlayerState
{
    int32_t sample = 0;
    uint8_t index = 0;
};

// The difference that `nibble`'s bits 0 to 2 add to or take from the sample at step index `index`, and the next index:
// IMA's (wave::ImaAdpcmNext). From the bottom of the range, no difference passes the top.
PlayerState DifferenceOf(uint8_t index, uint8_t nibble)
{
    const wave::ImaAdpcmState from_bottom =
        wave::ImaAdpcmNext({.sample = -0x8000, .index = index}, static_cast<uint8_t>(nibble & 7));

    return {.sample = from_bottom.sample + 0x8000, .index = from_bottom.index};
}

// The decoder's step from `state` by `nibble`, with kAdpcmOverflow played or fixed.
PlayerState PlayerStep(PlayerState state, uint8_t nibble, bool plays_overflow)
{
    const PlayerState difference = DifferenceOf(state.index, nibble);
    PlayerState next{.sample = state.sample, .index = difference.index};
    if (nibble & 8)
    {
        next.sample = std::max(state.sample - difference.sample, -0x8000);
    }
    else
    {
        next.sample += difference.sample;
        if (next.sample > 0x7FFF)
        {
            next.sample = plays_overflow ? difference.sample : 0x7FFF;
        }
    }

    return next;
}

// Whether `nibble` keeps the sum from `state` within the range: the nibbles that the encoder takes. Only a sum past
// 0x7FFF reaches kAdpcmOverflow. Without such a sum, the player's decoder steps as IMA's does (wave::ImaAdpcmNext),
// with the bug played or fixed, and its sample stays within 16 bits.
bool StaysInRange(wave::ImaAdpcmState state, uint8_t nibble)
{
    return (nibble & 8) != 0 || state.sample + DifferenceOf(state.index, nibble).sample <= 0x7FFF;
}

// The place of the nibble of sample `k` of a block, from 1 to kAdpcmBlockSamples - 1, in the block's data: byte k / 2,
// the high nibble for an odd k and the low nibble for an even one. The decoder plays the header's sample first, and
// never reads the low nibble of the first byte.
uint8_t NibbleOf(std::span<const uint8_t> data, uint32_t k)
{
    const uint8_t byte = data[k / 2];
    return k % 2 == 1 ? byte >> 4 : byte & 0x0F;
}

// Blocks of IMA-ADPCM for `samples`, a whole number of blocks, as the player's decoder reads them: one encoding with
// IMA's step and the nibbles that keep the sum within the range (StaysInRange), cut into blocks. A block's header holds
// the state after its first sample, and the data holds the nibbles of the others.
std::vector<uint8_t> AdpcmBlocks(std::span<const int16_t> samples)
{
    const wave::ImaAdpcmChannel channel = wave::EncodeImaAdpcm(samples, 0, wave::ImaAdpcmNext, StaysInRange);
    const auto nibble = [&](std::size_t i)
    {
        const uint8_t byte = channel.data[i / 2];
        return static_cast<uint8_t>(i % 2 == 0 ? byte & 0x0F : byte >> 4);
    };

    std::vector<uint8_t> blocks(samples.size() / kAdpcmBlockSamples * kAdpcmBlockBytes, 0);
    wave::ImaAdpcmState state = channel.start;
    for (std::size_t i = 0; i < samples.size(); i++)
    {
        state = wave::ImaAdpcmNext(state, nibble(i));
        const std::size_t at = i / kAdpcmBlockSamples * kAdpcmBlockBytes;
        const auto k = static_cast<uint32_t>(i % kAdpcmBlockSamples);
        if (k == 0)
        {
            xsflib::StoreLe16(&blocks[at], static_cast<uint16_t>(state.sample));
            blocks[at + 2] = state.index;
            continue;
        }

        uint8_t& byte = blocks[at + kAdpcmHeaderBytes + k / 2];
        byte |= static_cast<uint8_t>(k % 2 == 1 ? nibble(i) << 4 : nibble(i));
    }

    return blocks;
}

} // namespace

std::vector<StreamRecord> ParseStreamTable(std::span<const uint8_t> table)
{
    if (table.size() % kRecordBytes != 0)
    {
        throw xsflib::FormatError("the stream table's " + std::to_string(table.size()) +
                                  " bytes aren't a multiple of 40");
    }

    const xsflib::Reader reader(table);
    std::vector<StreamRecord> records;
    for (std::size_t at = 0; at < table.size(); at += kRecordBytes)
    {
        StreamRecord& record = records.emplace_back();
        record.format_tag = reader.U16(at);
        record.channels = reader.U16(at + 0x02);
        record.rate = reader.U32(at + 0x04);
        record.bytes_per_second = reader.U32(at + 0x08);
        record.block_align = reader.U16(at + 0x0C);
        record.bits = reader.U16(at + 0x0E);
        record.offset = reader.U32(at + 0x10);
        record.size = reader.U32(at + 0x14);
        record.sector_size = reader.U32(at + 0x18);
        record.adpcm = reader.U16(at + 0x1C) != 0;
        record.blocks = reader.U32(at + 0x24);
    }

    return records;
}

std::optional<std::vector<StreamRecord>> ReadStreamTable(const ntr::Rom& rom)
{
    const std::optional<std::span<const uint8_t>> table = WadFileBytes(rom, kStreamTableFile);
    if (!table)
    {
        return std::nullopt;
    }

    return ParseStreamTable(*table);
}

StreamPass PassOf(const StreamRecord& record)
{
    StreamPass pass;
    if (record.adpcm)
    {
        pass.chunks = record.size / kAdpcmChunkBytes;
        pass.samples = pass.chunks * kAdpcmChunkSamples;
        pass.bytes = pass.chunks * kAdpcmChunkBytes;
        return pass;
    }

    pass.chunks = std::max<uint32_t>(1, record.sector_size / kPcmChunkSamples);
    pass.samples = pass.chunks * kPcmChunkSamples;
    pass.bytes = pass.samples;

    return pass;
}

std::vector<int8_t> PlayedSamples(const StreamRecord& record, std::span<const uint8_t> bytes, uint32_t samples,
                                  xsflib::KnownBugs bugs)
{
    if (record.channels != 1)
    {
        throw xsflib::FormatError("a stream of " + std::to_string(record.channels) + " channels");
    }

    std::vector<int8_t> played;
    if (!record.adpcm)
    {
        for (std::size_t i = 0; i < samples && i < bytes.size(); i++)
        {
            played.push_back(static_cast<int8_t>(bytes[i]));
        }
        return played;
    }

    const bool plays_overflow = bugs.Plays(kAdpcmOverflow);
    for (std::size_t at = 0; played.size() < samples && at + kAdpcmBlockBytes <= bytes.size(); at += kAdpcmBlockBytes)
    {
        const xsflib::Reader block(bytes.subspan(at, kAdpcmBlockBytes));
        const std::span<const uint8_t> data = bytes.subspan(at + kAdpcmHeaderBytes, kAdpcmDataBytes);
        PlayerState state{.sample = static_cast<int16_t>(block.U16(0)), .index = block.U8(2)};
        const uint32_t count = std::min<uint32_t>(kAdpcmBlockSamples, samples - static_cast<uint32_t>(played.size()));
        for (uint32_t k = 0; k < count; k++)
        {
            if (k > 0)
            {
                state = PlayerStep(state, NibbleOf(data, k), plays_overflow);
            }
            played.push_back(static_cast<int8_t>(static_cast<uint8_t>(state.sample >> 8)));
        }
    }

    return played;
}

StreamRecord Resized(const StreamRecord& record, uint32_t bytes)
{
    StreamRecord resized = record;
    if (record.adpcm)
    {
        if (bytes % kAdpcmBlockBytes != 0 || bytes < kAdpcmChunkBytes)
        {
            throw std::invalid_argument("a stream of IMA-ADPCM of " + std::to_string(bytes) +
                                        " bytes, not whole blocks of a chunk or more");
        }

        resized.size = AlignUp(bytes, kSectorBytes);
        resized.sector_size = resized.size;
        resized.blocks = bytes / kAdpcmBlockBytes - kAdpcmChunkBlocks;
        return resized;
    }

    resized.size = bytes;
    resized.sector_size = (bytes / kSectorBytes + 1) * kSectorBytes;
    resized.blocks = 0;

    return resized;
}

std::vector<uint8_t> EncodeStream(bool adpcm, std::span<const int16_t> samples)
{
    if (adpcm)
    {
        return AdpcmBlocks(PaddedToChunks(samples, kAdpcmChunkSamples, kLeastAdpcmChunks));
    }

    const std::vector<int16_t> padded = PaddedToChunks(samples, kPcmChunkSamples, 1);
    std::vector<uint8_t> bytes(padded.size());
    std::ranges::transform(padded, bytes.begin(), wave::EncodePcm8);

    return bytes;
}

std::span<const uint8_t> SectorsOf(const StreamRecord& record, std::span<const uint8_t> stream_file)
{
    if (record.offset > stream_file.size() || record.sector_size > stream_file.size() - record.offset)
    {
        throw xsflib::FormatError("a stream at " + std::to_string(record.offset) + " of " +
                                  std::to_string(record.sector_size) + " bytes passes the end of " +
                                  std::string(kStreamFile));
    }

    return stream_file.subspan(record.offset, record.sector_size);
}

// ntdlib/testing/rockstar_stream_table.h writes the same layout a second time, by hand, on purpose: the tests of the
// readers then read files that this writer didn't make.
std::vector<uint8_t> StreamTableBytes(std::span<const StreamRecord> records)
{
    std::vector<uint8_t> table(records.size() * kRecordBytes, 0);
    for (std::size_t i = 0; i < records.size(); i++)
    {
        const StreamRecord& record = records[i];
        uint8_t* at = &table[i * kRecordBytes];
        xsflib::StoreLe16(at, record.format_tag);
        xsflib::StoreLe16(at + 0x02, record.channels);
        xsflib::StoreLe32(at + 0x04, record.rate);
        xsflib::StoreLe32(at + 0x08, record.bytes_per_second);
        xsflib::StoreLe16(at + 0x0C, record.block_align);
        xsflib::StoreLe16(at + 0x0E, record.bits);
        xsflib::StoreLe32(at + 0x10, record.offset);
        xsflib::StoreLe32(at + 0x14, record.size);
        xsflib::StoreLe32(at + 0x18, record.sector_size);
        xsflib::StoreLe16(at + 0x1C, record.adpcm ? 1 : 0);
        xsflib::StoreLe32(at + 0x24, record.blocks);
    }

    return table;
}

StreamFiles WriteStreams(std::span<const StreamRecord> records, std::span<const std::vector<uint8_t>> sectors)
{
    if (records.size() != sectors.size())
    {
        throw std::invalid_argument(std::to_string(records.size()) + " stream records for " +
                                    std::to_string(sectors.size()) + " streams");
    }

    StreamFiles files;
    files.records.assign(records.begin(), records.end());
    for (std::size_t i = 0; i < records.size(); i++)
    {
        StreamRecord& record = files.records[i];
        if (sectors[i].size() > record.sector_size)
        {
            throw std::invalid_argument("stream " + std::to_string(i) + "'s " + std::to_string(sectors[i].size()) +
                                        " bytes pass its " + std::to_string(record.sector_size) + " bytes on sectors");
        }

        record.offset = static_cast<uint32_t>(files.streams.size());
        files.streams.insert(files.streams.end(), sectors[i].begin(), sectors[i].end());
        files.streams.resize(files.streams.size() + (record.sector_size - sectors[i].size()), 0);
    }
    files.table = StreamTableBytes(files.records);

    return files;
}

} // namespace ntdlib::rockstar
