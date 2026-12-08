// SPDX-License-Identifier: MIT

// Tests of the music of iNiS's rhythm games for the DS (ntdlib/inis/song.h and game.h), on charts, lists, sound
// archives, cartridge images and code that the tests build. The charts take the layout of Elite Beat Agents' charts.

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
#include "xsflib/known_bugs.h"
#include "xsflib/testing/check.h"

#include "ntdlib/inis/game.h"
#include "ntdlib/inis/known_bugs.h"
#include "ntdlib/inis/song.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/sdat/files.h"
#include "ntdlib/sdat/formats.h"
#include "ntdlib/testing/game_words.h"
#include "ntdlib/testing/inis_files.h"
#include "ntdlib/testing/lz_literals.h"
#include "ntdlib/testing/nds_files.h"
#include "ntdlib/testing/sdat_files.h"

using xsflib::testing::ErrorOf;

namespace
{

namespace inis = ntdlib::inis;
namespace sdat = ntdlib::sdat;
namespace sdat_files = ntdlib::testing::sdat_files;
namespace nds_files = ntdlib::testing::nds_files;
using ntdlib::testing::inis_files::BgmList;
using ntdlib::testing::inis_files::ChainChart;
using ntdlib::testing::inis_files::Chart;
using ntdlib::testing::inis_files::CodeOf;
using ntdlib::testing::inis_files::kOuendan2FixedTimerWords;
using ntdlib::testing::inis_files::kOuendan2TimerWords;
using ntdlib::testing::inis_files::OzlChart;
using ntdlib::testing::inis_files::Record;
using Bytes = std::vector<uint8_t>;

constexpr uint32_t kVersion = 12;
constexpr std::size_t kSections = 0xAF;

const inis::Game& EliteBeatAgents()
{
    return inis::Games()[0];
}

std::vector<int16_t> Ramp(std::size_t count, int16_t first, int16_t step)
{
    std::vector<int16_t> samples;
    for (std::size_t i = 0; i < count; i++)
    {
        samples.push_back(static_cast<int16_t>(first + static_cast<int16_t>(i) * step));
    }

    return samples;
}

void TestReadChart()
{
    const inis::Game& game = EliteBeatAgents();
    const std::vector<Record> records = {{0, 5}, {60, -1}, {90, 7}, {120, -1}, {150, -1}, {180, 5}};
    const Bytes plain = Chart(kVersion, kSections, records);

    // The image's chart is LZ77. The records keep -1, which the chain leaves out wherever it is.
    for (const Bytes& file : {ntdlib::testing::Lz77Literals(plain), plain})
    {
        const inis::Chart chart = inis::ReadChart(game, file);
        XSFLIB_CHECK(chart.version == kVersion && chart.records.size() == records.size());
        XSFLIB_CHECK(chart.records.size() == 6 && chart.records[1] == (inis::ChartRecord{60, -1}) &&
                     chart.records[5] == (inis::ChartRecord{180, 5}));
        XSFLIB_CHECK((inis::ChainOf(chart) == std::vector<uint32_t>{5, 7, 5}));
    }
    XSFLIB_CHECK(inis::ChainOf(inis::ReadChart(game, Chart(kVersion, kSections, {}))).empty());

    // The records end where the chart does, and the notes may be absent.
    const Bytes tight = Chart(kVersion, kSections, records, 1, 0);
    XSFLIB_CHECK(inis::ReadChart(game, tight).records.size() == 6);
    const Bytes cut(tight.begin(), tight.end() - 1);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::ReadChart(game, cut); }) ==
                 "the chart's 6 records run past its end");

    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::ReadChart(game, Chart(13, kSections, records)); }) ==
                 "chart version 13, not 12");
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::ReadChart(game, Chart(kVersion, kSections, records, 2)); }) ==
                 "the chart has 2 sections, not 1");
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::ReadChart(game, Chart(kVersion, kSections, records, 0)); }) ==
                 "the chart has 0 sections, not 1");

    // Another game's offset of the sections' count.
    inis::Game later = game;
    later.chart_sections = kSections + 8;
    XSFLIB_CHECK(inis::ReadChart(later, Chart(kVersion, kSections + 8, records)).records.size() == 6);

    // A 1OZL chart: the header, then an LZO1X stream.
    const Bytes ozl = OzlChart(plain);
    XSFLIB_CHECK(inis::IsOzl(ozl) && !inis::IsOzl(plain) && !inis::IsOzl(Bytes{'1', 'O', 'Z'}));
    XSFLIB_CHECK(inis::ReadChart(game, ozl).records.size() == 6);
    const Bytes ozl_cut(ozl.begin(), ozl.end() - 1);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::ReadChart(game, ozl_cut); }) ==
                 "the 1OZL stream runs past the data");
    const Bytes ozl_header(ozl.begin(), ozl.begin() + 8);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::ReadChart(game, ozl_header); }) ==
                 "the 1OZL header runs past the data");
    Bytes ozl_large = ozl;
    xsflib::StoreLe32(ozl_large.data() + 4, (1u << 20) + 1);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::ReadChart(game, ozl_large); }) ==
                 "the 1OZL data's size 1048577 is over 1048576 bytes");

    const Bytes compressed = ntdlib::testing::Lz77Literals(plain);
    const Bytes damaged(compressed.begin(), compressed.begin() + 40);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::ReadChart(game, damaged); })
                     .starts_with("the chart doesn't decompress: "));
}

