// SPDX-License-Identifier: MIT

// Tests of the file container ROM.TOC and ROM.WAD (ntdlib/rockstar/wad.h) and of its streams
// (ntdlib/rockstar/streams.h), on indices, stream tables and cartridge images that the tests build.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/known_bugs.h"
#include "xsflib/testing/check.h"

#include "ntdlib/ntr/rom.h"
#include "ntdlib/rockstar/streams.h"
#include "ntdlib/rockstar/wad.h"
#include "ntdlib/testing/nds_files.h"
#include "ntdlib/testing/rockstar_files.h"

using xsflib::testing::ErrorOf;

namespace
{

namespace rockstar = ntdlib::rockstar;
namespace nds_files = ntdlib::testing::nds_files;
using ntdlib::testing::rockstar_files::Bytes;
using ntdlib::testing::rockstar_files::kStreamFileHash;
using ntdlib::testing::rockstar_files::kStreamTableHash;
using ntdlib::testing::rockstar_files::kUtilityHash;
using ntdlib::testing::rockstar_files::StreamTableRecord;
using ntdlib::testing::rockstar_files::Toc;
using ntdlib::testing::rockstar_files::TocRecord;

// Three files: the stream files' hashes, and one more. Two records share a size.
const std::vector<TocRecord> kRecords = {
    {kUtilityHash, 0x300, 1},
    {kStreamTableHash, 0x200, 0},
    {kStreamFileHash, 0x000, 0},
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
    xsflib::StoreLe32(odd.data(), 23);
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { WadIndex::Parse(odd); }).empty());

    // The records pass the end.
    Bytes long_count = Toc(kRecords, kSizes);
    xsflib::StoreLe32(long_count.data(), 0x1000);
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { WadIndex::Parse(long_count); }).empty());
}

void TestFindInImage()
{
    // ROM.WAD ends where the table ends.
    Bytes wad(0x380);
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

    // The bytes of a file, by its name and by its hash.
    const std::optional<std::span<const uint8_t>> utility_bytes = rockstar::WadFileBytes(rom, "utility.bin");
    XSFLIB_CHECK(utility_bytes && utility_bytes->data() == image.data() + wad_start + 0x300 &&
                 utility_bytes->size() == 0x40);
    XSFLIB_CHECK(!rockstar::WadFileBytes(rom, "missing.bin"));
    const std::map<uint32_t, std::span<const uint8_t>> by_hash = rockstar::WadFilesByHash(rom);
    XSFLIB_CHECK(by_hash.size() == 3);
    XSFLIB_CHECK(by_hash.at(kUtilityHash).data() == utility_bytes->data() && by_hash.at(kUtilityHash).size() == 0x40);
    XSFLIB_CHECK(by_hash.at(kStreamTableHash).data() == image.data() + wad_start + 0x200 &&
                 by_hash.at(kStreamTableHash).size() == 0x180);
    XSFLIB_CHECK(by_hash.at(kStreamFileHash).data() == image.data() + wad_start &&
                 by_hash.at(kStreamFileHash).size() == 0x180);

    // A file that passes the end of ROM.WAD.
    nds_files::Image short_wad = spec;
    short_wad.files[1].second.resize(0x320);
    const Bytes short_image = nds_files::BuildImage(short_wad).first;
    const ntdlib::ntr::Rom short_rom = ntdlib::ntr::Rom::Parse(short_image);
    XSFLIB_CHECK(rockstar::FindWadFile(short_rom, "strippedwav.bin"));
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::FindWadFile(short_rom, "utility.bin"); }).empty());
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::WadFileBytes(short_rom, "utility.bin"); }).empty());
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::WadFilesByHash(short_rom); }).empty());

    // A partial image that ends in ROM.WAD, before utility.bin.
    const Bytes partial_image(image.begin(), image.begin() + wad_start + 0x280);
    const ntdlib::ntr::Rom partial_rom = ntdlib::ntr::Rom::ParsePartial(partial_image);
    XSFLIB_CHECK(rockstar::WadFileBytes(partial_rom, "strippedwav.bin"));
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::WadFileBytes(partial_rom, "utility.bin"); }).empty());
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::WadFilesByHash(partial_rom); }).empty());

    // No container.
    nds_files::Image without;
    without.files = {{"ROM.TOC", Toc(kRecords, kSizes)}};
    const Bytes without_image = nds_files::BuildImage(without).first;
    const ntdlib::ntr::Rom without_rom = ntdlib::ntr::Rom::Parse(without_image);
    XSFLIB_CHECK(!rockstar::HasWad(without_rom));
    XSFLIB_CHECK(!rockstar::FindWadFile(without_rom, "strippedwav.bin"));
    XSFLIB_CHECK(rockstar::WadFilesByHash(without_rom).empty());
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
    const std::vector<TocRecord> toc_records = {{kStreamTableHash, 0x000, 0}, {kStreamFileHash, 0x100, 1}};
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
    XSFLIB_CHECK(rockstar::PassOf(kAdpcm) ==
                 (rockstar::StreamPass{2, 2 * rockstar::kAdpcmChunkSamples, 2 * rockstar::kAdpcmChunkBytes}));
    rockstar::StreamRecord whole = kAdpcm;
    whole.size = 3 * rockstar::kAdpcmChunkBytes;
    XSFLIB_CHECK(rockstar::PassOf(whole).chunks == 3);
    whole.size = 3 * rockstar::kAdpcmChunkBytes - 1;
    XSFLIB_CHECK(rockstar::PassOf(whole).chunks == 2);

    // PCM: the chunks that end within the size at 0x18, and one chunk for a shorter stream.
    XSFLIB_CHECK(rockstar::PassOf(kPcm) ==
                 (rockstar::StreamPass{2, 2 * rockstar::kPcmChunkSamples, 2 * rockstar::kPcmChunkSamples}));
    rockstar::StreamRecord short_pcm = kPcm;
    short_pcm.sector_size = 0x10000;
    XSFLIB_CHECK(rockstar::PassOf(short_pcm).chunks == 1);

    // The samples of the data: whole blocks of IMA-ADPCM, and a byte a sample of PCM.
    XSFLIB_CHECK(rockstar::SamplesIn(kAdpcm, 2 * rockstar::kAdpcmBlockBytes - 1) == rockstar::kAdpcmBlockSamples);
    XSFLIB_CHECK(rockstar::SamplesIn(kPcm, 1001) == 1001);
}

