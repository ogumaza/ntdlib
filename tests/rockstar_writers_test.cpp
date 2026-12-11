// SPDX-License-Identifier: MIT

// Tests of the writers of the file container ROM.TOC and ROM.WAD (ntdlib/rockstar/wad.h) and of its streams
// (ntdlib/rockstar/streams.h), on files that the tests build. The tests read what the library writes through the
// library's readers, and compare it with what testing/rockstar_toc.h and testing/rockstar_stream_table.h write by hand.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/known_bugs.h"
#include "xsflib/testing/check.h"

#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/rom_writer.h"
#include "ntdlib/rockstar/streams.h"
#include "ntdlib/rockstar/wad.h"
#include "ntdlib/testing/rockstar_files.h"
#include "ntdlib/wave/adpcm.h"
#include "ntdlib/wave/encode_ima.h"

using xsflib::testing::ErrorOf;

namespace
{

namespace rockstar = ntdlib::rockstar;
using ntdlib::testing::rockstar_files::Bytes;
using ntdlib::testing::rockstar_files::kStreamFileHash;
using ntdlib::testing::rockstar_files::kStreamTableHash;
using ntdlib::testing::rockstar_files::kUtilityHash;
using ntdlib::testing::rockstar_files::StreamImage;
using ntdlib::testing::rockstar_files::StreamTable;
using ntdlib::testing::rockstar_files::Toc;
using ntdlib::testing::rockstar_files::TocRecord;
using Files = std::map<std::string, std::vector<uint8_t>, std::less<>>;

// A stream of IMA-ADPCM of `blocks` blocks and one of 8-bit PCM of `size` bytes, at offset 0, as the game's table
// gives them.
rockstar::StreamRecord AdpcmRecord(uint32_t blocks)
{
    return {.format_tag = 1,
            .channels = 1,
            .rate = 16000,
            .bytes_per_second = 32000,
            .block_align = 2,
            .bits = 16,
            .size = blocks * rockstar::kAdpcmBlockBytes,
            .sector_size = blocks * rockstar::kAdpcmBlockBytes,
            .adpcm = true,
            .blocks = blocks - rockstar::kAdpcmChunkBlocks};
}

rockstar::StreamRecord PcmRecord(uint32_t size)
{
    return {.format_tag = 1,
            .channels = 1,
            .rate = 16000,
            .bytes_per_second = 16000,
            .block_align = 1,
            .bits = 8,
            .size = size,
            .sector_size = (size / rockstar::kSectorBytes + 1) * rockstar::kSectorBytes};
}

// A wave of `count` 16-bit samples: a slow saw that IMA-ADPCM follows closely.
std::vector<int16_t> Saw(std::size_t count)
{
    std::vector<int16_t> samples(count);
    for (std::size_t i = 0; i < count; i++)
    {
        samples[i] = static_cast<int16_t>(static_cast<int>(i % 400) * 100 - 20000);
    }

    return samples;
}

// A stream of IMA-ADPCM of one chunk, the shortest that Resized takes: the first chunk of an encoding of a short saw.
// The game's channel plays only part of it (ChannelBytes).
std::vector<uint8_t> OneChunk()
{
    std::vector<uint8_t> blocks = rockstar::EncodeStream(true, Saw(1000));
    blocks.resize(rockstar::kAdpcmChunkBytes);

    return blocks;
}

void TestIndexBytes()
{
    const std::vector<TocRecord> toc = {
        {kUtilityHash, 0x300, 1}, {kStreamTableHash, 0x200, 0}, {kStreamFileHash, 0, 0}};
    const std::vector<uint32_t> sizes = {0x180, 0x40};
    std::vector<rockstar::WadRecord> records;
    for (const TocRecord& record : toc)
    {
        records.push_back({.hash = record.hash, .offset = record.offset, .size_index = record.size_index});
    }

    const std::vector<uint8_t> bytes = rockstar::IndexBytes(records, sizes);

    XSFLIB_CHECK(bytes == Toc(toc, sizes));
    XSFLIB_CHECK(rockstar::WadIndex::Parse(bytes).Sizes() == sizes);

    // A record that the index can't hold.
    std::vector<rockstar::WadRecord> bad = records;
    bad[0].offset = 0x301;
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>([&] { rockstar::IndexBytes(bad, sizes); }).empty());
    bad = records;
    bad[0].size_index = 2;
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>([&] { rockstar::IndexBytes(bad, sizes); }).empty());
    bad = records;
    bad[0].hash = 0x1000000;
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>([&] { rockstar::IndexBytes(bad, sizes); }).empty());
}

