// SPDX-License-Identifier: MIT

// Tests of the file container ROM.TOC and ROM.WAD (ntdlib/rockstar/wad.h) and of its streams
// (ntdlib/rockstar/streams.h), on indices, stream tables and cartridge images that the tests build.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/testing/check.h"

#include "ntdlib/ntr/rom.h"
#include "ntdlib/rockstar/streams.h"
#include "ntdlib/rockstar/wad.h"
#include "ntdlib/testing/nds_files.h"

using xsflib::testing::ErrorOf;

namespace
{

namespace rockstar = ntdlib::rockstar;
namespace nds_files = ntdlib::testing::nds_files;
using Bytes = std::vector<uint8_t>;

void Put16(Bytes& bytes, std::size_t at, uint32_t value)
{
    bytes[at] = static_cast<uint8_t>(value);
    bytes[at + 1] = static_cast<uint8_t>(value >> 8);
}

void Put32(Bytes& bytes, std::size_t at, uint32_t value)
{
    Put16(bytes, at, value);
    Put16(bytes, at + 2, value >> 16);
}

// An index file: the count of the records' bytes, the 8-byte records (a 24-bit hash, a 24-bit offset in units of 256
// bytes and a 16-bit size index), the count of sizes and the sizes. The records stay in the given order.
struct TocRecord
{
    uint32_t hash = 0;
    uint32_t offset = 0; // in bytes, a multiple of 256
    uint16_t size_index = 0;
};

Bytes Toc(const std::vector<TocRecord>& records, const std::vector<uint32_t>& sizes)
{
    Bytes toc(4 + 8 * records.size() + 4 + 4 * sizes.size());
    Put32(toc, 0, static_cast<uint32_t>(8 * records.size()));
    std::size_t at = 4;
    for (const TocRecord& record : records)
    {
        Put32(toc, at, record.hash);
        Put32(toc, at + 3, record.offset / 256);
        Put16(toc, at + 6, record.size_index);
        at += 8;
    }
    Put32(toc, at, static_cast<uint32_t>(sizes.size()));
    at += 4;
    for (const uint32_t size : sizes)
    {
        Put32(toc, at, size);
        at += 4;
    }

    return toc;
}

// Three files: the stream files' hashes, and one more. Two records share a size.
const std::vector<TocRecord> kRecords = {
    {0xB179AF, 0x300, 1},
    {0xBDBAC8, 0x200, 0},
    {0xF9AB08, 0x000, 0},
};
const std::vector<uint32_t> kSizes = {0x180, 0x40};

void TestNameHash()
{
    // The names that Grand Theft Auto: Chinatown Wars looks up, with the hashes of the records that its search finds.
    XSFLIB_CHECK(rockstar::NameHash("strippedwav.bin") == 0xF9AB08);
    XSFLIB_CHECK(rockstar::NameHash("strippedwavheader.bin") == 0xBDBAC8);
    XSFLIB_CHECK(rockstar::NameHash("utility.bin") == 0xB179AF);

    // A letter hashes in upper case.
    XSFLIB_CHECK(rockstar::NameHash("STRIPPEDWAV.BIN") == 0xF9AB08);
    XSFLIB_CHECK(rockstar::NameHash("StrippedWav.Bin") == 0xF9AB08);
    XSFLIB_CHECK(rockstar::NameHash("") == 0);
}

void TestIndex()
{
    const rockstar::WadIndex index = rockstar::WadIndex::Parse(Toc(kRecords, kSizes));
    XSFLIB_CHECK(index.Records().size() == 3);
    XSFLIB_CHECK(index.Records()[0].hash == 0xB179AF && index.Records()[0].offset == 0x300 &&
                 index.Records()[0].size_index == 1);
    XSFLIB_CHECK(index.Sizes() == kSizes);

    XSFLIB_CHECK(index.Find("strippedwav.bin") == (rockstar::WadFile{0x000, 0x180}));
    XSFLIB_CHECK(index.Find("STRIPPEDWAVHEADER.BIN") == (rockstar::WadFile{0x200, 0x180}));
    XSFLIB_CHECK(index.Find("utility.bin") == (rockstar::WadFile{0x300, 0x40}));
    XSFLIB_CHECK(!index.Find("missing.bin"));
}

void TestIndexRefusals()
{
    using rockstar::WadIndex;
    // Records out of order.
    const std::vector<TocRecord> unsorted = {kRecords[1], kRecords[0], kRecords[2]};
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { WadIndex::Parse(Toc(unsorted, kSizes)); }).empty());

    // A record names no size.
    std::vector<TocRecord> no_size = kRecords;
    no_size[2].size_index = 2;
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { WadIndex::Parse(Toc(no_size, kSizes)); }).empty());

    // The sizes pass the end.
    Bytes cut = Toc(kRecords, kSizes);
    cut.pop_back();
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { WadIndex::Parse(cut); }).empty());

    // The records' bytes aren't a multiple of 8.
    Bytes odd = Toc(kRecords, kSizes);
    Put32(odd, 0, 23);
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { WadIndex::Parse(odd); }).empty());

    // The records pass the end.
    Bytes long_count = Toc(kRecords, kSizes);
    Put32(long_count, 0, 0x1000);
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { WadIndex::Parse(long_count); }).empty());
}

