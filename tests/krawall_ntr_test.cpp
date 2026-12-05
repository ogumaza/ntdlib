// SPDX-License-Identifier: MIT

// Tests of the DS's division unit (ntr/divider.h) and of Krawall's files on the DS (krawall/ntr.h): the loader of the
// sample files, the order of the music files, the default layout, and the DS test files (testing/krawall_ntr_files.h)
// with the model that plays them. The divider's values follow GBATEK's description of DIVCNT. The loader's buffers,
// the order and the layout are worked out by hand from the rules that the header describes.
//
// The values of the model on the DS test files come from the game's code: M&M's Break 'Em (USA, versions 0 and 1) plays
// the same files in place of 1_Menu.mus and samples 30 and 31, on ntr::Machine. The game unpacked the test packer's
// stream and loaded the test samples to the same bytes as BuildNtrImage() places, and the model matched the game's
// mixer records of every tick and every call of the mixer's worker for 10 s.

#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/mapped_bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/music_file.h"
#include "ntdlib/krawall/ntr.h"
#include "ntdlib/krawall/unpack.h"
#include "ntdlib/ntr/divider.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/testing/krawall_ntr_files.h"
#include "ntdlib/testing/nds_files.h"

namespace
{

using ntdlib::krawall::kNtrDataBase;
using ntdlib::krawall::NtrGame;
using ntdlib::ntr::Divide;
using ntdlib::ntr::Rom;
using xsflib::testing::ErrorOf;

namespace nds_files = ntdlib::testing::nds_files;
namespace krawall_files = ntdlib::testing::krawall_files;

using Bytes = std::vector<uint8_t>;

void TestDivider()
{
    // Mode 0 reads the low words of both registers: 7 by -2.
    const auto low = Divide(0x100000007, 0x5FFFFFFFE, 0);
    XSFLIB_CHECK(low.result == -3 && low.remainder == 1);

    // Mode 1 reads 64 bits of the numerator and the low word of the denominator. Mode 2 reads 64 bits of both.
    const auto wide = Divide(0x300000000, 0x100000002, 1);
    XSFLIB_CHECK(wide.result == 0x180000000 && wide.remainder == 0);
    const auto full = Divide(0x300000005, 0x100000000, 2);
    XSFLIB_CHECK(full.result == 3 && full.remainder == 5);
    XSFLIB_CHECK(Divide(0x300000005, 0x100000002, 3).result == 0x180000002);

    // A denominator of 0 gives -1 for a numerator of 0 or more and 1 for a negative one, with the numerator as the
    // remainder. Mode 0 inverts the high word of the result.
    const auto zero = Divide(5, 0, 1);
    XSFLIB_CHECK(zero.result == -1 && zero.remainder == 5);
    XSFLIB_CHECK(Divide(-5, 0, 2).result == 1 && Divide(-5, 0, 2).remainder == -5);
    XSFLIB_CHECK(Divide(5, 0, 0).result == 0xFFFFFFFF && Divide(5, 0, 0).remainder == 5);
    XSFLIB_CHECK(uint64_t(Divide(-5, 0, 0).result) == 0xFFFFFFFF00000001 && Divide(-5, 0, 0).remainder == -5);

    // The most negative numerator by -1 gives itself. In mode 0 the 64-bit result fits.
    constexpr int64_t kMost = std::numeric_limits<int64_t>::min();
    XSFLIB_CHECK(Divide(kMost, -1, 2).result == kMost && Divide(kMost, -1, 2).remainder == 0);
    XSFLIB_CHECK(Divide(kMost, -1, 1).result == kMost);
    const auto narrow = Divide(std::numeric_limits<int32_t>::min(), -1, 0);
    XSFLIB_CHECK(narrow.result == 0x80000000 && narrow.remainder == 0);
}

// A sample file: the header of 18 bytes with `count` points, the byte that the loader leaves out, and `points`.
Bytes SampleFile(uint32_t count, uint8_t flags, uint32_t points)
{
    Bytes file(19, 0);
    for (size_t i = 0; i < 18; i++)
    {
        file[i] = uint8_t(0x40 + i);
    }

    xsflib::StoreLe32(&file[ntdlib::krawall::kSampleEnd], count);
    file[ntdlib::krawall::kSampleInterpolate] = flags;
    file[18] = 0xEE;
    for (uint32_t i = 0; i < points; i++)
    {
        file.push_back(uint8_t(i * 3 + 1));
    }

    return file;
}

void TestSampleLoader()
{
    // 5 points: the loader reads (5 + 70) & ~1 = 74 points from byte 19 to byte 18, and the buffer has a byte more.
    const Bytes file = SampleFile(5, 0x10, 80);
    const Bytes sample = ntdlib::krawall::LoadNtrSample(file);
    XSFLIB_REQUIRE(sample.size() == 18 + 74 + 1);
    XSFLIB_CHECK(Bytes(sample.begin(), sample.begin() + 18) == Bytes(file.begin(), file.begin() + 18));
    XSFLIB_CHECK(Bytes(sample.begin() + 18, sample.begin() + 18 + 74) == Bytes(file.begin() + 19, file.begin() + 93));
    XSFLIB_CHECK(sample.back() == 0);

    // An even count takes as many points as the next odd one: 6 + 70.
    XSFLIB_CHECK(ntdlib::krawall::LoadNtrSample(SampleFile(6, 0, 76)).size() == 18 + 76 + 1);

    // A file with fewer points than the loader reads, one shorter than its header, and one in ADPCM.
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([] { ntdlib::krawall::LoadNtrSample(SampleFile(6, 0, 75)); }) ==
                 "the sample file has fewer points than its loader reads");
    const Bytes header(18, 0);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { ntdlib::krawall::LoadNtrSample(header); }) ==
                 "the sample file is shorter than its header");
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([] { ntdlib::krawall::LoadNtrSample(SampleFile(5, 0x11, 80)); }) ==
                 "the sample file is in 4-bit ADPCM: the model reads only 8-bit points");
}