void TestReadBgmList()
{
    const inis::BgmList list = inis::ReadBgmList(BgmList(1500, 9000, {4, 2, 4}));
    XSFLIB_CHECK(list.start_ms == 1500 && list.length_ms == 9000);
    XSFLIB_CHECK((list.streams == std::vector<uint32_t>{4, 2, 4}));
    XSFLIB_CHECK(inis::ReadBgmList(BgmList(0, inis::kUntilStopped, {})).length_ms == inis::kUntilStopped);

    const Bytes file = BgmList(0, 100, {1, 2});
    const Bytes cut(file.begin(), file.end() - 1);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::ReadBgmList(cut); }) ==
                 "the list's 2 streams run past its end");
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { inis::ReadBgmList(Bytes(11, 0)); }).empty());
}

void TestWriteBgmList()
{
    // The bytes of a list, against the tests' writer of the layout and against literal bytes.
    const inis::BgmList list{.start_ms = 288, .length_ms = 10000, .streams = {107, 3}};
    XSFLIB_CHECK(inis::WriteBgmList(list) == BgmList(288, 10000, {107, 3}));
    XSFLIB_CHECK((inis::WriteBgmList({.start_ms = 0, .length_ms = inis::kUntilStopped, .streams = {1}}) ==
                  Bytes{0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 1, 0, 0, 0, 1, 0, 0, 0}));

    const inis::BgmList read = inis::ReadBgmList(inis::WriteBgmList(list));
    XSFLIB_CHECK(read.start_ms == list.start_ms && read.length_ms == list.length_ms && read.streams == list.streams);
    XSFLIB_CHECK(inis::WriteBgmList({}).size() == 12);
}

void TestStreams()
{
    // The samples come from the blocks of the header, not from its count of samples.
    sdat_files::Stream odd;
    odd.samples = 99;
    odd.blocks = 3;
    odd.block_bytes = 20;
    odd.block_samples = 10;
    odd.last_block_bytes = 8;
    odd.last_block_samples = 4;
    odd.data = Bytes(48, 0);

    const std::vector<std::vector<int16_t>> ramp = {Ramp(5000, -5000, 2)};

    sdat_files::Archive spec;
    spec.files = {sdat_files::StreamFile(odd),
                  sdat::EncodeStream(ramp, 32728, sdat::WaveEncoding::kImaAdpcm, std::nullopt)};
    spec.items[7] = {sdat_files::StreamItem(0), sdat_files::StreamItem(1)};
    const Bytes bytes = sdat_files::SoundArchive(spec);
    const sdat::Archive archive = sdat::Archive::Parse(bytes);

    XSFLIB_CHECK(inis::StreamSamples(archive, 0) == 24 && inis::StreamSamples(archive, 1) == 5000);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::StreamSamples(archive, 2); }) ==
                 "the sound archive has no stream 2");
}

// The streams of the image's sound archive: a silent one, three that sound, one that loops from its sample 256 (a
// block's start in PCM16, where EncodeStream keeps it), and one at another rate.
const std::vector<std::vector<std::vector<int16_t>>> kStreams = {
    {std::vector<int16_t>(40, 0)},
    {Ramp(50, 100, 3)},
    {Ramp(60, -100, 2)},
    {Ramp(70, 7, 1)},
    {Ramp(600, 0, 5)},
    {Ramp(90, 1, 1)},
};

sdat_files::Archive SoundArchiveSpec()
{
    sdat_files::Archive spec;
    for (std::size_t i = 0; i < kStreams.size(); i++)
    {
        const std::optional<uint32_t> loop = i == 4 ? std::optional<uint32_t>(256) : std::nullopt;
        spec.files.push_back(sdat::EncodeStream(kStreams[i], i == 5 ? 22767 : 16364, sdat::WaveEncoding::kPcm16, loop));
        spec.items[7].push_back(sdat_files::StreamItem(static_cast<uint32_t>(i)));
    }

    return spec;
}

Bytes SoundArchive()
{
    return sdat_files::SoundArchive(SoundArchiveSpec());
}

uint64_t SamplesOf(const std::vector<uint32_t>& chain)
{
    uint64_t samples = 0;
    for (const uint32_t stream : chain)
    {
        samples += kStreams[stream][0].size();
    }

    return samples;
}

