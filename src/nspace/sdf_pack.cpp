// SPDX-License-Identifier: MIT

#include "ntdlib/nspace/sdf_pack.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/bytes.h"

#include "ntdlib/wave/adpcm.h"

namespace ntdlib::nspace
{
namespace
{

// The first word of an R sector and of an A sector.
constexpr uint32_t kRTag = 0x52;
constexpr uint32_t kATag = 0x41;

// The ZLIB chunk's header: the tag, then little-endian words from 4. The zlib stream starts at 0x20.
constexpr std::array<uint8_t, 4> kZlibTag = {'Z', 'L', 'I', 'B'};
constexpr std::size_t kZlibInflatedSize = 8;
constexpr std::size_t kZlibStreamSize = 12;
constexpr std::size_t kZlibCrc32 = 16;
constexpr uint32_t kZlibHeaderBytes = 0x20;

// An R sector's big-endian words: the number of R sectors in the segment and the frame count.
constexpr std::size_t kRSectorCount = 4;
constexpr std::size_t kRFrameCount = 8;

// A channel header's fields, from its start, and the fill that ends it.
constexpr std::size_t kHeaderCoefs = 4;
constexpr std::size_t kHeaderGain = 0x24;
constexpr std::size_t kHeaderPredScale = 0x26;
constexpr std::size_t kHeaderHist1 = 0x28;
constexpr std::size_t kHeaderHist2 = 0x2A;
constexpr std::size_t kHeaderFill = 0x2C;
constexpr uint8_t kHeaderFillByte = 0xCC;

// The bytes of a stream that an A sector contains, after its header.
constexpr uint32_t kSectorData = kSdfSectorBytes - kSdfSectorHeaderBytes;

enum class SectorKind
{
    kZlib,
    kR,
    kA,
};

std::string SectorText(std::size_t sector)
{
    return "sector " + std::to_string(sector) + " of the pack";
}

// The bytes of sector `sector`.
std::span<const uint8_t> Sector(std::span<const uint8_t> pack, std::size_t sector)
{
    return pack.subspan(sector * kSdfSectorBytes, kSdfSectorBytes);
}

SectorKind KindOf(std::span<const uint8_t> pack, std::size_t sector)
{
    const std::span<const uint8_t> bytes = Sector(pack, sector);
    if (std::equal(kZlibTag.begin(), kZlibTag.end(), bytes.begin()))
    {
        return SectorKind::kZlib;
    }

    const uint32_t tag = xsflib::LoadBe32(bytes.data());
    if (tag == kRTag)
    {
        return SectorKind::kR;
    }

    if (tag == kATag)
    {
        return SectorKind::kA;
    }

    throw xsflib::FormatError(SectorText(sector) + " is neither a ZLIB chunk, an R sector nor an A sector");
}

// The channel header that A sector `sector` contains after its header, if it contains one: the 0xCC fill ends it.
std::optional<SdfChannelHeader> ChannelHeaderAt(std::span<const uint8_t> pack, std::size_t sector)
{
    const std::span<const uint8_t> bytes = Sector(pack, sector).subspan(kSdfSectorHeaderBytes, kSdfChannelHeaderBytes);
    const std::span<const uint8_t> fill = bytes.subspan(kHeaderFill);
    if (!std::all_of(fill.begin(), fill.end(), [](uint8_t b) { return b == kHeaderFillByte; }))
    {
        return std::nullopt;
    }

    SdfChannelHeader header;
    header.sample_rate = xsflib::LoadBe32(bytes.data());
    for (std::size_t i = 0; i < header.coefs.size(); i++)
    {
        header.coefs[i] = static_cast<int16_t>(xsflib::LoadBe16(bytes.data() + kHeaderCoefs + i * 2));
    }
    header.gain = xsflib::LoadBe16(bytes.data() + kHeaderGain);
    header.pred_scale = xsflib::LoadBe16(bytes.data() + kHeaderPredScale);
    header.hist1 = static_cast<int16_t>(xsflib::LoadBe16(bytes.data() + kHeaderHist1));
    header.hist2 = static_cast<int16_t>(xsflib::LoadBe16(bytes.data() + kHeaderHist2));

    return header;
}

// Reads the ZLIB chunk at sector `sector`.
SdfZlibChunk ReadZlibChunk(std::span<const uint8_t> pack, std::size_t sector)
{
    const uint8_t* bytes = Sector(pack, sector).data();
    SdfZlibChunk chunk;
    chunk.first_sector = static_cast<uint32_t>(sector);
    chunk.inflated_size = xsflib::LoadLe32(bytes + kZlibInflatedSize);
    chunk.stream_size = xsflib::LoadLe32(bytes + kZlibStreamSize);
    chunk.crc32 = xsflib::LoadLe32(bytes + kZlibCrc32);

    const uint64_t chunk_bytes = uint64_t{kZlibHeaderBytes} + chunk.stream_size;
    const uint64_t sectors = (chunk_bytes + kSdfSectorBytes - 1) / kSdfSectorBytes;
    if (sector + sectors > pack.size() / kSdfSectorBytes)
    {
        throw xsflib::FormatError("the ZLIB chunk at " + SectorText(sector) + " runs past the pack's end");
    }

    chunk.sector_count = static_cast<uint32_t>(sectors);

    return chunk;
}

// Reads the R sectors of `segment`, from sector `sector` to the first sector of another kind. Returns the sector after
// them.
std::size_t ReadRSectors(std::span<const uint8_t> pack, std::size_t sector, SdfSegment& segment)
{
    const std::size_t sectors = pack.size() / kSdfSectorBytes;
    std::size_t end = sector;
    while (end < sectors && KindOf(pack, end) == SectorKind::kR)
    {
        end++;
    }

    segment.r_first_sector = static_cast<uint32_t>(sector);
    segment.r_sector_count = static_cast<uint32_t>(end - sector);
    segment.frame_count = xsflib::LoadBe32(Sector(pack, sector).data() + kRFrameCount);
    for (std::size_t s = sector; s < end; s++)
    {
        const uint8_t* bytes = Sector(pack, s).data();
        if (xsflib::LoadBe32(bytes + kRSectorCount) != segment.r_sector_count)
        {
            throw xsflib::FormatError(SectorText(s) + " gives " +
                                      std::to_string(xsflib::LoadBe32(bytes + kRSectorCount)) +
                                      " R sectors where its segment has " + std::to_string(segment.r_sector_count));
        }

        if (xsflib::LoadBe32(bytes + kRFrameCount) != segment.frame_count)
        {
            throw xsflib::FormatError(SectorText(s) + " gives another frame count than its segment's first R sector");
        }
    }

    return end;
}

// Reads the stream of `segment` that starts at the pair of sectors `sector`, with headers `left` and `right`, and ends
// before sector `end`.
SdfStream ReadStream(std::span<const uint8_t> pack, uint32_t segment, std::size_t sector, std::size_t end,
                     const SdfChannelHeader& left, const SdfChannelHeader& right)
{
    if ((end - sector) % kSdfChannels != 0)
    {
        throw xsflib::FormatError("the stream at " + SectorText(sector) + " has an odd number of sectors");
    }

    SdfStream stream;
    stream.segment = segment;
    stream.first_sector = static_cast<uint32_t>(sector);
    stream.sector_count = static_cast<uint32_t>(end - sector);
    stream.headers = {left, right};
    for (uint32_t c = 0; c < kSdfChannels; c++)
    {
        std::vector<uint8_t>& adpcm = stream.adpcm[c];
        adpcm.reserve(stream.sector_count / kSdfChannels * kSectorData);
        for (const uint32_t s : ChannelSectors(stream, c))
        {
            const std::size_t skip = s == stream.first_sector + c ? kSdfChannelHeaderBytes : 0;
            const std::span<const uint8_t> data = Sector(pack, s).subspan(kSdfSectorHeaderBytes + skip);
            adpcm.insert(adpcm.end(), data.begin(), data.end());
        }
    }
    // The samples before the nibble just past the channel's bytes.
    stream.sample_count = wave::DspAdpcmSampleAt(static_cast<uint32_t>(stream.adpcm[0].size() * 2));

    return stream;
}

// Reads the streams of segment `segment` in its A sectors, from sector `sector` to sector `end`, into `pack_streams`.
void ReadStreams(std::span<const uint8_t> pack, uint32_t segment, std::size_t sector, std::size_t end,
                 std::vector<SdfStream>& pack_streams)
{
    std::size_t start = sector;
    std::optional<SdfChannelHeader> left = ChannelHeaderAt(pack, sector);
    std::optional<SdfChannelHeader> right =
        sector + 1 < end ? ChannelHeaderAt(pack, sector + 1) : std::optional<SdfChannelHeader>{};
    if (!left || !right)
    {
        throw xsflib::FormatError("the A sectors at " + SectorText(sector) + " don't start with a stream's headers");
    }

    // A pair of sectors that both contain channel headers starts the next stream.
    for (std::size_t s = sector + kSdfChannels; s + 1 < end; s += kSdfChannels)
    {
        std::optional<SdfChannelHeader> next_left = ChannelHeaderAt(pack, s);
        std::optional<SdfChannelHeader> next_right = ChannelHeaderAt(pack, s + 1);
        if (next_left && next_right)
        {
            pack_streams.push_back(ReadStream(pack, segment, start, s, *left, *right));
            start = s;
            left = next_left;
            right = next_right;
        }
    }

    pack_streams.push_back(ReadStream(pack, segment, start, end, *left, *right));
}

} // namespace

SdfPack ReadSdfPack(std::span<const uint8_t> pack)
{
    if (pack.size() % kSdfSectorBytes != 0)
    {
        throw xsflib::FormatError("the pack's " + std::to_string(pack.size()) + " bytes aren't whole sectors");
    }

    SdfPack result;
    const std::size_t sectors = pack.size() / kSdfSectorBytes;
    std::size_t sector = 0;
    while (sector < sectors)
    {
        SdfSegment segment;
        const auto index = static_cast<uint32_t>(result.segments.size());
        if (KindOf(pack, sector) == SectorKind::kZlib)
        {
            segment.zlib = ReadZlibChunk(pack, sector);
            sector += segment.zlib->sector_count;
        }

        if (sector < sectors && KindOf(pack, sector) == SectorKind::kR)
        {
            sector = ReadRSectors(pack, sector, segment);
        }

        // The A sectors run to the next ZLIB chunk or the pack's end.
        const std::size_t first_a = sector;
        while (sector < sectors && KindOf(pack, sector) == SectorKind::kA)
        {
            sector++;
        }

        if (sector < sectors && KindOf(pack, sector) == SectorKind::kR)
        {
            throw xsflib::FormatError(SectorText(sector) + " is an R sector after A sectors");
        }

        segment.first_stream = static_cast<uint32_t>(result.streams.size());
        if (sector > first_a)
        {
            ReadStreams(pack, index, first_a, sector, result.streams);
        }

        segment.stream_count = static_cast<uint32_t>(result.streams.size()) - segment.first_stream;
        result.segments.push_back(segment);
    }

    return result;
}

std::vector<uint32_t> ChannelSectors(const SdfStream& stream, uint32_t channel)
{
    std::vector<uint32_t> sectors;
    for (uint32_t s = stream.first_sector + channel; s < stream.first_sector + stream.sector_count; s += kSdfChannels)
    {
        sectors.push_back(s);
    }

    return sectors;
}

std::pair<uint32_t, uint32_t> StreamSectors(const SdfStream& stream)
{
    return {stream.first_sector * kSdfSectorBytes, (stream.first_sector + stream.sector_count) * kSdfSectorBytes};
}

} // namespace ntdlib::nspace