void TestFindInImage()
{
    Bytes wad(0x340);
    for (std::size_t i = 0; i < wad.size(); i++)
    {
        wad[i] = static_cast<uint8_t>(i / 256);
    }

    nds_files::Image spec;
    spec.files = {{"ROM.TOC", Toc(kRecords, kSizes)}, {"ROM.WAD", wad}, {"data/other.bin", Bytes(8, 1)}};
    const auto [image, ids] = nds_files::BuildImage(spec);
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);
    XSFLIB_CHECK(rockstar::HasWad(rom));

    const uint32_t wad_start = rom.Files().at(ids[1]).start;
    const std::optional<rockstar::WadPlace> streams = rockstar::FindWadFile(rom, "strippedwav.bin");
    XSFLIB_CHECK(streams == (rockstar::WadPlace{wad_start, 0x180}));
    const std::optional<rockstar::WadPlace> utility = rockstar::FindWadFile(rom, "utility.bin");
    XSFLIB_CHECK(utility == (rockstar::WadPlace{wad_start + 0x300, 0x40}));
    XSFLIB_CHECK(utility && image[utility->image_offset] == 3);
    XSFLIB_CHECK(!rockstar::FindWadFile(rom, "missing.bin"));

    // A file that passes the end of ROM.WAD.
    nds_files::Image short_wad = spec;
    short_wad.files[1].second.resize(0x320);
    const Bytes short_image = nds_files::BuildImage(short_wad).first;
    const ntdlib::ntr::Rom short_rom = ntdlib::ntr::Rom::Parse(short_image);
    XSFLIB_CHECK(rockstar::FindWadFile(short_rom, "strippedwav.bin"));
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::FindWadFile(short_rom, "utility.bin"); }).empty());

    // No container.
    nds_files::Image without;
    without.files = {{"ROM.TOC", Toc(kRecords, kSizes)}};
    const Bytes without_image = nds_files::BuildImage(without).first;
    const ntdlib::ntr::Rom without_rom = ntdlib::ntr::Rom::Parse(without_image);
    XSFLIB_CHECK(!rockstar::HasWad(without_rom));
    XSFLIB_CHECK(!rockstar::FindWadFile(without_rom, "strippedwav.bin"));
}

// A record of the stream table: the fields that streams.h names, at their offsets.
Bytes StreamTableRecord(const rockstar::StreamRecord& record)
{
    Bytes bytes(40);
    Put16(bytes, 0x00, record.format_tag);
    Put16(bytes, 0x02, record.channels);
    Put32(bytes, 0x04, record.rate);
    Put32(bytes, 0x08, record.bytes_per_second);
    Put16(bytes, 0x0C, record.block_align);
    Put16(bytes, 0x0E, record.bits);
    Put32(bytes, 0x10, record.offset);
    Put32(bytes, 0x14, record.size);
    Put32(bytes, 0x18, record.sector_size);
    Put16(bytes, 0x1C, record.adpcm ? 1 : 0);
    Put32(bytes, 0x24, record.blocks);
    return bytes;
}

const rockstar::StreamRecord kAdpcm = {
    .format_tag = 1,
    .channels = 1,
    .rate = 16000,
    .bytes_per_second = 32000,
    .block_align = 2,
    .bits = 16,
    .offset = 0,
    .size = 0x804 * 30,
    .sector_size = 0x804 * 30,
    .adpcm = true,
    .blocks = 18,
};
const rockstar::StreamRecord kPcm = {
    .format_tag = 1,
    .channels = 1,
    .rate = 16000,
    .bytes_per_second = 16000,
    .block_align = 1,
    .bits = 8,
    .offset = 0x10000,
    .size = 0x30100,
    .sector_size = 0x30200,
    .adpcm = false,
    .blocks = 0,
};

void TestStreamTable()
{
    Bytes table = StreamTableRecord(kAdpcm);
    const Bytes pcm = StreamTableRecord(kPcm);
    table.insert(table.end(), pcm.begin(), pcm.end());
    const std::vector<rockstar::StreamRecord> records = rockstar::ParseStreamTable(table);
    XSFLIB_CHECK(records.size() == 2);
    XSFLIB_CHECK(records[0] == kAdpcm);
    XSFLIB_CHECK(records[1] == kPcm);

    // The table in an image: two records of 40 bytes in a container file of 80 bytes.
    const std::vector<TocRecord> toc_records = {{0xBDBAC8, 0x000, 0}, {0xF9AB08, 0x100, 1}};
    Bytes wad(0x200);
    std::ranges::copy(table, wad.begin());
    nds_files::Image spec;
    spec.files = {{"ROM.TOC", Toc(toc_records, {80, 0x100})}, {"ROM.WAD", wad}};
    const Bytes image = nds_files::BuildImage(spec).first;
    const std::optional<std::vector<rockstar::StreamRecord>> read =
        rockstar::ReadStreamTable(ntdlib::ntr::Rom::Parse(image));
    XSFLIB_CHECK(read == (std::vector<rockstar::StreamRecord>{kAdpcm, kPcm}));

    // No table, and a table that isn't a multiple of 40 bytes.
    spec.files[0].second = Toc({toc_records[1]}, {80, 0x100});
    const Bytes without = nds_files::BuildImage(spec).first;
    XSFLIB_CHECK(!rockstar::ReadStreamTable(ntdlib::ntr::Rom::Parse(without)));
    spec.files[0].second = Toc(toc_records, {81, 0x100});
    const Bytes odd_image = nds_files::BuildImage(spec).first;
    const ntdlib::ntr::Rom odd_rom = ntdlib::ntr::Rom::Parse(odd_image);
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::ReadStreamTable(odd_rom); }).empty());

    table.push_back(0);
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::ParseStreamTable(table); }).empty());
    XSFLIB_CHECK(rockstar::ParseStreamTable({}).empty());
}