std::vector<std::pair<std::string, Bytes>> Files()
{
    return {
        {"data/sound_data.sdat", SoundArchive()},
        {"data/seq/SS01_e.seq_", ChainChart({0, 1, 2})},
        {"data/seq/SS01_n.seq_", ChainChart({1, 2})},
        {"data/seq/SS01_h.seq_", ChainChart({0, 0, 1, 2})},
        {"data/seq/SS01_x.seq_", ChainChart({0, 1, 3})},
        {"data/seq/SS02_e.seq_", ChainChart({5})},
        {"data/seq/SS02_t.seq_", ChainChart({5})},
        {"data/seq/SSB01_e.seq_", ChainChart({2, 1})},
        {"data/seq/SM01_e.seq_", ChainChart({5, 1})},
        {"data/seq/SM02_e.seq_", ChainChart({0, 5})},
        {"data/seq/SS01_ecoop.seq_", ChainChart({1, 2, 0})},
        {"data/seq/TUT_e.seq_", ChainChart({3})},
        {"data/seq/demo00.seq_", ChainChart({1})},
        {"data/bgm/credits", BgmList(0, 60000, {5, 1})},
        {"data/bgm/menu_a", BgmList(500, 3000, {2, 4})},
        {"data/bgm/menu_b", BgmList(0, inis::kUntilStopped, {4, 2})},
        {"data/bgm/SS01", BgmList(2000, 10000, {1})},
        {"data/bgm/title", BgmList(0, inis::kUntilStopped, {1, 4})},
    };
}

// A list that plays until it's stopped loops on its last stream's loop, at that stream's place in the chain.
void TestListLoopStart()
{
    const Bytes bytes = SoundArchive();
    const sdat::Archive archive = sdat::Archive::Parse(bytes);

    const auto loop_of = [&](uint32_t length_ms, std::vector<uint32_t> streams)
    {
        return inis::ListLoopStart(archive, {.length_ms = length_ms, .streams = std::move(streams)});
    };

    XSFLIB_CHECK(loop_of(inis::kUntilStopped, {4}) == 256);
    XSFLIB_CHECK(loop_of(inis::kUntilStopped, {1, 2, 4}) == SamplesOf({1, 2}) + 256);
    XSFLIB_CHECK(!loop_of(60000, {4}));
    XSFLIB_CHECK(!loop_of(inis::kUntilStopped, {4, 2}));
    XSFLIB_CHECK(!loop_of(inis::kUntilStopped, {}));
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { loop_of(inis::kUntilStopped, {9}); }) ==
                 "the sound archive has no stream 9");
}

Bytes Image(const std::vector<std::pair<std::string, Bytes>>& files, const char* game_code = "AOSE")
{
    nds_files::Image spec;
    spec.game_code = game_code;
    spec.arm9 = CodeOf(EliteBeatAgents()).bytes;
    spec.files = files;

    return nds_files::BuildImage(spec).first;
}

