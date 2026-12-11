// SPDX-License-Identifier: MIT

// Tests of the reader of Geist's level packs (nspace/sdf_pack.h), on packs from testing/sdf_pack.h.

#include "ntdlib/nspace/sdf_pack.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/testing/check.h"

#include "byte_patterns.h"
#include "ntdlib/testing/sdf_pack.h"
#include "ntdlib/wave/adpcm.h"

using namespace ntdlib::nspace;
using namespace ntdlib::testing::sdf_pack;
using ntdlib::testing::BytePattern;
using ntdlib::testing::Join;
using xsflib::testing::Check;
using xsflib::testing::ErrorOf;

namespace
{

// `data` with zeros after it, up to `size` bytes.
std::vector<uint8_t> PaddedTo(std::vector<uint8_t> data, std::size_t size)
{
    data.resize(size, 0);

    return data;
}

ChannelHeader HeaderWith(uint16_t pred_scale, int16_t first_coef)
{
    ChannelHeader header;
    header.pred_scale = pred_scale;
    header.coefs[0] = first_coef;
    header.coefs[15] = -2;
    header.hist1 = 3;
    header.hist2 = -4;

    return header;
}

// Two segments, as the packs of the disc's levels have them: a cutscene's stream in the first; the cutscene's stream
// and two more in the second. Then a segment with no A sectors.
std::vector<uint8_t> LevelPack()
{
    return Join(
        {ZlibChunk(BytePattern(0x900, 1, 7), 0x4000, 0x12345678, 0xAB), RSectors(1, 2875),
         StreamASectors(HeaderWith(0x10, 100), HeaderWith(0x21, 200), BytePattern(0x780, 2, 7),
                        BytePattern(0x780, 3, 7)),
         ZlibChunk(BytePattern(0x10, 4, 7), 0x800, 0x9ABCDEF0), RSectors(3, 504),
         StreamASectors(HeaderWith(0x30, 300), HeaderWith(0x41, 400), BytePattern(0x780 + 0x7C0 * 2, 5, 7),
                        BytePattern(0x780 + 0x7C0 * 2, 6, 7)),
         StreamASectors(HeaderWith(0x52, 500), HeaderWith(0x63, 600), BytePattern(100, 7, 7), BytePattern(90, 8, 7)),
         StreamASectors(HeaderWith(0x74, 700), HeaderWith(0x05, 800), BytePattern(0x800, 9, 7),
                        BytePattern(0x7F0, 10, 7)),
         ZlibChunk(BytePattern(0x7E0, 11, 7), 0x1000, 1), RSectors(1, 30)});
}

void TestSegments()
{
    const std::vector<uint8_t> bytes = LevelPack();

    const SdfPack pack = ReadSdfPack(bytes);

    Check(pack.segments.size() == 3, "three segments");
    Check(pack.streams.size() == 4, "four streams");
    const SdfSegment& first = pack.segments[0];
    Check(first.zlib.has_value(), "the first segment's ZLIB chunk");
    Check(first.zlib->first_sector == 0 && first.zlib->sector_count == 2, "the first chunk takes sectors 0 and 1");
    Check(first.zlib->stream_size == 0x900 && first.zlib->inflated_size == 0x4000, "the first chunk's sizes");
    Check(first.zlib->crc32 == 0x12345678, "the first chunk's CRC-32");
    Check(first.r_first_sector == 2 && first.r_sector_count == 1, "the first segment's R sector");
    Check(first.frame_count == 2875, "the first segment's frame count");
    Check(first.first_stream == 0 && first.stream_count == 1, "the first segment's stream");
    const SdfSegment& second = pack.segments[1];
    Check(second.zlib->first_sector == 5 && second.zlib->sector_count == 1, "the second chunk takes one sector");
    Check(second.r_first_sector == 6 && second.r_sector_count == 3, "the second segment's R sectors");
    Check(second.frame_count == 504, "the second segment's frame count");
    Check(second.first_stream == 1 && second.stream_count == 3, "the second segment's streams");
    const SdfSegment& third = pack.segments[2];
    Check(third.zlib->first_sector == 21 && third.zlib->sector_count == 1, "a chunk of 0x800 bytes takes one sector");
    Check(third.stream_count == 0 && third.first_stream == 4, "the third segment has no stream");
    Check(third.frame_count == 30, "the third segment's frame count");
}

void TestStreams()
{
    const std::vector<uint8_t> bytes = LevelPack();

    const SdfPack pack = ReadSdfPack(bytes);

    // The sectors of each stream, and the segment that contains it.
    const std::vector<std::pair<uint32_t, uint32_t>> sectors = {{3, 2}, {9, 6}, {15, 2}, {17, 4}};
    const std::vector<uint32_t> segments = {0, 1, 1, 1};
    for (std::size_t i = 0; i < pack.streams.size(); i++)
    {
        const SdfStream& stream = pack.streams[i];
        Check(stream.first_sector == sectors[i].first && stream.sector_count == sectors[i].second,
              "the sectors of stream " + std::to_string(i));
        Check(stream.segment == segments[i], "the segment of stream " + std::to_string(i));
    }

    // The headers' fields.
    const SdfChannelHeader& left = pack.streams[1].headers[0];
    const SdfChannelHeader& right = pack.streams[1].headers[1];
    Check(left.sample_rate == 32000 && left.pred_scale == 0x30 && left.coefs[0] == 300 && left.coefs[15] == -2,
          "the left header's rate, predictor and scale, and coefficients");
    Check(left.gain == 0 && left.hist1 == 3 && left.hist2 == -4, "the left header's gain and history");
    Check(right.pred_scale == 0x41 && right.coefs[0] == 400, "the right header");

    // Each channel's bytes run on across its sectors, and the last sector's zeros count.
    Check(pack.streams[1].adpcm[0] == BytePattern(0x780 + 0x7C0 * 2, 5, 7), "the left bytes of three sectors");
    Check(pack.streams[1].adpcm[1] == BytePattern(0x780 + 0x7C0 * 2, 6, 7), "the right bytes of three sectors");
    Check(pack.streams[2].adpcm[0] == PaddedTo(BytePattern(100, 7, 7), 0x780),
          "a short channel's bytes with its zeros");
    Check(pack.streams[2].adpcm[1] == PaddedTo(BytePattern(90, 8, 7), 0x780),
          "a shorter channel takes the same sectors");
    Check(pack.streams[3].adpcm[1] == PaddedTo(BytePattern(0x7F0, 10, 7), 0x780 + 0x7C0),
          "the right bytes of two sectors");
    Check(pack.streams[0].sample_count == 0x780 / 8 * 14, "the samples of one sector a channel");
    Check(pack.streams[1].sample_count == (0x780 + 0x7C0 * 2) / 8 * 14, "the samples of three sectors a channel");
}

void TestChannelSectors()
{
    const std::vector<uint8_t> bytes = LevelPack();

    const SdfPack pack = ReadSdfPack(bytes);

    Check(ChannelSectors(pack.streams[1], 0) == std::vector<uint32_t>{9, 11, 13}, "the left channel's sectors");
    Check(ChannelSectors(pack.streams[1], 1) == std::vector<uint32_t>{10, 12, 14}, "the right channel's sectors");
    Check(StreamSectors(pack.streams[1]) == std::pair<uint32_t, uint32_t>{9 * 0x800, 15 * 0x800},
          "the bytes of a stream's sectors");
    Check(StreamSectors(pack.streams[3]) == std::pair<uint32_t, uint32_t>{17 * 0x800, 21 * 0x800},
          "the bytes of the segment's last stream");
}

// A pack of A sectors only, as motorcycle_test is.
void TestStreamsAlone()
{
    const std::vector<uint8_t> bytes =
        Join({StreamASectors(HeaderWith(1, 1), HeaderWith(2, 2), BytePattern(0x900, 1, 7), BytePattern(0x900, 2, 7)),
              StreamASectors(HeaderWith(3, 3), HeaderWith(4, 4), BytePattern(10, 3, 7), BytePattern(10, 4, 7))});

    const SdfPack pack = ReadSdfPack(bytes);

    Check(pack.segments.size() == 1, "one segment");
    Check(!pack.segments[0].zlib && pack.segments[0].r_sector_count == 0 && pack.segments[0].frame_count == 0,
          "no ZLIB chunk and no R sector");
    Check(pack.streams.size() == 2 && pack.streams[1].first_sector == 4, "two streams");
}

// A stream's bytes decode with the header's coefficients and history, as the samples that DecodeDspAdpcm gives the
// same bytes.
void TestDecode()
{
    std::vector<uint8_t> adpcm = BytePattern(0x780 + 0x7C0, 9, 7);
    for (std::size_t i = 0; i < adpcm.size(); i += 8)
    {
        adpcm[i] = static_cast<uint8_t>(i / 8 % 8 << 4 | 3); // a predictor of 0 to 7 and a shift of 3
    }

    ChannelHeader header = HeaderWith(adpcm[0], 1500);
    header.coefs = {1500, -700, 1800, -900, 2000, -1000, 1000, 0, 500, 200, 0, 0, -300, 100, 1900, -950};
    const std::vector<uint8_t> bytes = StreamASectors(header, header, adpcm, adpcm);
    const std::vector<int16_t> expected =
        ntdlib::wave::DecodeDspAdpcm(adpcm, 4000, header.coefs, 3, -4, ntdlib::wave::DspAdpcmSum::kWide);

    const SdfPack pack = ReadSdfPack(bytes);
    const SdfStream& stream = pack.streams[0];
    const std::vector<int16_t> decoded =
        ntdlib::wave::DecodeDspAdpcm(stream.adpcm[1], 4000, stream.headers[1].coefs, stream.headers[1].hist1,
                                     stream.headers[1].hist2, ntdlib::wave::DspAdpcmSum::kWide);

    Check(decoded == expected, "the right channel decodes across its sectors");
}

// The reader's errors, each on a pack that's damaged in one place.
void TestErrors()
{
    const std::vector<uint8_t> good = LevelPack();
    const auto error = [](std::vector<uint8_t> bytes)
    {
        return ErrorOf<xsflib::FormatError>([&bytes] { ReadSdfPack(bytes); });
    };

    std::vector<uint8_t> cut = good;
    cut.resize(cut.size() - 1);
    Check(error(cut).find("aren't whole sectors") != std::string::npos, "a pack cut short");

    std::vector<uint8_t> unknown = good;
    unknown[4 * 0x800 + 3] = 0x42;
    Check(error(unknown).find("sector 4 of the pack is neither") != std::string::npos, "a sector of no kind");

    std::vector<uint8_t> long_chunk = good;
    long_chunk[21 * 0x800 + 12] = 0xFF;
    long_chunk[21 * 0x800 + 13] = 0xFF;
    Check(error(long_chunk).find("runs past the pack's end") != std::string::npos, "a ZLIB chunk past the end");

    std::vector<uint8_t> count = good;
    count[7 * 0x800 + 7] = 2;
    Check(error(count).find("sector 7 of the pack gives 2 R sectors where its segment has 3") != std::string::npos,
          "an R sector with another number");

    std::vector<uint8_t> frames = good;
    frames[8 * 0x800 + 11] = 1;
    Check(error(frames).find("another frame count") != std::string::npos, "an R sector with another frame count");

    const std::vector<uint8_t> r_after_a =
        Join({RSectors(1, 1), StreamASectors(HeaderWith(1, 1), HeaderWith(1, 1), {}, {}), RSectors(1, 1)});
    Check(error(r_after_a).find("an R sector after A sectors") != std::string::npos, "an R sector after A sectors");

    const std::vector<uint8_t> no_headers = Join({RSectors(1, 1), ASector({}), ASector({})});
    Check(error(no_headers).find("don't start with a stream's headers") != std::string::npos,
          "A sectors with no headers");

    const std::vector<uint8_t> odd =
        Join({StreamASectors(HeaderWith(1, 1), HeaderWith(1, 1), BytePattern(0x900, 1, 7), {}), ASector({})});
    Check(error(odd).find("an odd number of sectors") != std::string::npos, "a stream of an odd number of sectors");
}

} // namespace

int main()
{
    TestSegments();
    TestStreams();
    TestChannelSectors();
    TestStreamsAlone();
    TestDecode();
    TestErrors();

    return xsflib::testing::Summary("sdf_pack");
}