void TestPlayedSamples()
{
    // 8-bit PCM: as stored.
    const Bytes pcm = {0x00, 0x01, 0x7F, 0x80, 0xFF};
    XSFLIB_CHECK(rockstar::PlayedSamples(kPcm, pcm, 5) == (std::vector<int8_t>{0, 1, 127, -128, -1}));
    XSFLIB_CHECK(rockstar::PlayedSamples(kPcm, pcm, 3).size() == 3);

    // IMA-ADPCM: two blocks, each from its header, and the high byte of each sample. The first block's header gives
    // 1016 and index 0, and the block plays 1016 first. The low nibble of the first byte (5) isn't read. Its high
    // nibble 0, with the step 7, gives +0: 1016, and the index stays at 0. The low nibble of the second byte, 4, gives
    // 0 + 7 = +7: 1023, and the index moves to 2. Its high nibble 0, with the step 9, gives +1: 1024. The high bytes
    // are 3, 3, 3 and 4. A decoder that read the low nibble of the first byte after the header would play 3, 4, 4 and
    // 4, and one that played the header's sample only through the nibbles, the low nibble first, 4, 4, 4 and 4.
    Bytes adpcm(2 * rockstar::kAdpcmBlockBytes);
    xsflib::StoreLe16(adpcm.data(), 1016);
    adpcm[2] = 0;
    adpcm[4] = 0x05;
    adpcm[5] = 0x04;

    // The second block's header gives 0x7FF8 and index 88, the step 32767. Its first nibble, 0, gives 32767 >> 3 =
    // +4095 and passes 0x7FFF. The known bug plays 4095, high byte 15. The fix plays 0x7FFF, high byte 127.
    xsflib::StoreLe16(&adpcm[rockstar::kAdpcmBlockBytes], 0x7FF8);
    adpcm[rockstar::kAdpcmBlockBytes + 2] = 88;

    const std::vector<int8_t> samples = rockstar::PlayedSamples(kAdpcm, adpcm, 2 * rockstar::kAdpcmBlockSamples);
    const std::vector<int8_t> fixed = rockstar::PlayedSamples(kAdpcm, adpcm, 2 * rockstar::kAdpcmBlockSamples,
                                                              xsflib::KnownBugs(xsflib::KnownBugSetting::kFix, false));

    XSFLIB_CHECK(samples.size() == 2 * rockstar::kAdpcmBlockSamples);
    XSFLIB_CHECK(std::vector<int8_t>(samples.begin(), samples.begin() + 4) == (std::vector<int8_t>{3, 3, 3, 4}));
    XSFLIB_CHECK(samples[rockstar::kAdpcmBlockSamples] == 127 && samples[rockstar::kAdpcmBlockSamples + 1] == 15);
    XSFLIB_CHECK(fixed[rockstar::kAdpcmBlockSamples] == 127 && fixed[rockstar::kAdpcmBlockSamples + 1] == 127);
    XSFLIB_CHECK(std::equal(samples.begin(), samples.begin() + rockstar::kAdpcmBlockSamples, fixed.begin()));

    // A difference past 0x7FFF: the header gives 0x7FF8 and index 88, and the nibble 7 gives 4095 + 32767 + 16383 +
    // 8191 = 61436 (0xEFFC). The known bug plays it whole, high byte 0xEF, and the next nibble 0 then passes 0x7FFF
    // again: 4095, high byte 15.
    adpcm[rockstar::kAdpcmBlockBytes + 4] = 0x70;
    const std::vector<int8_t> wide = rockstar::PlayedSamples(kAdpcm, adpcm, 2 * rockstar::kAdpcmBlockSamples);
    XSFLIB_CHECK(wide[rockstar::kAdpcmBlockSamples + 1] == static_cast<int8_t>(0xEF));
    XSFLIB_CHECK(wide[rockstar::kAdpcmBlockSamples + 2] == 15);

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