void TestSongs()
{
    const inis::Game& game = EliteBeatAgents();
    const Bytes image = Image(Files());
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);
    const std::vector<inis::Song> songs = inis::SongsOf(rom, game);

    // The title and the menus, the stages of SS each followed by its variants, the stages of SSB, the variants of no
    // stage, the other lists and the previews.
    std::vector<std::string> labels;
    for (const inis::Song& song : songs)
    {
        labels.push_back(song.label);
    }
    XSFLIB_CHECK((labels == std::vector<std::string>{"title", "menu_a", "menu_b", "SS01", "SS01_x", "SM01_e", "SS02",
                                                     "SSB01", "TUT_e", "demo00", "credits", "SS01"}));
    if (songs.size() != 12)
    {
        return;
    }

    // A stage's song is its first difficulty's chart. The charts that differ from it only in silent streams before the
    // first sound or after the last play the same chain.
    const inis::Song& stage = songs[3];
    XSFLIB_CHECK(stage.kind == inis::SongKind::kStage && stage.file == "data/seq/SS01_e.seq_" && stage.series == "SS" &&
                 stage.stage.empty());
    XSFLIB_CHECK((stage.chain == std::vector<uint32_t>{0, 1, 2}) &&
                 (stage.silent == std::vector<bool>{true, false, false}));
    XSFLIB_CHECK((stage.same == std::vector<std::string>{"data/seq/SS01_n.seq_", "data/seq/SS01_h.seq_",
                                                         "data/seq/SS01_ecoop.seq_"}));
    XSFLIB_CHECK(stage.sample_rate == 16364 && stage.samples == SamplesOf({0, 1, 2}) && !stage.loop_start);

    // A difficulty and a stage for two players with streams of their own follow the stage of their number.
    XSFLIB_CHECK(songs[4].kind == inis::SongKind::kVariant && songs[4].file == "data/seq/SS01_x.seq_" &&
                 songs[4].stage == "SS01" && songs[4].series == "SS" && songs[4].same.empty());
    XSFLIB_CHECK(songs[5].kind == inis::SongKind::kVariant && songs[5].stage == "SS01" && songs[5].series == "SM" &&
                 (songs[5].chain == std::vector<uint32_t>{5, 1}) && songs[5].sample_rate == 22767);
    // A chart of a letter that isn't one of the game's difficulties follows the stage's charts of the difficulties.
    XSFLIB_CHECK(songs[6].kind == inis::SongKind::kStage &&
                 (songs[6].same == std::vector<std::string>{"data/seq/SM02_e.seq_", "data/seq/SS02_t.seq_"}));
    XSFLIB_CHECK(songs[7].kind == inis::SongKind::kStage && songs[7].series == "SSB");
    XSFLIB_CHECK(songs[8].kind == inis::SongKind::kVariant && songs[8].series == "TUT" && songs[8].stage.empty());
    XSFLIB_CHECK(songs[9].kind == inis::SongKind::kVariant && songs[9].series == "demo" && songs[9].stage.empty() &&
                 (songs[9].chain == std::vector<uint32_t>{1}));

    // The lists. The title plays until it's stopped and ends on a stream that loops: the loop starts in the chain at
    // the last stream's loop. A list of a length doesn't loop, nor a list whose last stream doesn't.
    const inis::Song& title = songs[0];
    XSFLIB_CHECK(title.kind == inis::SongKind::kList && title.file == "data/bgm/title" && title.series.empty());
    XSFLIB_CHECK((title.chain == std::vector<uint32_t>{1, 4}) && title.samples == SamplesOf({1, 4}));
    XSFLIB_CHECK(title.loop_start == SamplesOf({1}) + 256);
    XSFLIB_CHECK(songs[1].kind == inis::SongKind::kList && !songs[1].loop_start);
    XSFLIB_CHECK(songs[2].kind == inis::SongKind::kList && !songs[2].loop_start);
    XSFLIB_CHECK(songs[10].kind == inis::SongKind::kList && songs[10].sample_rate == 22767);
    XSFLIB_CHECK(songs[11].kind == inis::SongKind::kPreview && songs[11].file == "data/bgm/SS01" &&
                 !songs[11].loop_start);

    // The table's game in the image.
    XSFLIB_CHECK(inis::SongsOf(rom).size() == songs.size());
    const Bytes other = Image(Files(), "ATST");
    XSFLIB_CHECK(inis::SongsOf(ntdlib::ntr::Rom::Parse(other)).empty());
}

// A list named "outro_" and a stage follows the stage's variants. One whose stage isn't in the image stays with the
// other lists.
void TestOutroLists()
{
    std::vector<std::pair<std::string, Bytes>> files = Files();
    files.emplace_back("data/bgm/outro_SS01", BgmList(0, 60000, {2}));
    files.emplace_back("data/bgm/outro_SS09", BgmList(0, 60000, {4}));
    const Bytes image = Image(files);
    std::vector<std::string> labels;
    for (const inis::Song& song : inis::SongsOf(ntdlib::ntr::Rom::Parse(image), EliteBeatAgents()))
    {
        labels.push_back(song.label);
    }
    const std::vector<std::string> expected = {"title",  "menu_a",     "menu_b",     "SS01",  "SS01_x",
                                               "SM01_e", "outro_SS01", "SS02",       "SSB01", "TUT_e",
                                               "demo00", "credits",    "outro_SS09", "SS01"};
    XSFLIB_CHECK(labels == expected);
}

// The list of each song: a list's file, unchanged, and a chart's chain until it ends.
void TestListOf()
{
    const inis::Game& game = EliteBeatAgents();
    const Bytes image = Image(Files());
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);
    const std::vector<inis::Song> songs = inis::SongsOf(rom, game);
    if (songs.size() != 12)
    {
        XSFLIB_CHECK(songs.size() == 12);
        return;
    }

    const inis::BgmList menu = inis::ListOf(rom, game, songs[1]);
    XSFLIB_CHECK(inis::WriteBgmList(menu) == BgmList(500, 3000, {2, 4}));
    const inis::BgmList stage = inis::ListOf(rom, game, songs[3]);
    XSFLIB_CHECK(stage.start_ms == 0 && stage.length_ms == inis::kUntilStopped &&
                 (stage.streams == std::vector<uint32_t>{0, 1, 2}));
    const inis::BgmList variant = inis::ListOf(rom, game, songs[5]);
    XSFLIB_CHECK((variant.streams == std::vector<uint32_t>{5, 1}) && variant.length_ms == inis::kUntilStopped);

    // A chain that fills the game's list leaves no room for its -1.
    inis::Game short_list = game;
    short_list.list_entries = 3;
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::ListOf(rom, short_list, songs[3]); }) ==
                 "a chain of 3 streams leaves no room for the -1 that ends the game's list of 3 entries");
    short_list.list_entries = 4;
    XSFLIB_CHECK(inis::ListOf(rom, short_list, songs[3]).streams.size() == 3);

    inis::Song missing = songs[0];
    missing.file = "data/bgm/none";
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::ListOf(rom, game, missing); }) ==
                 "the image has no data/bgm/none");
}