void TestResized()
{
    // IMA-ADPCM: the size and the sectors hold the blocks rounded up to a sector, and the field holds the blocks less
    // 12. The format's fields and the offset stay.
    rockstar::StreamRecord adpcm = AdpcmRecord(30);
    adpcm.offset = 0x1000;
    const rockstar::StreamRecord longer = rockstar::Resized(adpcm, 40 * rockstar::kAdpcmBlockBytes);
    XSFLIB_CHECK(longer.size == 82432 && longer.sector_size == 82432 && longer.blocks == 28);
    XSFLIB_CHECK(longer.offset == 0x1000 && longer.rate == 16000 && longer.adpcm && longer.bits == 16);
    XSFLIB_CHECK(rockstar::PassOf(longer).chunks == 3);

    // PCM: the size, and its sectors rounded down with one more.
    const rockstar::StreamRecord pcm = rockstar::Resized(PcmRecord(1000), 0x30000);
    XSFLIB_CHECK(pcm.size == 0x30000 && pcm.sector_size == 0x30200 && pcm.blocks == 0);
    XSFLIB_CHECK(rockstar::Resized(PcmRecord(1000), 1000).sector_size == 1024);

    // IMA-ADPCM that isn't whole blocks, or is shorter than a chunk.
    XSFLIB_CHECK(
        !ErrorOf<std::invalid_argument>([&] { rockstar::Resized(adpcm, rockstar::kAdpcmChunkBytes + 1); }).empty());
    XSFLIB_CHECK(
        !ErrorOf<std::invalid_argument>([&] { rockstar::Resized(adpcm, 11 * rockstar::kAdpcmBlockBytes); }).empty());
}