// An image whose ARM9 binary contains a table of three sample files' names, a.sfx, b.sfx and c.sfx, with their count.
// The file system has a.sfx with 5 points and c.sfx with 6, and music files in the sound folder and elsewhere.
nds_files::Image SoundImage()
{
    nds_files::Image spec;
    xsflib::StoreLe16(&spec.arm9[0x40], 3);
    const std::string names[3] = {"a.sfx", "b.sfx", "c.sfx"};
    for (uint32_t i = 0; i < 3; i++)
    {
        const uint32_t name = 0xC0 + 8 * i;
        xsflib::StoreLe32(&spec.arm9[0x80 + 4 * i], 0x02000000 + name);
        for (size_t c = 0; c <= names[i].size(); c++)
        {
            spec.arm9[name + c] = c < names[i].size() ? uint8_t(names[i][c]) : 0;
        }
    }

    spec.files = {
        {"Sound/a.sfx", SampleFile(5, 0, 80)},
        {"Sound/c.sfx", SampleFile(6, 0, 80)},
        {"Sound/10_TheRelic.mus", {0}},
        {"Sound/2a_EggIsland_HurryUp.mus", {0}},
        {"Sound/Credits.mus", {0}},
        {"Sound/1_Menu.mus", {0}},
        {"Sound/2_EggIsland.mus", {0}},
        {"Sound/Old/3_GreenHill.mus", {0}},
        {"Other/4_DeepBlue.mus", {0}},
    };

    return spec;
}

// The row of the test image: the table of names and the count in its ARM9 binary.
NtrGame SoundGame()
{
    NtrGame game;
    game.sample_names = 0x02000080;
    game.sample_count = 0x02000040;

    return game;
}

void TestMusicFiles()
{
    const auto [image, ids] = nds_files::BuildImage(SoundImage());
    const Rom rom = Rom::Parse(image);

    // The numbers that start the names, then the names, then the names without a number. Only the sound folder counts.
    // The play routine takes the name with its extension, in the folder's spelling.
    std::vector<std::string> names;
    std::vector<std::string> file_names;
    for (const ntdlib::krawall::NtrMusicFile& file : ntdlib::krawall::FindNtrMusicFiles(rom))
    {
        names.push_back(file.name);
        file_names.push_back(file.file_name);
    }

    const std::vector<std::string> kOrder = {"1_Menu", "2_EggIsland", "2a_EggIsland_HurryUp", "10_TheRelic", "Credits"};
    XSFLIB_CHECK(names == kOrder);
    XSFLIB_CHECK(file_names.front() == "1_Menu.mus" && file_names.back() == "Credits.mus");

    // The sample files that the table names, and nothing for a name without a file or a number past the count.
    XSFLIB_CHECK(ntdlib::krawall::NtrSampleFile(rom, SoundGame(), 0) == ids[0]);
    XSFLIB_CHECK(!ntdlib::krawall::NtrSampleFile(rom, SoundGame(), 1));
    XSFLIB_CHECK(ntdlib::krawall::NtrSampleFile(rom, SoundGame(), 2) == ids[1]);
    XSFLIB_CHECK(!ntdlib::krawall::NtrSampleFile(rom, SoundGame(), 3));
}

