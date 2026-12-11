// SPDX-License-Identifier: MIT

// Builders of the level packs of n-Space's Geist (`<level>.SDF_GC`) for tests: ZLIB chunks, R sectors and the A sectors
// of a stream. The layout is that of the game's packs (USA). The offsets are written out here, apart from the library's
// reader (nspace/sdf_pack.h).
//
// A sector takes 0x800 bytes. A ZLIB chunk starts with "ZLIB" and four little-endian words: 1, the size after
// inflation, the size of the zlib stream and a CRC-32, then 12 zero bytes. The stream starts at 0x20, and the chunk is
// padded to whole sectors. An R sector starts with four big-endian words: 0x52, the number of R sectors in the segment,
// the frame count and a count that differs from sector to sector. An A sector starts with a big-endian 0x41 and 0x3C
// zero bytes, then 0x7C0 bytes of a stream. A stream's sectors alternate left and right. The first sector of each
// channel puts a channel header of 0x40 bytes before the ADPCM bytes: the big-endian rate, 16 coefficients, the gain,
// the predictor and scale, two samples of history, and 0x14 bytes of 0xCC.

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "ntdlib/testing/byte_writer.h"

namespace ntdlib::testing::sdf_pack
{

inline constexpr std::size_t kSector = 0x800;

// A channel header's values. Geist's streams have a rate of 32,000 Hz.
struct ChannelHeader
{
    uint32_t rate = 32000;
    std::array<int16_t, 16> coefs{};
    uint16_t gain = 0;
    uint16_t pred_scale = 0;
    int16_t hist1 = 0;
    int16_t hist2 = 0;
};

// A ZLIB chunk that contains `stream` as its zlib stream, with the header's other values, padded to whole sectors with
// `pad`.
inline std::vector<uint8_t> ZlibChunk(const std::vector<uint8_t>& stream, uint32_t inflated_size, uint32_t crc32,
                                      uint8_t pad = 0)
{
    ByteWriter w;
    w.Text("ZLIB").Le32(1).Le32(inflated_size).Le32(static_cast<uint32_t>(stream.size())).Le32(crc32).Fill(12, 0);
    w.Append(stream).Align(kSector, pad);

    return w.Data();
}

// `count` R sectors, each with the number `count` and the frame count `frames`. The fourth word of each is its index
// plus 2.
inline std::vector<uint8_t> RSectors(uint32_t count, uint32_t frames)
{
    ByteWriter w;
    for (uint32_t i = 0; i < count; i++)
    {
        w.U32(0x52).U32(count).U32(frames).U32(i + 2).Align(kSector);
    }

    return w.Data();
}

// One A sector that contains `data`, at most 0x7C0 bytes, padded with zeros.
inline std::vector<uint8_t> ASector(const std::vector<uint8_t>& data)
{
    ByteWriter w;
    w.U32(0x41).Fill(0x3C, 0).Append(data).PadTo(kSector);

    return w.Data();
}

// The channel header of `header`, 0x40 bytes.
inline std::vector<uint8_t> ChannelHeaderBytes(const ChannelHeader& header)
{
    ByteWriter w;
    w.U32(header.rate);
    for (const int16_t c : header.coefs)
    {
        w.U16(static_cast<uint16_t>(c));
    }
    w.U16(header.gain).U16(header.pred_scale);
    w.U16(static_cast<uint16_t>(header.hist1)).U16(static_cast<uint16_t>(header.hist2));
    w.Fill(0x14, 0xCC);

    return w.Data();
}

// The A sectors of a stream: the two channel headers, then the ADPCM bytes of each channel, alternating left and right.
// Both channels take the same number of sectors. The first sector of a channel contains 0x780 bytes of ADPCM, and each
// later one 0x7C0. The last sector of a channel is padded with zeros.
inline std::vector<uint8_t> StreamASectors(const ChannelHeader& left, const ChannelHeader& right,
                                           const std::vector<uint8_t>& left_adpcm,
                                           const std::vector<uint8_t>& right_adpcm)
{
    const std::array<const std::vector<uint8_t>*, 2> adpcm = {&left_adpcm, &right_adpcm};
    const std::array<std::vector<uint8_t>, 2> headers = {ChannelHeaderBytes(left), ChannelHeaderBytes(right)};
    const std::size_t longest = std::max(left_adpcm.size(), right_adpcm.size());
    const std::size_t sectors = longest <= 0x780 ? 1 : 1 + (longest - 0x780 + 0x7BF) / 0x7C0;

    ByteWriter w;
    for (std::size_t s = 0; s < sectors; s++)
    {
        for (std::size_t c = 0; c < 2; c++)
        {
            const std::size_t first = s == 0 ? 0 : 0x780 + (s - 1) * 0x7C0;
            const std::size_t size = s == 0 ? 0x780 : 0x7C0;
            const std::vector<uint8_t>& bytes = *adpcm[c];
            std::vector<uint8_t> data = s == 0 ? headers[c] : std::vector<uint8_t>{};
            if (first < bytes.size())
            {
                const std::size_t end = std::min(bytes.size(), first + size);
                data.insert(data.end(), bytes.begin() + static_cast<std::ptrdiff_t>(first),
                            bytes.begin() + static_cast<std::ptrdiff_t>(end));
            }
            w.Append(ASector(data));
        }
    }

    return w.Data();
}

} // namespace ntdlib::testing::sdf_pack