void TestEncodeStream()
{
    // IMA-ADPCM: whole chunks of blocks. The pass plays the high byte of each decoded sample of one encoding of the
    // samples, and silence after them. The saw never comes near the top of the range, where the encoder refuses the
    // nibbles whose sum passes 0x7FFF: an encoding with IMA's step and every nibble chooses the same nibbles.
    const std::vector<int16_t> samples = Saw(3 * rockstar::kAdpcmChunkSamples + 100);
    const std::vector<uint8_t> adpcm = rockstar::EncodeStream(true, samples);
    XSFLIB_CHECK(adpcm.size() == 4 * rockstar::kAdpcmChunkBytes);
    const rockstar::StreamRecord record = rockstar::Resized(AdpcmRecord(24), static_cast<uint32_t>(adpcm.size()));
    XSFLIB_CHECK(rockstar::PassOf(record).samples == 4 * rockstar::kAdpcmChunkSamples);

    std::vector<int16_t> padded = samples;
    padded.resize(4 * rockstar::kAdpcmChunkSamples, 0);
    const ntdlib::wave::ImaAdpcmChannel encoding = ntdlib::wave::EncodeImaAdpcm(padded, 0);
    std::vector<int8_t> expected;
    std::vector<ntdlib::wave::ImaAdpcmState> states;
    ntdlib::wave::ImaAdpcmState state = encoding.start;
    for (const uint8_t byte : encoding.data)
    {
        for (const uint8_t nibble : {static_cast<uint8_t>(byte & 0x0F), static_cast<uint8_t>(byte >> 4)})
        {
            state = ntdlib::wave::ImaAdpcmNext(state, nibble);
            expected.push_back(static_cast<int8_t>(state.sample >> 8));
            states.push_back(state);
        }
    }

    const uint32_t pass = rockstar::PassOf(record).samples;
    XSFLIB_CHECK(rockstar::PlayedSamples(record, adpcm, pass) == expected);
    XSFLIB_CHECK(rockstar::PlayedSamples(record, adpcm, pass,
                                         xsflib::KnownBugs(xsflib::KnownBugSetting::kFix, false)) == expected);

    // Each block's header: the decoder's state after the block's first sample. The low nibble of the block's first
    // byte, which the decoder doesn't read, is 0.
    for (std::size_t at = 0, first = 0; at < adpcm.size();
         at += rockstar::kAdpcmBlockBytes, first += rockstar::kAdpcmBlockSamples)
    {
        XSFLIB_CHECK(xsflib::LoadLe16(&adpcm[at]) == static_cast<uint16_t>(states[first].sample));
        XSFLIB_CHECK(adpcm[at + 2] == states[first].index && adpcm[at + 3] == 0);
        XSFLIB_CHECK((adpcm[at + rockstar::kAdpcmHeaderBytes] & 0x0F) == 0);
    }

    // 8-bit PCM: each sample to its nearest byte, padded to whole chunks.
    const std::vector<uint8_t> pcm = rockstar::EncodeStream(false, std::vector<int16_t>{0x1280, -0x0100, 0x7FFF});
    XSFLIB_CHECK(pcm.size() == rockstar::kPcmChunkSamples);
    XSFLIB_CHECK(pcm[0] == 0x13 && pcm[1] == 0xFF && pcm[2] == 0x7F && pcm[3] == 0);

    // Fewer samples: IMA-ADPCM takes kLeastAdpcmChunks chunks, which don't fit the game's buffer, and the pass plays
    // every chunk. No samples: chunks of silence.
    const std::vector<uint8_t> short_adpcm = rockstar::EncodeStream(true, Saw(1000));
    XSFLIB_CHECK(short_adpcm.size() == rockstar::kLeastAdpcmChunks * rockstar::kAdpcmChunkBytes);
    const rockstar::StreamRecord short_record =
        rockstar::Resized(AdpcmRecord(12), static_cast<uint32_t>(short_adpcm.size()));
    XSFLIB_CHECK(rockstar::ChannelBytes(short_record) > 0x18000);
    XSFLIB_CHECK(rockstar::PassOf(short_record).samples == rockstar::kLeastAdpcmChunks * rockstar::kAdpcmChunkSamples);
    XSFLIB_CHECK(rockstar::EncodeStream(true, {}).size() == rockstar::kLeastAdpcmChunks * rockstar::kAdpcmChunkBytes);
    XSFLIB_CHECK(rockstar::EncodeStream(false, {}).size() == rockstar::kPcmChunkSamples);
}

// A full-scale sine with a period of 16 samples, `count` samples long.
std::vector<int16_t> FullScaleSine(std::size_t count)
{
    constexpr double kPi = 3.14159265358979323846;
    std::vector<int16_t> samples(count);
    for (std::size_t i = 0; i < count; i++)
    {
        samples[i] = static_cast<int16_t>(std::lround(32767.0 * std::sin(2.0 * kPi * static_cast<double>(i) / 16.0)));
    }

    return samples;
}