void TestPasses()
{
    // IMA-ADPCM: the chunks that end within the size. kAdpcm has 30 blocks: two chunks, and 6 blocks that no pass
    // plays.
    constexpr uint32_t kChunkBytes = rockstar::kAdpcmChunkBlocks * rockstar::kAdpcmBlockBytes;
    XSFLIB_CHECK(rockstar::PassOf(kAdpcm) ==
                 (rockstar::StreamPass{2, 2 * rockstar::kAdpcmChunkSamples, 2 * kChunkBytes}));
    rockstar::StreamRecord whole = kAdpcm;
    whole.size = 3 * kChunkBytes;
    XSFLIB_CHECK(rockstar::PassOf(whole).chunks == 3);
    whole.size = 3 * kChunkBytes - 1;
    XSFLIB_CHECK(rockstar::PassOf(whole).chunks == 2);

    // PCM: the chunks that end within the size at 0x18, and one chunk for a shorter stream.
    XSFLIB_CHECK(rockstar::PassOf(kPcm) ==
                 (rockstar::StreamPass{2, 2 * rockstar::kPcmChunkSamples, 2 * rockstar::kPcmChunkSamples}));
    rockstar::StreamRecord short_pcm = kPcm;
    short_pcm.sector_size = 0x10000;
    XSFLIB_CHECK(rockstar::PassOf(short_pcm).chunks == 1);
}

void TestPlayedSamples()
{
    // 8-bit PCM: as stored.
    const Bytes pcm = {0x00, 0x01, 0x7F, 0x80, 0xFF};
    XSFLIB_CHECK(rockstar::PlayedSamples(kPcm, pcm, 5) == (std::vector<int8_t>{0, 1, 127, -128, -1}));
    XSFLIB_CHECK(rockstar::PlayedSamples(kPcm, pcm, 3).size() == 3);

    // IMA-ADPCM: two blocks, each from its header, and the high byte of each sample. The first block's header gives
    // 1000 and index 0. Its first byte has the nibbles 7 (the low one) and 0. The step 7 gives 0 + 7 + 3 + 1 = +11, and
    // the index moves to 8. The step 16 then gives 16 >> 3 = +2. 1011 and 1013 keep the high byte 3. The second block's
    // header gives -250 and index 1. Its first nibble 0x9, with the step 8, gives -(1 + 2) = -3: -253 keeps -1.
    Bytes adpcm(2 * rockstar::kAdpcmBlockBytes);
    Put16(adpcm, 0, 1000);
    adpcm[2] = 0;
    adpcm[4] = 0x07;
    Put16(adpcm, rockstar::kAdpcmBlockBytes, static_cast<uint16_t>(-250));
    adpcm[rockstar::kAdpcmBlockBytes + 2] = 1;
    adpcm[rockstar::kAdpcmBlockBytes + 4] = 0x09;
    const std::vector<int8_t> samples = rockstar::PlayedSamples(kAdpcm, adpcm, 2 * rockstar::kAdpcmBlockSamples);
    XSFLIB_CHECK(samples.size() == 2 * rockstar::kAdpcmBlockSamples);
    XSFLIB_CHECK(samples[0] == 3 && samples[1] == 3);
    XSFLIB_CHECK(samples[rockstar::kAdpcmBlockSamples] == -1);

    // A part of a block, and a block cut short.
    XSFLIB_CHECK(rockstar::PlayedSamples(kAdpcm, adpcm, 5).size() == 5);
    const std::vector<uint8_t> one_and_a_bit(adpcm.begin(), adpcm.begin() + rockstar::kAdpcmBlockBytes + 10);
    XSFLIB_CHECK(rockstar::PlayedSamples(kAdpcm, one_and_a_bit, 2 * rockstar::kAdpcmBlockSamples).size() ==
                 rockstar::kAdpcmBlockSamples);

    rockstar::StreamRecord stereo = kPcm;
    stereo.channels = 2;
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::PlayedSamples(stereo, pcm, 5); }).empty());
}

} // namespace

int main()
{
    TestNameHash();
    TestIndex();
    TestIndexRefusals();
    TestFindInImage();
    TestStreamTable();
    TestPasses();
    TestPlayedSamples();

    return xsflib::testing::Summary("the ROM.TOC and ROM.WAD container and its streams");
}