void TestDefaultLayout()
{
    const auto [image, ids] = nds_files::BuildImage(SoundImage());
    const Rom rom = Rom::Parse(image);

    const ntdlib::krawall::NtrLayout layout = ntdlib::krawall::DefaultNtrLayout(rom, SoundGame());

    // The table's 3 words, then a.sfx's buffer of 18 + 74 + 1 bytes and c.sfx's of 18 + 76 + 1, each on a multiple of
    // 4. b.sfx has no file and no place. The module's data follows.
    XSFLIB_CHECK(layout.sample_table == kNtrDataBase);
    const std::vector<uint32_t> kPlaces = {kNtrDataBase + 12, 0, kNtrDataBase + 12 + 96};
    XSFLIB_CHECK(layout.samples == kPlaces);
    XSFLIB_CHECK(layout.module_data == kNtrDataBase + 12 + 96 + 96);

    // An ARM9 binary that reaches the base leaves the samples no place.
    nds_files::Image big = SoundImage();
    big.arm9.resize(kNtrDataBase - 0x02000000 + 1, 0);
    const auto [big_image, big_ids] = nds_files::BuildImage(big);
    const Rom big_rom = Rom::Parse(big_image);
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { ntdlib::krawall::DefaultNtrLayout(big_rom, SoundGame()); }) ==
                 "the ARM9 binary overlaps the samples' place at 0x02100000");
}

// The DS test music file unpacks to the test module's data. ReadMusicFile() finds the module after the pattern, and
// PlaceModule() turns the pattern's offset into an address and gives the address of the instruments: after the header
// and the table of one pattern.
void TestTestMusicFile()
{
    const krawall_files::NtrTestFiles files = krawall_files::TestNtrFiles();
    const Bytes data = krawall_files::NtrTestModuleData();
    constexpr uint32_t kBase = 0x02100000;

    ntdlib::krawall::MusicFile music;
    const bool read = ntdlib::krawall::ReadMusicFile(xsflib::MappedBytes(files.music, 0), 0, music);

    XSFLIB_REQUIRE(read);
    XSFLIB_CHECK(music.samples == 2 && music.data == data);
    const uint32_t tail = ntdlib::krawall::kModifiedPatterns + 4 + 2 * ntdlib::krawall::kInstrumentSize + 2;
    XSFLIB_CHECK(music.module == data.size() - tail);
    ntdlib::krawall::PlaceModule(music, kBase);
    const xsflib::MappedBytes placed(music.data, kBase);
    XSFLIB_CHECK(placed.U32(kBase + music.module + ntdlib::krawall::kModifiedPatterns) == kBase);
    XSFLIB_CHECK(placed.U32(kBase + music.module + ntdlib::krawall::kModuleInstruments) ==
                 kBase + music.module + ntdlib::krawall::kModifiedPatterns + 4);
}

// Unpack() reads the test packer's stream, mapped at a DS address, to its bytes when the stream reaches the end code.
// The game unpacked the packer's streams to the same bytes (see the top of this file). The bytes include two whose top
// bits are the escape code. A stream cut before its end code reads past the end of the bytes, and Unpack() refuses it.
void TestUnpack()
{
    const Bytes kData = {0x12, 0xB4, 0x00, 0xFF, 0xBB, 0x7E, 0x01, 0xA0};
    const Bytes packed = krawall_files::PackModuleData(kData);
    const Bytes cut(packed.begin(), packed.end() - 2);
    constexpr uint32_t kBase = 0x02100000;

    Bytes whole_out;
    const bool whole = ntdlib::krawall::Unpack(xsflib::MappedBytes(packed, kBase), kBase, whole_out);
    Bytes cut_out;
    const bool cut_read = ntdlib::krawall::Unpack(xsflib::MappedBytes(cut, kBase), kBase, cut_out);

    XSFLIB_CHECK(whole && whole_out == kData);
    XSFLIB_CHECK(!cut_read);
}

// A mixer channel's record after a tick, as the game's code leaves it.
struct MixerValues
{
    bool operator==(const MixerValues&) const = default;

    int volume = 0;
    int pan = 0;
    int left = 0;
    int right = 0;
    int step = 0;
    int interpolation = 0;
};