// A stage whose first chart plays the same chain as an earlier stage joins that stage's song. Its other charts and the
// charts for two players of its number follow that stage.
void TestStageOfTheSameChain()
{
    const Bytes image = Image({
        {"data/sound_data.sdat", SoundArchive()},
        {"data/seq/SS01_e.seq_", ChainChart({1, 2})},
        {"data/seq/SS02_e.seq_", ChainChart({0, 1, 2})},
        {"data/seq/SS02_x.seq_", ChainChart({3})},
        {"data/seq/SM02_e.seq_", ChainChart({5})},
    });
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);

    const std::vector<inis::Song> songs = inis::SongsOf(rom, EliteBeatAgents());

    XSFLIB_REQUIRE(songs.size() == 3);
    XSFLIB_CHECK(songs[0].label == "SS01" && (songs[0].same == std::vector<std::string>{"data/seq/SS02_e.seq_"}));
    XSFLIB_CHECK(songs[1].label == "SS02_x" && songs[1].kind == inis::SongKind::kVariant && songs[1].stage == "SS01");
    XSFLIB_CHECK(songs[2].label == "SM02_e" && songs[2].kind == inis::SongKind::kVariant && songs[2].stage == "SS01");
}

// The sound archive of SoundArchiveSpec with a stream 6 that is silent, whose record's volume is 100 where the others'
// is 127.
Bytes ArchiveWithQuieterStream()
{
    const std::vector<std::vector<int16_t>> silence = {std::vector<int16_t>(40, 0)};
    sdat_files::Archive archive = SoundArchiveSpec();
    archive.files.push_back(sdat::EncodeStream(silence, 16364, sdat::WaveEncoding::kPcm16, std::nullopt));
    sdat_files::Item quieter = sdat_files::StreamItem(6);
    quieter.record[4] = 100;
    archive.items[7].push_back(quieter);

    return sdat_files::SoundArchive(archive);
}

// Charts play the same song when they share the volume of the first entry and the entries from the first that sounds to
// the last. A silent entry between two that sound is a gap, and makes a variant.
void TestSongKeys()
{
    const Bytes image = Image({
        {"data/sound_data.sdat", ArchiveWithQuieterStream()},
        {"data/seq/SS01_e.seq_", ChainChart({1, 0, 2})},
        {"data/seq/SS01_n.seq_", ChainChart({1, 0, 0, 0, 2})},
        {"data/seq/SS02_e.seq_", ChainChart({3, 4})},
        {"data/seq/SS02_n.seq_", ChainChart({3, 0, 4})},
        {"data/seq/SS03_e.seq_", ChainChart({0, 0, 5, 3})},
        {"data/seq/SS03_n.seq_", ChainChart({0, 5, 3, 0})},
        {"data/seq/SS04_e.seq_", ChainChart({0, 2, 5})},
        {"data/seq/SS04_n.seq_", ChainChart({6, 2, 5})},
    });
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);

    const std::vector<inis::Song> songs = inis::SongsOf(rom, EliteBeatAgents());

    std::vector<std::string> labels;
    for (const inis::Song& song : songs)
    {
        labels.push_back(song.label);
    }
    XSFLIB_CHECK((labels == std::vector<std::string>{"SS01", "SS01_n", "SS02", "SS02_n", "SS03", "SS04", "SS04_n"}));
    XSFLIB_REQUIRE(songs.size() == 7);
    XSFLIB_CHECK(songs[1].kind == inis::SongKind::kVariant && songs[1].stage == "SS01");
    XSFLIB_CHECK(songs[3].kind == inis::SongKind::kVariant && songs[3].stage == "SS02");
    XSFLIB_CHECK((songs[4].same == std::vector<std::string>{"data/seq/SS03_n.seq_"}));
    XSFLIB_CHECK(songs[6].kind == inis::SongKind::kVariant && songs[6].stage == "SS04");

    // In a game whose chain step sets each entry's volume, the first entry's volume doesn't count: SS04_n joins SS04.
    inis::Game each_entry = EliteBeatAgents();
    each_entry.entry_volume = true;
    const std::vector<inis::Song> entry_songs = inis::SongsOf(rom, each_entry);
    XSFLIB_REQUIRE(entry_songs.size() == 6);
    XSFLIB_CHECK(entry_songs[5].label == "SS04" &&
                 (entry_songs[5].same == std::vector<std::string>{"data/seq/SS04_n.seq_"}));
}

