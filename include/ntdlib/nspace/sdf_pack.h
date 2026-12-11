// SPDX-License-Identifier: MIT

// The level packs of n-Space's Geist for the GameCube (USA): `<level>/<level>.SDF_GC` on the disc. A pack contains a
// level's scenes and the streams of its cutscenes, in sectors of 0x800 bytes that the game reads from the disc.
//
// A pack is a series of segments. A segment starts with a ZLIB chunk, then has one or more R sectors, then a run of A
// sectors. Every pack on the disc keeps that order. A segment may have no A sectors, and the pack motorcycle_test
// contains A sectors only, with no ZLIB chunk or R sector.
//
// - A ZLIB chunk starts with a header of 0x20 bytes: the tag "ZLIB", then four little-endian words: the version (1),
//   the size of the data after inflation, the size of the zlib stream, and the CRC-32 of the data after inflation.
//   Twelve zero bytes follow. The zlib stream starts at 0x20. The chunk takes whole sectors. The bytes after the stream
//   are left over from the tool that wrote the pack.
// - An R sector starts with four big-endian words: 0x52, the number of R sectors in the segment, the frame count of the
//   segment's cutscene at 30 frames a second, and a count that differs from sector to sector. Each R sector of a
//   segment gives the same number and the same frame count.
// - An A sector starts with a big-endian word 0x41, then 0x3C zero bytes, then 0x7C0 bytes of a stream. The game's
//   callback for each sector (0x800E08A8 in main.dol) skips those 0x40 bytes, and no sector on the disc contains
//   anything else in them.
//
// A stream is stereo DSP-ADPCM in a run of A sectors that alternate left and right, from a left one. The first sector
// of each channel puts a channel header of 0x40 bytes before its ADPCM bytes: the big-endian sample rate (a word), the
// 16 coefficients, the gain, the predictor and scale, and the two samples before the first (halves), then 0x14 bytes
// of 0xCC. The callback copies the left channel's header to 0x80455700 and the right one's to 0x80455740. It sends
// each sector to a channel by the parity of a count of sectors that the start of a stream resets.
//
// Nothing else marks a stream: no sector gives its length or its end. The reader takes each pair of A sectors whose
// channel headers both end in the 0xCC bytes as the start of a stream. No pair of sectors of ADPCM bytes on the disc
// does. A stream ends where the next stream's headers start, or where the segment's A sectors end. The last sector of
// each channel ends in zero bytes. A channel's samples are the whole frames of its bytes, those zeros included.
//
// The first stream of a segment is the stream of its cutscene. The last segment of each pack contains more streams
// after it. The disc's 14 packs contain 144 streams. 136 have a rate of 32,000 Hz. Eight have a rate of 44,100 Hz, one
// in 01B_X and seven in 04A_X_summit. Each of those follows a stream at 32,000 Hz in the same run of A sectors. Every
// stream on the disc has a gain of 0, zeros for the two samples before the first, and the predictor and scale of its
// first frame.

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ntdlib::nspace
{

// The bytes of a sector, of an A sector's header, and of a channel header.
inline constexpr uint32_t kSdfSectorBytes = 0x800;
inline constexpr uint32_t kSdfSectorHeaderBytes = 0x40;
inline constexpr uint32_t kSdfChannelHeaderBytes = 0x40;

// The channels of a stream: left, then right.
inline constexpr uint32_t kSdfChannels = 2;

// A segment's ZLIB chunk: its sectors, and the values of its header.
struct SdfZlibChunk
{
    uint32_t first_sector = 0;
    uint32_t sector_count = 0;
    uint32_t inflated_size = 0;
    uint32_t stream_size = 0; // the bytes of the zlib stream, from 0x20 in the chunk
    uint32_t crc32 = 0;       // of the data after inflation
};

// A channel header, as the stream's first sector of the channel contains it.
struct SdfChannelHeader
{
    friend bool operator==(const SdfChannelHeader&, const SdfChannelHeader&) = default;

    uint32_t sample_rate = 0;
    std::array<int16_t, 16> coefs{};
    uint16_t gain = 0;
    uint16_t pred_scale = 0;
    int16_t hist1 = 0;
    int16_t hist2 = 0;
};

// A stream: its A sectors, the header and the DSP-ADPCM bytes of each channel, and the samples of each channel. Channel
// c uses the sectors first_sector + c, first_sector + c + 2, and so on (ChannelSectors).
struct SdfStream
{
    uint32_t segment = 0; // the index of the segment that contains the stream
    uint32_t first_sector = 0;
    uint32_t sector_count = 0; // of both channels
    std::array<SdfChannelHeader, kSdfChannels> headers{};
    std::array<std::vector<uint8_t>, kSdfChannels> adpcm{};
    uint32_t sample_count = 0; // of each channel
};

// A segment: its ZLIB chunk, its R sectors with the frame count of its cutscene, and its streams in the pack's list.
struct SdfSegment
{
    std::optional<SdfZlibChunk> zlib;
    uint32_t r_first_sector = 0;
    uint32_t r_sector_count = 0;
    uint32_t frame_count = 0; // 0 for a segment with no R sector
    uint32_t first_stream = 0;
    uint32_t stream_count = 0;
};

// A pack: its segments, and its streams in the order of their sectors.
struct SdfPack
{
    std::vector<SdfSegment> segments;
    std::vector<SdfStream> streams;
};

// Reads the pack `pack`. Throws xsflib::FormatError when its size isn't whole sectors, when a sector is of no kind
// above, when a ZLIB chunk runs past the pack's end, when the R sectors of a segment disagree with their number or with
// each other, when A sectors come before R sectors in a segment, when a segment's A sectors don't start with a stream's
// headers, or when a stream has an odd number of sectors.
SdfPack ReadSdfPack(std::span<const uint8_t> pack);

// The sectors of `stream` that contain channel `channel` (0 or 1), in order.
std::vector<uint32_t> ChannelSectors(const SdfStream& stream, uint32_t channel);

// The bytes [first, end) of the pack that the sectors of `stream` occupy: whole sectors, from its first sector to its
// last.
std::pair<uint32_t, uint32_t> StreamSectors(const SdfStream& stream);

} // namespace ntdlib::nspace