// Pink noise from 8 rows of white noise that change at rates an octave apart (Voss), loud enough that its peaks clip at
// full scale.
std::vector<int16_t> PinkNoise(std::size_t count)
{
    uint32_t seed = 1;
    const auto white = [&seed]
    {
        seed = seed * 1664525 + 1013904223;
        return static_cast<int32_t>(seed >> 16) - 0x8000;
    };
    std::array<int32_t, 8> rows = {};
    std::vector<int16_t> samples(count);
    for (std::size_t i = 0; i < count; i++)
    {
        for (std::size_t row = 0; row < rows.size(); row++)
        {
            if (i % (std::size_t{1} << row) == 0)
            {
                rows[row] = white();
            }
        }
        int32_t sum = 0;
        for (const int32_t value : rows)
        {
            sum += value;
        }
        samples[i] = static_cast<int16_t>(std::clamp(sum / 4, -0x8000, 0x7FFF));
    }

    return samples;
}

// The encoding of loud `samples` at the top of the range. It takes no nibble whose sum passes 0x7FFF: the known bug and
// its fix play the same samples, the high bytes of IMA's decoding of the blocks from their headers in the decoder's
// order of nibbles. The decoding follows the input to within 1/16 of full scale on average.
void CheckEncodingAtTheTop(std::span<const int16_t> samples)
{
    const std::vector<uint8_t> adpcm = rockstar::EncodeStream(true, samples);
    const rockstar::StreamRecord record = rockstar::Resized(AdpcmRecord(12), static_cast<uint32_t>(adpcm.size()));
    const uint32_t pass = rockstar::PassOf(record).samples;

    const std::vector<int8_t> played = rockstar::PlayedSamples(record, adpcm, pass);
    const std::vector<int8_t> fixed =
        rockstar::PlayedSamples(record, adpcm, pass, xsflib::KnownBugs(xsflib::KnownBugSetting::kFix, false));

    std::vector<int8_t> decoded;
    double error = 0.0;
    for (std::size_t at = 0; at < adpcm.size(); at += rockstar::kAdpcmBlockBytes)
    {
        ntdlib::wave::ImaAdpcmState state{.sample = static_cast<int16_t>(xsflib::LoadLe16(&adpcm[at])),
                                          .index = adpcm[at + 2]};
        for (uint32_t k = 0; k < rockstar::kAdpcmBlockSamples; k++)
        {
            if (k > 0)
            {
                const uint8_t byte = adpcm[at + rockstar::kAdpcmHeaderBytes + k / 2];
                state = ntdlib::wave::ImaAdpcmNext(state, static_cast<uint8_t>(k % 2 == 1 ? byte >> 4 : byte & 0x0F));
            }
            decoded.push_back(static_cast<int8_t>(state.sample >> 8));
            const std::size_t i = decoded.size() - 1;
            if (i < samples.size())
            {
                const double difference = samples[i] - state.sample;
                error += difference * difference;
            }
        }
    }
    XSFLIB_CHECK(played == decoded);
    XSFLIB_CHECK(fixed == decoded);
    XSFLIB_CHECK(std::sqrt(error / static_cast<double>(samples.size())) < 2048.0);
}

void TestEncodeStreamAtTheTop()
{
    CheckEncodingAtTheTop(FullScaleSine(rockstar::kAdpcmChunkSamples));
    CheckEncodingAtTheTop(PinkNoise(rockstar::kAdpcmChunkSamples));
}