// The volume of each entry: the first entry's record volume for the whole chain, or each entry's record volume in a
// game whose chain step sets it.
void TestSongVolumes()
{
    const Bytes image = Image({
        {"data/sound_data.sdat", ArchiveWithQuieterStream()},
        {"data/seq/SS01_e.seq_", ChainChart({6, 2, 6, 5})},
    });
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);
    inis::Game each_entry = EliteBeatAgents();
    each_entry.entry_volume = true;

    const std::vector<inis::Song> first = inis::SongsOf(rom, EliteBeatAgents());
    const std::vector<inis::Song> each = inis::SongsOf(rom, each_entry);

    XSFLIB_REQUIRE(first.size() == 1 && each.size() == 1);
    XSFLIB_CHECK((first[0].volumes == std::vector<uint8_t>{100, 100, 100, 100}));
    XSFLIB_CHECK((each[0].volumes == std::vector<uint8_t>{100, 127, 100, 127}));
}

// A game's chart of sequences plays no song, and isn't read: here, a chart of another version.
void TestSequenceChart()
{
    inis::Game game = EliteBeatAgents();
    game.sequence_chart = "SS09_t";
    std::vector<std::pair<std::string, Bytes>> files = Files();
    files.emplace_back("data/seq/SS09_t.seq_", ntdlib::testing::Lz77Literals(Chart(13, kSections, {{0, 1}})));
    const Bytes image = Image(files);
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);
    const std::vector<inis::Song> songs = inis::SongsOf(rom, game);
    XSFLIB_CHECK(songs.size() == 12);
    for (const inis::Song& song : songs)
    {
        XSFLIB_CHECK(song.label != "SS09_t" && std::ranges::find(song.same, "data/seq/SS09_t.seq_") == song.same.end());
    }

    // Without the row's name, the chart is read.
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::SongsOf(rom, EliteBeatAgents()); }) ==
                 "chart version 13, not 12");

    // The row's name, in the folder of the charts, with a chart's extension.
    XSFLIB_CHECK(inis::IsSequenceChart(game, "data/seq/SS09_t.seq_"));
    XSFLIB_CHECK(!inis::IsSequenceChart(game, "data/seq/SS09_t"));
    XSFLIB_CHECK(!inis::IsSequenceChart(game, "data/bgm/SS09_t.seq_"));
    XSFLIB_CHECK(!inis::IsSequenceChart(game, "data/seq/SS09_e.seq_"));
    XSFLIB_CHECK(!inis::IsSequenceChart(EliteBeatAgents(), "data/seq/SS09_t.seq_"));
}

void TestSongRefusals()
{
    const inis::Game& game = EliteBeatAgents();

    // A chain that fills the game's list leaves no room for the -1 that ends it. One entry more leaves room.
    inis::Game short_list = game;
    short_list.list_entries = 4;
    const Bytes image = Image(Files());
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::SongsOf(rom, short_list); }) ==
                 "a chain of 4 streams leaves no room for the -1 that ends the game's list of 4 entries");
    short_list.list_entries = 5;
    XSFLIB_CHECK(inis::SongsOf(rom, short_list).size() == 12);

    std::vector<std::pair<std::string, Bytes>> files = Files();
    files.erase(files.begin());
    const Bytes without = Image(files);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::SongsOf(ntdlib::ntr::Rom::Parse(without), game); }) ==
                 "the image has no data/sound_data.sdat");

    files = Files();
    files.emplace_back("data/seq/SS03_e.seq_", ChainChart({6}));
    const Bytes missing = Image(files);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::SongsOf(ntdlib::ntr::Rom::Parse(missing), game); }) ==
                 "the sound archive has no stream 6");

    files = Files();
    files.emplace_back("data/seq/SS03_e.seq_", ntdlib::testing::Lz77Literals(Chart(13, kSections, {})));
    const Bytes version = Image(files);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { inis::SongsOf(ntdlib::ntr::Rom::Parse(version), game); }) ==
                 "chart version 13, not 12");
}

