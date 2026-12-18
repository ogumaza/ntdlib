// SPDX-License-Identifier: MIT

// The tests of Amaze Entertainment's module player (amaze/): the reader of the sound data on the files of the test
// writer (testing/amaze_files.h), the table of games, the rule of the starts on an ARM9 binary with the tables, the
// stub's words, and a run and a walk on a synthetic image. The image's program has the routines that a run calls and
// hooks, with a player that queues a command a tick, loops or ends, and the shapes of the SDK's routines that the
// search finds. No game data.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "seqlib/testing/check.h"
#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/amaze/game.h"
#include "ntdlib/amaze/run.h"
#include "ntdlib/amaze/sound_data.h"
#include "ntdlib/amaze/starts.h"
#include "ntdlib/amaze/walk.h"
#include "ntdlib/arm/assembler.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/main_memory.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/testing/amaze_files.h"
#include "ntdlib/testing/amaze_game.h"
#include "ntdlib/testing/game_words.h"
#include "ntdlib/testing/nds_files.h"

namespace
{

namespace amaze = ntdlib::amaze;
namespace amaze_files = ntdlib::testing::amaze_files;
namespace amaze_game = ntdlib::testing::amaze_game;
namespace nds_files = ntdlib::testing::nds_files;
namespace ntr = ntdlib::ntr;
namespace snd = ntdlib::ntr::snd;

using amaze_game::kEnabledAtVolume;
using amaze_game::kInterruptEnable;
using amaze_game::kLoopRoutineSize;
using amaze_game::kNumberField;
using amaze_game::kPlayCommand;
using amaze_game::kTestTempo;
using amaze_game::SyntheticGame;
using ntdlib::arm::ArmAssembler;
using ntdlib::arm::Condition;
using seqlib::testing::Throws;
using xsflib::testing::Check;

using Bytes = std::vector<uint8_t>;

// Songs with no marker, two markers and one, a sample descriptor and a sample.
Bytes TestSoundData()
{
    const amaze_files::TestSong plain{.orders = {0, 1, 0xFF}, .instruments = {0}, .samples = {0}, .patterns = {0, 1}};
    const amaze_files::TestSong two_markers{
        .tempo = 150, .volumes = {64, 32, 16}, .pans = {0, 32, 64}, .orders = {0, 0xFE, 1, 0xFE, 2, 0xFF, 3}};
    const amaze_files::TestSong one_marker{.extra = 0x1234, .orders = {0, 0xFE, 1, 0xFF}};
    const amaze_files::TestSampleInfo info{.sample = 0,
                                           .flags = amaze::SampleInfo::kLoopFlag | 0x14,
                                           .volume = 48,
                                           .length = 0x305,
                                           .loop_start = 0x2EE,
                                           .loop_end = 0x305,
                                           .rate = 24100};

    return amaze_files::SoundDataFile({plain, two_markers, one_marker}, {info}, {{0, 0, 0, 0, 0x77, 0x87}});
}

void TestReader()
{
    const Bytes file = TestSoundData();
    const amaze::SoundData data(file);
    Check(data.Count(amaze::kSongSection) == 3 && data.Count(amaze::kSampleInfoSection) == 1 &&
              data.Count(amaze::kSampleSection) == 1 && data.Count(1) == 0,
          "the tables give each section's records");

    const amaze::Song song = data.ReadSong(1);
    Check(song.header.global_volume == 128 && song.header.tempo == 150 && song.header.speed == 6 &&
              song.header.flags == 0x0D && song.header.order_count == 7 && song.header.channel_count == 3,
          "the header's fields");
    Check(song.volumes == std::vector<uint8_t>{64, 32, 16} && song.pans == std::vector<uint8_t>{0, 32, 64},
          "a volume and a pan for each channel");
    Check(song.orders == std::vector<uint8_t>{0, 0xFE, 1, 0xFE, 2, 0xFF, 3}, "the orders");
    Check(song.Markers() == 2, "the markers before the end count, the order after it doesn't");
    Check(data.ReadSong(0).Markers() == 0 && data.ReadSong(2).Markers() == 1, "the other songs' markers");
    Check(data.ReadSong(2).header.extra == 0x1234, "the halfword at 8");

    const amaze::SongHeader& plain = data.ReadSong(0).header;
    Check(plain.instrument_count == 1 && plain.sample_count == 1 && plain.pattern_count == 2,
          "the counts of the lists after the orders");
    Check(data.Record(amaze::kSongSection, 0).size() == 12 + 4 + 3 + 2 * 4,
          "a song's record goes on with its lists, up to the next record");

    const amaze::SampleInfo info = data.ReadSampleInfo(0);
    Check(info.sample == 0 && info.Loops() && info.volume == 48 && info.length == 0x305 && info.loop_start == 0x2EE &&
              info.loop_end == 0x305 && info.rate == 24100,
          "the sample descriptor's fields");
    Check(std::ranges::equal(data.Sample(0), Bytes{0, 0, 0, 0, 0x77, 0x87}),
          "the last record ends at the file's end, header and all");
}

void TestReaderErrors()
{
    const Bytes file = TestSoundData();
    const amaze::SoundData data(file);
    Check(Throws<std::out_of_range>([&] { data.ReadSong(3); }), "a song that the file doesn't have");
    Check(Throws<std::out_of_range>([&] { data.Sample(1); }), "a sample that the file doesn't have");
    Check(Throws<std::out_of_range>([&] { data.Count(amaze::kSections); }), "a section past the last");

    Bytes uneven = file;
    xsflib::StoreLe32(&uneven[4], xsflib::LoadLe32(&uneven[4]) + 2);
    Check(Throws<xsflib::FormatError>([&] { amaze::SoundData{uneven}; }), "a table that doesn't end on a word");

    Bytes outside = file;
    xsflib::StoreLe32(&outside[0x28 + 4], static_cast<uint32_t>(file.size() + 1));
    Check(Throws<xsflib::FormatError>([&] { amaze::SoundData{outside}; }), "a record past the file's end");

    Check(Throws<xsflib::FormatError>([&] { amaze::SoundData{std::span(file).first(0x20)}; }),
          "a file too short for the offsets of the tables");

    // A song whose orders go past its record.
    amaze_files::TestSong long_orders{.orders = {0, 0xFF}};
    std::array<std::vector<Bytes>, amaze::kSections> sections;
    sections[amaze::kSongSection] = {amaze_files::SongRecord(long_orders)};
    sections[amaze::kSongSection][0][4] = 200;
    const Bytes short_song = amaze_files::SoundDataFile(sections);
    Check(Throws<xsflib::FormatError>([&] { amaze::SoundData(short_song).ReadSong(0); }),
          "a song too short for its orders");

    sections[amaze::kSongSection] = {amaze_files::SongRecord(long_orders)};
    sections[amaze::kSampleInfoSection] = {Bytes(20, 0)};
    const Bytes short_info = amaze_files::SoundDataFile(sections);
    Check(Throws<xsflib::FormatError>([&] { amaze::SoundData(short_info).ReadSampleInfo(0); }),
          "a sample descriptor too short");
}

void TestGames()
{
    Check(ntdlib::testing::FindsEachRow<amaze::Game>(amaze::Games(), amaze::GameOf), "each row is found by its words");

    const amaze::Game& game = amaze::Games().front();
    Check(amaze::GameOf("ATST", ntdlib::testing::CodeOf(game)) == nullptr, "another game code");

    ntr::LoadedCode code = ntdlib::testing::CodeOf(game);
    code.bytes[game.play.address - code.address] ^= 1;
    Check(amaze::GameOf(game.code, code) == nullptr, "code that differs in one routine");
}

// An ARM9 binary with `game`'s words, its options' defaults, a music table that gives each number song 0, and a level
// table with no music, then `rows` in it.
ntr::LoadedCode TablesCode(const amaze::Game& game, const std::vector<std::vector<uint8_t>>& rows)
{
    ntr::LoadedCode code = ntdlib::testing::CodeOf(game);
    const auto at = [&](uint32_t address) -> uint8_t&
    {
        return code.bytes[address - code.address];
    };
    at(game.option_defaults + amaze::kMusicOptionByte) = 95;
    for (uint32_t number = 0; number < amaze::kMusicNumbers; number++)
    {
        const uint32_t entry = game.music_table + number * amaze::kMusicEntryBytes;
        at(entry) = 0;
        at(entry + 1) = 0;
        at(entry + 2) = amaze::kLoopFlag;
        at(entry + 3) = 0;
    }
    for (uint32_t slot = 0; slot < amaze::kLevels * amaze::kLevelSlots; slot++)
    {
        at(game.level_table + slot * amaze::kLevelSlotBytes) = amaze::kNoMusic;
    }
    for (std::size_t row = 0; row < rows.size(); row++)
    {
        for (std::size_t slot = 0; slot < rows[row].size(); slot++)
        {
            at(game.level_table + static_cast<uint32_t>((row * amaze::kLevelSlots + slot) * amaze::kLevelSlotBytes)) =
                rows[row][slot];
        }
    }

    return code;
}

void SetSong(const amaze::Game& game, ntr::LoadedCode& code, uint32_t number, uint16_t song)
{
    const uint32_t entry = game.music_table + number * amaze::kMusicEntryBytes - code.address;
    xsflib::StoreLe16(&code.bytes[entry], song);
}

std::vector<amaze::PieceStart> StatesOf(std::span<const amaze::PieceStart> starts, uint32_t number)
{
    std::vector<amaze::PieceStart> states;
    for (const amaze::PieceStart& start : starts)
    {
        if (start.number == number)
        {
            states.push_back(start);
        }
    }

    return states;
}

void TestStarts()
{
    const amaze::Game& game = amaze::Games().front();
    // Number 1 starts two levels at full level and one after a change of state, number 2 the other way round. Number 4
    // starts two levels each way: a tie. Number 5 is in both slots of two rows, and in the second slot of two more.
    // Number 0, which the game's direct calls start three times, is in the second slot of one row. Number 7 is in the
    // third slot of two rows and in the last row, which no level reaches. Number 8 is in the fourth slot of a row.
    constexpr uint8_t kNo = amaze::kNoMusic;
    std::vector<std::vector<uint8_t>> rows = {{1, 2}, {1, 2}, {2, 1},        {4, 6},        {6, 4},
                                              {6, 4}, {4, 4}, {5, 5},        {5, 5},        {3, 5},
                                              {3, 5}, {6, 0}, {kNo, kNo, 7}, {kNo, kNo, 7}, {kNo, kNo, kNo, 8}};
    rows.resize(amaze::kLevels);
    rows.back() = {kNo, 7};
    ntr::LoadedCode code = TablesCode(game, rows);
    SetSong(game, code, 2, 2); // one marker
    SetSong(game, code, 4, 1); // two markers
    SetSong(game, code, 0, 1);
    const Bytes file = TestSoundData();
    const amaze::SoundData data(file);
    const std::vector<amaze::PieceStart> starts = amaze::StartsOf(game, code, data);

    const std::vector<amaze::PieceStart> one = StatesOf(starts, 1);
    Check(one.size() == 1 && one[0].level == amaze::kFullVolume && one[0].section == amaze::kTableSection &&
              one[0].suffix.empty() && one[0].flags == amaze::kLoopFlag,
          "the level of most scenes, and no state for a level of one scene");

    const std::vector<amaze::PieceStart> two = StatesOf(starts, 2);
    Check(two.size() == 2 && two[0].level == 95 && two[1].level == 95 && two[1].section == 1 &&
              two[1].suffix == "_SECTION1",
          "a state for the section that the song's marker reaches, at the manager's level");

    const std::vector<amaze::PieceStart> four = StatesOf(starts, 4);
    const auto is_section =
        [](const amaze::PieceStart& start, uint32_t section, uint32_t level, std::string_view suffix)
    {
        return start.section == section && start.level == level && start.suffix == suffix;
    };
    Check(four.size() == 6 && four[0].level == amaze::kFullVolume && four[1].level == 95 &&
              four[1].suffix == "_LEVEL95" && is_section(four[2], 1, amaze::kFullVolume, "_SECTION1") &&
              is_section(four[3], 1, 95, "_SECTION1_LEVEL95") &&
              is_section(four[4], 2, amaze::kFullVolume, "_SECTION2") &&
              is_section(four[5], 2, 95, "_SECTION2_LEVEL95"),
          "a tie goes to full level, the other level gets a state, and each section one at each level that a row's "
          "first start has");

    const std::vector<amaze::PieceStart> five = StatesOf(starts, 5);
    Check(five.size() == 2 && five[0].level == amaze::kFullVolume && five[1].level == 95,
          "a row counts once for each number in it, at the level of its first slot");

    const std::vector<amaze::PieceStart> zero = StatesOf(starts, 0);
    const std::vector<amaze::PieceStart> nine = StatesOf(starts, 9);
    Check(zero.size() == 3 && zero[0].level == amaze::kFullVolume && is_section(zero[1], 1, 95, "_SECTION1_LEVEL95") &&
              is_section(zero[2], 2, 95, "_SECTION2_LEVEL95"),
          "the direct starts' level, and the sections at the level of the rows, which no state has");
    Check(nine.size() == 1 && nine[0].level == amaze::kFullVolume, "a number that no scene starts, at full level");
    const std::vector<amaze::PieceStart> seven = StatesOf(starts, 7);
    const std::vector<amaze::PieceStart> eight = StatesOf(starts, 8);
    Check(seven.size() == 1 && seven[0].level == amaze::kFullVolume,
          "the slot of state 4 and the last row start no scene");
    Check(eight.size() == 1 && eight[0].level == 95, "the fourth slot starts a scene at the manager's level");
    Check(starts.size() == amaze::kMusicNumbers + 1 + 5 + 1 + 2, "one state for each other number");

    SetSong(game, code, 3, 3);
    Check(Throws<xsflib::FormatError>([&] { amaze::StartsOf(game, code, data); }),
          "a music table that names a song that the sound data doesn't have");
}

// The tick of the synthetic game (testing/amaze_game.h). Each tick queues kChannelVolume with the tick in the row, the
// order, the number and 0x55, and moves on a tick. A row has kTicks ticks and the song kOrders orders. Number 0 then
// loops to order 0, and the others end: the record's state becomes 0.
constexpr uint32_t kTicks = 4;
constexpr uint32_t kOrders = 2;

void WriteTick(ArmAssembler& a, int queue)
{
    const int done = a.NewLabel();
    const int loop_back = a.NewLabel();
    amaze_game::EnterPlayingTick(a, done);
    a.Mov(12, 0x55);
    a.Mov(0, static_cast<uint32_t>(snd::CommandId::kChannelVolume));
    a.Ldrb(1, 4, amaze::kPlayerTick);
    a.Ldrb(2, 4, amaze::kPlayerOrder);
    a.Ldrb(3, 4, kNumberField);
    amaze_game::CallQueue(a, queue);
    a.Ldrb(0, 4, amaze::kPlayerTick);
    a.Add(0, 0, 1);
    a.Strb(0, 4, amaze::kPlayerTick);
    a.Cmp(0, kTicks);
    a.B(done, Condition::kNe);
    a.Mov(0, 0);
    a.Strb(0, 4, amaze::kPlayerTick);
    a.Ldrb(0, 4, amaze::kPlayerOrder);
    a.Add(0, 0, 1);
    a.Strb(0, 4, amaze::kPlayerOrder);
    a.Cmp(0, kOrders);
    a.B(done, Condition::kNe);
    a.Ldrb(1, 4, kNumberField);
    a.Cmp(1, 0);
    a.B(loop_back, Condition::kEq);
    a.Mov(0, 0);
    a.Strb(0, 4, amaze::kPlayerState);
    a.B(done);
    a.Bind(loop_back);
    a.Mov(0, 0);
    a.Strb(0, 4, amaze::kPlayerOrder);
    a.Bind(done);
    a.Pop(0x8010);
}

amaze_game::SyntheticGame BuildSyntheticGame()
{
    return amaze_game::BuildSyntheticGame(WriteTick);
}

void TestStub()
{
    const SyntheticGame synthetic = BuildSyntheticGame();
    const ntr::Rom rom = ntr::Rom::Parse(synthetic.image);
    const ntr::LoadedCode arm9 = ntr::Arm9Code(rom);
    const amaze::SdkRoutines sdk = amaze::SdkRoutinesOf(arm9, rom.Header().arm9.entry);
    const amaze::Game& game = synthetic.game;

    const amaze::StubWords words{.number = 7, .section = 2, .level = 90};
    const amaze::Stub stub = amaze::StubOf(game, sdk, words);
    Check(stub.code.size() <= kLoopRoutineSize && stub.code.size() % 4 == 0, "the stub fits in the loop routine");
    const auto word_at = [&](uint32_t address)
    {
        return xsflib::LoadLe32(&stub.code[address - game.loop_routine.address]);
    };
    Check(stub.level_word == stub.section_word + 4 && stub.section_word == stub.number_word + 4 &&
              stub.level_word + 4 == game.loop_routine.address + stub.code.size(),
          "the data words end the stub");
    Check(word_at(stub.number_word) == 7 && word_at(stub.section_word) == 2 && word_at(stub.level_word) == 90,
          "the data words are the words");
    Check(amaze::StubOf(game, sdk).code.size() == stub.code.size(), "the words change no instruction");

    const std::vector<ntr::GamePatch> patches = amaze::PlayPatches(arm9, game, sdk, words);
    Check(patches.size() == 1 + stub.code.size() / 4, "the save set-up's patch, then a patch for each stub word");
    Check(patches[0].address == game.save_setup.address && patches[0].expected == game.save_setup.words[0] &&
              patches[0].value == 0xE12FFF1E,
          "the save set-up returns at once");
    bool stub_words = true;
    for (std::size_t i = 1; i < patches.size(); i++)
    {
        const auto address = static_cast<uint32_t>(game.loop_routine.address + 4 * (i - 1));
        stub_words = stub_words && patches[i].address == address &&
                     patches[i].expected == xsflib::LoadLe32(&arm9.bytes[address - arm9.address]) &&
                     patches[i].value == word_at(address);
    }
    Check(stub_words, "each patch puts a stub word in place of the game's word");

    amaze::Game small = game;
    small.loop_routine_size = 0x20;
    Check(Throws<std::length_error>([&] { amaze::StubOf(small, sdk); }), "a stub that doesn't fit");
    Check(Throws<std::invalid_argument>([&] { amaze::Run(rom, game, amaze::StubWords{}); }),
          "an image without the stub");
}

void TestRun()
{
    const SyntheticGame synthetic = BuildSyntheticGame();
    const ntr::Rom rom = ntr::Rom::Parse(synthetic.image);
    const amaze::Game& game = synthetic.game;

    const amaze::StubWords words{.number = 0, .section = 1, .level = 100};
    const Bytes image_bytes = amaze::PlayImage(rom, game, words);
    const ntr::Rom image = ntr::Rom::Parse(image_bytes);
    amaze::Run run(image, game, words);
    std::vector<amaze::Tick> ticks;
    while (ticks.size() < 10)
    {
        std::optional<amaze::Tick> tick = run.Next(1000);
        if (!tick)
        {
            break;
        }
        ticks.push_back(std::move(*tick));
    }

    Check(ticks.size() == 10, "the piece ticks");
    if (ticks.size() < 10)
    {
        return;
    }

    const snd::Command play{.id = static_cast<snd::CommandId>(kPlayCommand), .args = {1, 0, 0, 0}};
    Check(ticks[0].before == std::vector<snd::Command>{play}, "the play routine's command comes before the first tick");
    Check(ticks[1].before.empty(), "no command between the ticks");
    bool commands = true;
    bool places = true;
    for (std::size_t i = 0; i < ticks.size(); i++)
    {
        // The piece starts at the section's order, 1, and loops to order 0 after it.
        const auto order = static_cast<uint32_t>((1 + i / kTicks) % kOrders);
        const auto in_row = static_cast<uint32_t>(i % kTicks);
        const snd::Command volume{.id = snd::CommandId::kChannelVolume, .args = {in_row, order, 0, 0x55}};
        commands = commands && ticks[i].commands == std::vector<snd::Command>{volume};
        places = places && ticks[i].place.order == order && ticks[i].place.tick == in_row &&
                 ticks[i].place.tempo == kTestTempo && ticks[i].volume == 100;
    }
    Check(commands, "each tick contains its command, with the argument on the stack");
    Check(places, "each tick's place and level");
    const uint32_t enabled = ntr::MainMemoryWord(run.Machine().MainMemory(), kEnabledAtVolume);
    const uint32_t enabled_after = run.Machine().Arm9().Load(kInterruptEnable, 4);
    Check((enabled & 1) == 0 && (enabled_after & 1) == 1,
          "the VBlank interrupt is masked at the volume call, and enabled after it");
    Check((enabled_after & amaze_game::kVolumeInterrupt) != 0, "the bits of IE that volume sets stay set");
    Check(ticks[1].sound_work == ticks[0].sound_work + 1 && ticks[1].clock > ticks[0].clock, "a tick each VBlank");
    Check(!run.Ended() && !run.CutOff(), "the piece plays on");
    Check(!run.Next(run.SoundWorks()) && run.CutOff(), "a run stops at its limit of the sound work's entries");
}

void TestWalk()
{
    const SyntheticGame synthetic = BuildSyntheticGame();
    const ntr::Rom rom = ntr::Rom::Parse(synthetic.image);
    const amaze::Game& game = synthetic.game;
    const amaze::StubWords looped{.number = 0};
    const Bytes looped_bytes = amaze::PlayImage(rom, game, looped);
    const ntr::Rom looped_image = ntr::Rom::Parse(looped_bytes);
    {
        amaze::Run run(looped_image, game, looped);
        std::vector<double> times;
        const amaze::PieceWalk walk = amaze::WalkPiece(run, {.loops = 1, .most_sound_works = 1000},
                                                       [&](const amaze::Tick& /*tick*/, double time, std::size_t number)
                                                       {
                                                           times.push_back(time);
                                                           Check(number + 1 == times.size(), "the ticks come in order");
                                                       });
        Check(walk.plan.loops && walk.plan.loop_start == 0 && walk.plan.loop_end == kTicks * kOrders &&
                  walk.plan.end == kTicks * kOrders && walk.ticks == kTicks * kOrders + 1 && !walk.cut_off,
              "the walk finds the loop and plays it once");
        Check(times.size() == walk.ticks && times[1] == 1.0, "a tick at tempo 150 is a VBlank");
    }
    uint64_t first_sound_work = 0;
    {
        amaze::Run run(looped_image, game, looped);
        const amaze::PieceLength length = amaze::MeasurePiece(run, 1000);
        Check(!length.ended && !length.cut_off && length.intro == 0 && length.pass == kTicks * kOrders &&
                  length.first_sound_work > 0,
              "the looped piece's length");
        first_sound_work = length.first_sound_work;
    }

    const amaze::StubWords ending{.number = 1};
    const Bytes ending_bytes = amaze::PlayImage(rom, game, ending);
    const ntr::Rom ending_image = ntr::Rom::Parse(ending_bytes);
    {
        amaze::Run run(ending_image, game, ending);
        const amaze::PieceLength length = amaze::MeasurePiece(run, 1000);
        Check(length.ended && !length.cut_off && length.pass == 0 && length.intro == kTicks * kOrders - 1,
              "the piece that ends ends at its last tick");
        Check(run.Ended() && !run.Next(1000), "no tick after the end");
    }
    {
        amaze::Run run(ending_image, game, ending);
        const amaze::PieceLength length = amaze::MeasurePiece(run, first_sound_work + 3);
        Check(length.cut_off && !length.ended && length.intro > 0, "the cut-off of a piece that plays on");
    }
}

} // namespace

int main()
{
    TestReader();
    TestReaderErrors();
    TestGames();
    TestStarts();
    TestStub();
    TestRun();
    TestWalk();

    return xsflib::testing::Summary("amaze");
}