// The DS test image's music file plays on the model as it does on the game's code. Each tick is 324 samples. Mixer
// channel 0 plays the module's channel 0: C-4 of sample 30 at step 33452 (8363 Hz at the library's rate, times 4), at
// volume 64 in the centre, then slides its volume down and its pitch up. Mixer channel 1 plays channel 1: C-5 of
// sample 31 at step 66904, panned left (-32), until the sample ends in tick 4, and again in the centre from tick 6 to
// tick 8. The mixer interpolates every note. The values are the game's (see the top of this file).
void TestTestFilesPlay()
{
    const NtrGame& game = ntdlib::krawall::NtrGames()[0];
    const auto [image, ids] = nds_files::BuildImage(krawall_files::NtrTestImage(game));
    const Rom rom = Rom::Parse(image);
    const std::optional<NtrGame> found = ntdlib::krawall::FindNtrGame(rom);
    const std::vector<ntdlib::krawall::NtrMusicFile> files = ntdlib::krawall::FindNtrMusicFiles(rom);
    XSFLIB_REQUIRE(found && found->version == 0 && files.size() == 1 && files[0].name == "1_Menu");
    const ntdlib::krawall::NtrImage built = ntdlib::krawall::BuildNtrImage(
        rom, *found, rom.FileData(files[0].id), ntdlib::krawall::DefaultNtrLayout(rom, *found));
    ntdlib::krawall::NtrPlayer player(built.View(), built.info, built.info.songs[0]);
    std::vector<uint64_t> times;
    std::vector<std::map<int, MixerValues>> ticks;
    player.OnTick(
        [&](uint64_t time)
        {
            times.push_back(time);
            std::map<int, MixerValues>& mixer = ticks.emplace_back();
            for (int m = 0; m < player.MixChannels(); m++)
            {
                const ntdlib::krawall::MixChannel& c = player.Mixer()[size_t(m)];
                if (c.status == 1)
                {
                    mixer[m] = {c.volume, c.pan, c.left, c.right, c.inc, c.hq};
                }
            }
        });

    while (ticks.size() < 16)
    {
        player.Frame();
    }

    for (size_t t = 1; t < times.size(); t++)
    {
        XSFLIB_CHECK(times[t] - times[t - 1] == 324);
    }

    const MixerValues kC4 = {64, 0, 32, 32, 33452, 8};
    const MixerValues kLeftC5 = {48, -32, 36, 12, 66904, 8};
    const MixerValues kQuieter = {56, 0, 28, 28, 33452, 8};
    XSFLIB_CHECK((ticks[0] == std::map<int, MixerValues>{{0, kC4}, {1, kLeftC5}}));
    XSFLIB_CHECK((ticks[3] == std::map<int, MixerValues>{{0, kC4}, {1, kLeftC5}}));
    XSFLIB_CHECK((ticks[4] == std::map<int, MixerValues>{{0, {60, 0, 30, 30, 33452, 8}}}));
    XSFLIB_CHECK((ticks[6] == std::map<int, MixerValues>{{0, kQuieter}, {1, {48, 0, 24, 24, 66904, 8}}}));
    XSFLIB_CHECK((ticks[9] == std::map<int, MixerValues>{{0, kQuieter}}));
    XSFLIB_CHECK((ticks[10] == std::map<int, MixerValues>{{0, {56, 0, 28, 28, 34748, 8}}}));
    XSFLIB_CHECK((ticks[14] == std::map<int, MixerValues>{{0, {56, 0, 28, 28, 36152, 8}}}));
    XSFLIB_CHECK((ticks[15] == std::map<int, MixerValues>{{0, kC4}, {1, kLeftC5}}));

    // The voices give the levels where 128 is full scale, at half the sides, and the rates at the DS's output rate:
    // 33452 / 65536 points a sample at 16,756,991 / 1024 samples a second.
    const ntdlib::krawall::MixVoice voice = player.VoiceOf(player.Channels()[0]);
    XSFLIB_CHECK(voice.playing && voice.interpolated && voice.left == 16 && voice.right == 16);
    XSFLIB_CHECK(std::fabs(voice.rate - 33452 * (16756991.0 / 1024) / 65536) < 1e-9);
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("krawall_ntr",
                                    []
                                    {
                                        TestDivider();
                                        TestSampleLoader();
                                        TestMusicFiles();
                                        TestDefaultLayout();
                                        TestTestMusicFile();
                                        TestUnpack();
                                        TestTestFilesPlay();
                                    });
}