void TestGames()
{
    const std::span<const inis::Game> games = inis::Games();
    const auto ouendan_row = std::ranges::find(games, "AOSJ", &inis::Game::code);
    const auto second_row = std::ranges::find(games, "AO2J", &inis::Game::code);
    XSFLIB_CHECK(games.size() == 3);
    XSFLIB_CHECK(ntdlib::testing::FindsEachRow(games, inis::GameOf));
    XSFLIB_REQUIRE(ouendan_row != games.end() && second_row != games.end());

    // Osu! Tatakae! Ouendan's row: its charts' layout, the update as the hook, a wait in Thumb code at an address of 2
    // modulo 4, the tutorial's chart of sequences, and the sound's set-up with the tutorial's heap. A byte of the wait
    // or of the set-up that differs refuses the row.
    const inis::Game& ouendan = *ouendan_row;
    XSFLIB_CHECK(ouendan.code == "AOSJ" && ouendan.chart_version == 9 && ouendan.chart_sections == 0xA7 &&
                 ouendan.stages[0] == "s" && ouendan.pair_stages[0] == "m" && ouendan.difficulties == "enhx");
    XSFLIB_CHECK(ouendan.hook.address == ouendan.update.address && ouendan.frame_wait.address == 0x0200011F &&
                 ouendan.frame_wait.words == (std::array<uint32_t, 2>{0x22008420, 0x4770DF05}));
    XSFLIB_CHECK(ouendan.sequence_chart == "s00_t" && games[0].sequence_chart.empty());
    XSFLIB_CHECK(ouendan.sound_setup.address == 0x02024A18 && ouendan.sequence_heap_bytes == 1572864 &&
                 games[0].sound_setup.address == 0);
    const ntdlib::ntr::LoadedCode ouendan_code = CodeOf(ouendan);
    XSFLIB_CHECK(inis::GameOf("AOSJ", ouendan_code) == &ouendan && inis::GameOf("AOSE", ouendan_code) == nullptr);
    for (const uint32_t address : {0x0200011Eu, 0x02024A18u})
    {
        ntdlib::ntr::LoadedCode changed = ouendan_code;
        changed.bytes[address - ouendan_code.address] ^= 1;
        XSFLIB_CHECK(inis::GameOf("AOSJ", changed) == nullptr);
    }

    // Elite Beat Agents' row.
    const inis::Game& game = games[0];
    XSFLIB_CHECK(game.code == "AOSE" && game.start.address == 0x02028664 && game.seek_start.address == 0x0202898C &&
                 game.stop.address == 0x020287BC);
    XSFLIB_CHECK(game.list == 0x020CC340 && game.list_entries == 100 && game.sample_counts == 0x020CC1B0 &&
                 game.count_samples.address == 0x02046FCC);
    XSFLIB_CHECK(game.bgm_request.address == 0x0205EDF8 && game.bgm_loader.address == 0x0205ECC8 &&
                 game.hook.address == 0x02028934);
    XSFLIB_CHECK(game.allocate.address == 0x020290C0 && game.bgm_construct.address == 0x0205EC64 &&
                 game.bgm_object_bytes == 48 && game.bgm_path == 0x020B3DAB && game.bgm_file == "data/bgm/title" &&
                 !game.entry_volume);
    XSFLIB_CHECK(game.fill_midpoint.address == 0x020483E8 && game.buffer_step == 2);
    XSFLIB_CHECK(game.chart_version == kVersion && game.chart_sections == kSections && game.stages[0] == "SS" &&
                 game.pair_stages[1] == "SMB" && game.difficulties == "enhx");

    // Ouendan 2's row: no path of a list in the ARM9 binary, and a chain step that sets each entry's volume.
    const inis::Game& second = *second_row;
    XSFLIB_CHECK(second.code == "AO2J" && second.hook.address == 0x0202BB20 && second.list_entries == 200 &&
                 !second.bgm_path && second.bgm_file == "data/bgm/title" && second.entry_volume);
    XSFLIB_CHECK(second.chart_version == 13 && second.chart_sections == 0xB7 && second.stages[0] == "OS" &&
                 second.pair_stages[1] == "OMB" && second.difficulties == "enhx");

    // The request copies the path of a list into the bgm object, 24 bytes with its 0 (0x02021CC4 in Ouendan 2).
    constexpr std::size_t kBgmPathBytes = 24;
    for (const inis::Game& row : games)
    {
        XSFLIB_CHECK(row.bgm_file.size() + 1 <= kBgmPathBytes);
    }

    // Another game, a word that differs and code that ends before a routine give no row.
    const ntdlib::ntr::LoadedCode code = CodeOf(game);
    XSFLIB_CHECK(inis::GameOf("ATST", code) == nullptr);
    for (const uint32_t address :
         {game.start.address + 4, game.seek_start.address, game.stop.address + 4, game.count_samples.address,
          game.bgm_request.address + 4, game.bgm_frame.address, game.bgm_loader.address + 4, game.frame_wait.address,
          game.update.address + 4, game.manager_literal, game.list_literal, game.sample_counts_literal,
          game.bgm_object_literal, game.hook.address + 4, game.allocate.address, game.bgm_construct.address + 4,
          *game.bgm_path, *game.bgm_path + 14, game.fill_midpoint.address + 4})
    {
        ntdlib::ntr::LoadedCode changed = code;
        changed.bytes[address - code.address] ^= 1;
        XSFLIB_CHECK(inis::GameOf("AOSE", changed) == nullptr);
    }
    // A byte beside the path's string, in a word that contains a part of it, doesn't count.
    ntdlib::ntr::LoadedCode beside = code;
    beside.bytes[*game.bgm_path - 1 - code.address] ^= 1;
    XSFLIB_CHECK(inis::GameOf("AOSE", beside) == &game);

    ntdlib::ntr::LoadedCode cut = code;
    cut.bytes.resize(game.list_literal + 2 - code.address);
    XSFLIB_CHECK(inis::GameOf("AOSE", cut) == nullptr);
    XSFLIB_CHECK(inis::GameOf("AOSE", ntdlib::ntr::LoadedCode{}) == nullptr);

    // An image: its game code and its ARM9 binary.
    nds_files::Image spec;
    spec.game_code = "AOSE";
    spec.arm9 = code.bytes;
    const Bytes image = nds_files::BuildImage(spec).first;
    XSFLIB_CHECK(inis::GameOf(ntdlib::ntr::Rom::Parse(image)) == &game);
    spec.game_code = "ATST";
    const Bytes other = nds_files::BuildImage(spec).first;
    XSFLIB_CHECK(inis::GameOf(ntdlib::ntr::Rom::Parse(other)) == nullptr);
}

