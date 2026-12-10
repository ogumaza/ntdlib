// SPDX-License-Identifier: MIT

#include "ntdlib/rockstar/streams.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "xsflib/binary.h"

#include "ntdlib/rockstar/wad.h"
#include "ntdlib/wave/adpcm.h"

namespace ntdlib::rockstar
{

namespace
{

constexpr std::size_t kRecordBytes = 40;

// The bytes of a chunk of IMA-ADPCM.
constexpr uint32_t kAdpcmChunkBytes = kAdpcmChunkBlocks * kAdpcmBlockBytes;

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
    const std::optional<WadPlace> table = FindWadFile(rom, kStreamTableFile);
    if (!table)
    {
        return std::nullopt;
    }

    return ParseStreamTable(rom.Image().subspan(table->image_offset, table->size));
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

std::vector<int8_t> PlayedSamples(const StreamRecord& record, std::span<const uint8_t> bytes, uint32_t samples)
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

    for (std::size_t at = 0; played.size() < samples && at + kAdpcmBlockBytes <= bytes.size(); at += kAdpcmBlockBytes)
    {
        const xsflib::Reader block(bytes.subspan(at, kAdpcmBlockBytes));
        const auto first = static_cast<int16_t>(block.U16(0));
        const uint8_t index = block.U8(2);
        const uint32_t count = std::min<uint32_t>(kAdpcmBlockSamples, samples - static_cast<uint32_t>(played.size()));
        for (const int16_t sample : wave::DecodeImaAdpcm(
                 bytes.subspan(at + kAdpcmHeaderBytes, kAdpcmBlockBytes - kAdpcmHeaderBytes), count, first, index))
        {
            played.push_back(static_cast<int8_t>(sample >> 8));
        }
    }

    return played;
}

} // namespace ntdlib::rockstar