void TestWriteStreams()
{
    // Two streams laid out as the game's files: the second starts where the first's sectors end, and zeros fill the
    // sectors after each stream's data.
    const std::vector<uint8_t> first = OneChunk();
    const std::vector<uint8_t> second(1000, 0x21);
    const std::vector<rockstar::StreamRecord> records = {rockstar::Resized(AdpcmRecord(12), rockstar::kAdpcmChunkBytes),
                                                         rockstar::Resized(PcmRecord(1000), 1000)};
    const std::vector<std::vector<uint8_t>> sectors = {first, second};

    const rockstar::StreamFiles files = rockstar::WriteStreams(records, sectors);

    XSFLIB_CHECK(files.records[0].offset == 0 && files.records[1].offset == 25088);
    XSFLIB_CHECK(files.streams.size() == 25088 + 1024);
    XSFLIB_CHECK(files.streams[rockstar::kAdpcmChunkBytes] == 0 && files.streams[25088] == 0x21 &&
                 files.streams.back() == 0);
    XSFLIB_CHECK(files.table == StreamTable(files.records));
    XSFLIB_CHECK(rockstar::ParseStreamTable(files.table) == files.records);
    XSFLIB_CHECK(std::ranges::equal(rockstar::SectorsOf(files.records[1], files.streams).first(1000), second));

    // The files read back and written again are the same, byte for byte.
    std::vector<std::vector<uint8_t>> again;
    for (const rockstar::StreamRecord& record : files.records)
    {
        const std::span<const uint8_t> bytes = rockstar::SectorsOf(record, files.streams);
        again.emplace_back(bytes.begin(), bytes.end());
    }
    const rockstar::StreamFiles rewritten = rockstar::WriteStreams(files.records, again);
    XSFLIB_CHECK(rewritten.streams == files.streams && rewritten.table == files.table);

    // A stream past its sectors, counts that differ, and sectors past the file.
    const std::vector<std::vector<uint8_t>> long_sectors = {first, std::vector<uint8_t>(1025)};
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>([&] { rockstar::WriteStreams(records, long_sectors); }).empty());
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>([&] { rockstar::WriteStreams(records, {}); }).empty());
    const std::span<const uint8_t> cut = std::span(files.streams).first(25088 + 1000);
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::SectorsOf(files.records[1], cut); }).empty());
}

// The image of StreamImage with two streams, and its container.
struct ContainerImage
{
    Bytes image;
    std::vector<rockstar::StreamRecord> records;
    Bytes streams;
};

ContainerImage TwoStreams()
{
    const std::vector<std::vector<uint8_t>> sectors = {OneChunk(), std::vector<uint8_t>(1000, 0x21)};
    const std::vector<rockstar::StreamRecord> records = {rockstar::Resized(AdpcmRecord(12), rockstar::kAdpcmChunkBytes),
                                                         rockstar::Resized(PcmRecord(1000), 1000)};
    const rockstar::StreamFiles files = rockstar::WriteStreams(records, sectors);

    return {StreamImage(files.streams, files.records), files.records, files.streams};
}

// The bytes of the file `name` of the container of `image`.
Bytes WadFileOf(const Bytes& image, std::string_view name)
{
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);
    const std::optional<std::span<const uint8_t>> bytes = rockstar::WadFileBytes(rom, name);
    if (!bytes)
    {
        return {};
    }

    return {bytes->begin(), bytes->end()};
}

void TestWithWadFilesInPlace()
{
    const ContainerImage container = TwoStreams();
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(container.image);

    // The same bytes: the same image.
    const Files same = {{"strippedwav.bin", container.streams}};
    XSFLIB_CHECK(rockstar::WithWadFiles(container.image, same).image == container.image);

    // A shorter table: the same places, its size, and zeros after it.
    const Bytes table = StreamTable({container.records[0]});
    const ntdlib::ntr::RomWrite shorter = rockstar::WithWadFiles(container.image, {{"strippedwavheader.bin", table}});
    XSFLIB_CHECK(WadFileOf(shorter.image, "strippedwavheader.bin") == table);
    XSFLIB_CHECK(WadFileOf(shorter.image, "strippedwav.bin") == container.streams);
    XSFLIB_CHECK(WadFileOf(shorter.image, "utility.bin") == Bytes(0x40, 0x5A));
    const ntdlib::ntr::Rom shorter_rom = ntdlib::ntr::Rom::Parse(shorter.image);
    const uint32_t wad = shorter_rom.Find("ROM.WAD")->id;
    XSFLIB_CHECK(shorter_rom.FileData(wad).size() == rom.FileData(rom.Find("ROM.WAD")->id).size());
    XSFLIB_CHECK(shorter_rom.FileData(wad)[26112 + 40] == 0);
    XSFLIB_CHECK(rockstar::ReadStreamTable(shorter_rom) == (std::vector<rockstar::StreamRecord>{container.records[0]}));
}