// Both forms of inis::kStreamTimerRemainder. Where the bug plays (by default, and under kPlay): the record's timer
// divided by the fill's step with the remainder dropped, times 32. The fix: the record's timer times 32, divided by the
// step. The values of Osu! Tatakae! Ouendan 2's streams at timers 34, 47 and 11, and the SDK's timer without a step.
void TestChannelTimer()
{
    const xsflib::KnownBugs played(xsflib::KnownBugSetting::kPlay, true);
    const xsflib::KnownBugs fixed(xsflib::KnownBugSetting::kFix, false);

    XSFLIB_CHECK(inis::ChannelTimer(2, 34) == 0x220 && inis::ChannelTimer(2, 34, fixed) == 0x220);
    XSFLIB_CHECK(inis::ChannelTimer(2, 47) == 0x2E0 && inis::ChannelTimer(2, 47, played) == 0x2E0);
    XSFLIB_CHECK(inis::ChannelTimer(2, 11) == 0xA0 && inis::ChannelTimer(2, 11, played) == 0xA0);
    XSFLIB_CHECK(inis::ChannelTimer(2, 47, fixed) == 0x2F0);
    XSFLIB_CHECK(inis::ChannelTimer(2, 11, fixed) == 0xB0);
    XSFLIB_CHECK(inis::ChannelTimer(1, 47) == 47 * 32 && inis::ChannelTimer(1, 47, fixed) == 47 * 32);
}

// The change of code that plays the fix of inis::kStreamTimerRemainder applies to Osu! Tatakae! Ouendan 2's code by its
// three original words, and to no other code: not to that code with one word changed, and not to Elite Beat Agents'.
void TestStreamTimerCode()
{
    const std::span<const inis::Game> games = inis::Games();
    const auto second = std::ranges::find(games, "AO2J", &inis::Game::code);
    XSFLIB_REQUIRE(second != games.end());
    std::vector<ntdlib::ntr::GameWord> words = inis::WordsOf(*second);
    words.insert(words.end(), kOuendan2TimerWords.begin(), kOuendan2TimerWords.end());
    const ntdlib::ntr::LoadedCode code = ntdlib::testing::CodeWithWords(words);
    ntdlib::ntr::LoadedCode changed = code;
    changed.bytes[0x020494E8 - changed.address] ^= 1;

    const std::vector<ntdlib::ntr::CodeFix> fixes = inis::CodeFixesOf(code);

    XSFLIB_REQUIRE(fixes.size() == 1);
    XSFLIB_CHECK(fixes[0].bug == &inis::kStreamTimerRemainder &&
                 std::ranges::equal(fixes[0].original, kOuendan2TimerWords));
    XSFLIB_CHECK(std::ranges::equal(fixes[0].fixed, kOuendan2FixedTimerWords));
    XSFLIB_CHECK(inis::CodeFixesOf(changed).empty());
    XSFLIB_CHECK(inis::CodeFixesOf(CodeOf(EliteBeatAgents())).empty());
}

} // namespace

int main()
{
    TestReadChart();
    TestReadBgmList();
    TestWriteBgmList();
    TestStreams();
    TestListLoopStart();
    TestSongs();
    TestOutroLists();
    TestListOf();
    TestStageOfTheSameChain();
    TestSongKeys();
    TestSongVolumes();
    TestSequenceChart();
    TestSongRefusals();
    TestGames();
    TestChannelTimer();
    TestStreamTimerCode();

    return xsflib::testing::Summary("iNiS's music");
}