void TestWithWadFilesGrowth()
{
    const ContainerImage container = TwoStreams();

    // A longer stream file moves the table and utility.bin by whole sectors, and game.pak after ROM.WAD.
    Bytes streams = container.streams;
    streams.resize(streams.size() + 1500, 0x33);
    const ntdlib::ntr::RomWrite grown = rockstar::WithWadFiles(container.image, {{"strippedwav.bin", streams}});
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(grown.image);
    const rockstar::WadIndex index = rockstar::WadIndex::Parse(rom.FileData(rom.Find("ROM.TOC")->id));
    XSFLIB_CHECK(index.Find("strippedwav.bin") == (rockstar::WadFile{0, static_cast<uint32_t>(streams.size())}));
    XSFLIB_CHECK(index.Find("strippedwavheader.bin")->offset == 26112 + 1536);
    XSFLIB_CHECK(index.Find("utility.bin")->offset == 26624 + 1536);
    XSFLIB_CHECK(WadFileOf(grown.image, "strippedwav.bin") == streams);
    XSFLIB_CHECK(rockstar::ReadStreamTable(rom) == container.records);
    XSFLIB_CHECK(WadFileOf(grown.image, "utility.bin") == Bytes(0x40, 0x5A));
    const std::span<const uint8_t> pak = rom.FileData(rom.Find("game.pak")->id);
    XSFLIB_CHECK(std::ranges::equal(pak, Bytes(0x300, 0xA5)));

    // A file of the same size in a new place changes no other record.
    XSFLIB_CHECK(index.Records().size() == 3 && index.Sizes().size() == 3);
}

void TestWithWadFilesRefusals()
{
    const ContainerImage container = TwoStreams();
    XSFLIB_CHECK(
        !ErrorOf<std::invalid_argument>([&] { rockstar::WithWadFiles(container.image, {{"missing.bin", {}}}); })
             .empty());

    // A size entry that two records share, and bytes that two records share.
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(container.image);
    const std::vector<TocRecord> shared_size = {
        {kUtilityHash, 0x6800, 0}, {kStreamTableHash, 0x6600, 0}, {kStreamFileHash, 0, 1}};
    const std::vector<TocRecord> shared_bytes = {
        {kUtilityHash, 0x6600, 2}, {kStreamTableHash, 0x6600, 1}, {kStreamFileHash, 0, 0}};
    const uint32_t toc = rom.Find("ROM.TOC")->id;
    const std::vector<uint32_t> sizes = {80, static_cast<uint32_t>(container.streams.size()), 0x40};
    const Bytes size_image =
        ntdlib::ntr::WithFiles(container.image, {{toc, Toc(shared_size, sizes)}}, std::nullopt).image;
    const Bytes bytes_image =
        ntdlib::ntr::WithFiles(container.image, {{toc, Toc(shared_bytes, sizes)}}, std::nullopt).image;
    const Files table = {{"strippedwavheader.bin", StreamTable({container.records[0]})}};
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>([&] { rockstar::WithWadFiles(size_image, table); }).empty());
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>([&] { rockstar::WithWadFiles(bytes_image, table); }).empty());

    // A size entry that two records share stays when the size stays.
    const Files same_size = {{"strippedwavheader.bin", Bytes(80, 1)}};
    XSFLIB_CHECK(WadFileOf(rockstar::WithWadFiles(size_image, same_size).image, "strippedwavheader.bin") ==
                 Bytes(80, 1));
}

} // namespace

int main()
{
    TestIndexBytes();
    TestResized();
    TestEncodeStream();
    TestEncodeStreamAtTheTop();
    TestWriteStreams();
    TestWithWadFilesInPlace();
    TestWithWadFilesGrowth();
    TestWithWadFilesRefusals();

    return xsflib::testing::Summary("the writers of the ROM.TOC and ROM.WAD container and its streams");
}
