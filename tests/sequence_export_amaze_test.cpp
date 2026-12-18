// SPDX-License-Identifier: MIT

// Tests of the conversion of Amaze Entertainment's module player (ntdlib/sequence_export/amaze/convert.h) on a
// synthetic game (testing/amaze_game.h). The game's tick plays a script: in each tick, it queues the script's commands
// to the sound driver and sets the player's place. The expected values come from the commands and the sound channels'
// registers as GBATEK gives them: a channel plays its points at the system clock / 2 / timer, and its sides at volume /
// 128 / divider, split by the pan. No game data.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/midi/reader.h"
#include "seqlib/sf2/reader.h"
#include "seqlib/testing/check.h"
#include "xsflib/bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/amaze/game.h"
#include "ntdlib/amaze/run.h"
#include "ntdlib/amaze/sound_data.h"
#include "ntdlib/amaze/starts.h"
#include "ntdlib/arm/assembler.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/sequence_export/amaze/convert.h"
#include "ntdlib/sequence_export/frame.h"
#include "ntdlib/sequence_export/performance_base.h"
#include "ntdlib/testing/amaze_files.h"
#include "ntdlib/testing/amaze_game.h"
#include "ntdlib/testing/fnv1a.h"
#include "ntdlib/testing/nds_files.h"

namespace
{

namespace amaze = ntdlib::amaze;
namespace amaze_files = ntdlib::testing::amaze_files;
namespace amaze_game = ntdlib::testing::amaze_game;
namespace azs = ntdlib::sequence_export::amaze;
namespace ntr = ntdlib::ntr;
namespace snd = ntdlib::ntr::snd;

using ntdlib::arm::ArmAssembler;
using ntdlib::arm::Condition;

using Bytes = std::vector<uint8_t>;

// The word in main memory that holds the address of the script's next tick.
constexpr uint32_t kCursor = 0x02100400;

// The timers of the test: 1024 plays a sample's points at 16,364.25 Hz, 512 at twice that, and 1084 a little under a
// semitone below 1024.
constexpr int kTimer = 1024;
constexpr int kOctaveUp = 512;
constexpr int kBendDown = 1084;

// The rate of sample 0's descriptor.
constexpr uint32_t kDescriptorRate = 16364;

// The rows of each pattern, the ticks of each row and the orders of the song.
constexpr int kRows = 4;
constexpr int kSpeed = 2;
constexpr int kOrders = 2;
constexpr int kScriptTicks = kRows * kSpeed * kOrders;

// The tempo at which play starts the number, a tick each video frame, and the tempo from the tick after kSlowTick on,
// a tick each 1.5 frames.
constexpr int kStartTempo = static_cast<int>(amaze_game::kTestTempo);
constexpr int kSlowTempo = 100;
constexpr int kSlowTick = 7;

// The player's place that a tick of the script leaves for the next tick.
struct TestPlace
{
    int order = 0;
    int rows_left = 0;
    int tick = 0;
    int speed = kSpeed;
    int tempo = kStartTempo;
};

// A tick of the script: the commands that it queues, and the place after it. The data address of a PCM set-up is the
// number of a test sample, which the game's code replaces with the sample's address.
struct ScriptTick
{
    std::vector<snd::Command> commands;
    TestPlace after;
};

// Sample 0: 64 points of PCM8 that loop whole. Sample 1: 32 points of PCM16 that play once.
std::vector<Bytes> TestSamples()
{
    Bytes pcm8;
    for (int i = 0; i < 64; i++)
    {
        pcm8.push_back(static_cast<uint8_t>(i < 32 ? i * 4 : 252 - (i - 32) * 4));
    }

    Bytes pcm16;
    for (int i = 0; i < 32; i++)
    {
        xsflib::AppendLe16(pcm16, static_cast<uint16_t>(0x8001 + i * 0x0800));
    }

    return {pcm8, pcm16};
}

snd::Command SetUp(int channel, int sample, int timer, int volume, int divider, int pan)
{
    const bool pcm16 = sample == 1;
    return snd::CommandOf(snd::PcmChannelSetup{.channel = channel,
                                               .data = static_cast<uint32_t>(sample),
                                               .format = pcm16 ? 1 : 0,
                                               .loop = pcm16 ? 2 : 1,
                                               .loop_length = 16,
                                               .volume = volume,
                                               .divider = divider,
                                               .timer = timer,
                                               .pan = pan});
}

snd::Command ToChannels(snd::CommandId id, uint32_t mask, uint32_t a1 = 0, uint32_t a2 = 0)
{
    return {id, {mask, a1, a2, 0}};
}

// The script. The song reads a row every kSpeed ticks, kRows rows a pattern, and then loops to its first tick. The
// commands:
//
// - Tick 0: channel 0 plays sample 0 at kTimer, volume 127, at the centre, and channel 1 plays sample 1 at kTimer,
//   volume 64 / 2, on the left. Sample 1 ends within the frame.
// - Tick 2: channel 0's volume falls to 64. Tick 4: channel 1 plays sample 1 an octave up on the right. Tick 5: channel
//   0's timer bends it down. Tick 6: channel 0 stops.
// - Tick 8: channel 0 plays sample 0 an octave up, with the pan 32. Tick 9: channel 1 plays sample 1 at the centre,
//   1.5 frames after tick 8: between two frames. Tick 10: a PSG set-up. Ticks 12 and 14: the master volume falls to 64
//   and comes back. Tick 15: channel 0 stops.
std::vector<ScriptTick> TestScript()
{
    using enum snd::CommandId;
    std::vector<ScriptTick> script(kScriptTicks);
    for (int i = 0; i < kScriptTicks; i++)
    {
        const int row = i / kSpeed;
        script[static_cast<size_t>(i)].after = {.order = row / kRows,
                                                .rows_left = kRows - 1 - row % kRows,
                                                .tick = i % kSpeed == 0 ? kSpeed : 1,
                                                .tempo = i >= kSlowTick ? kSlowTempo : kStartTempo};
    }

    const auto add = [&](int tick, const snd::Command& command)
    {
        script[static_cast<size_t>(tick)].commands.push_back(command);
    };
    add(0, SetUp(0, 0, kTimer, 127, 0, 64));
    add(0, SetUp(1, 1, kTimer, 64, 1, 0));
    add(0, ToChannels(kStartTimer, 3));
    add(2, ToChannels(kChannelVolume, 1, 64, 0));
    add(4, SetUp(1, 1, kOctaveUp, 127, 0, 127));
    add(4, ToChannels(kStartTimer, 2));
    add(5, ToChannels(kChannelTimer, 1, kBendDown));
    add(6, ToChannels(kStopTimer, 1));
    add(8, SetUp(0, 0, kOctaveUp, 127, 0, 64));
    add(8, ToChannels(kStartTimer, 1));
    add(8, ToChannels(kChannelPan, 1, 32));
    add(9, SetUp(1, 1, kTimer, 127, 0, 64));
    add(9, ToChannels(kStartTimer, 2));
    add(10, snd::CommandOf(snd::PsgChannelSetup{.channel = 8, .volume = 127, .timer = kTimer, .pan = 64}));
    add(12, {kMasterVolume, {64, 0, 0, 0}});
    add(14, {kMasterVolume, {127, 0, 0, 0}});
    add(15, ToChannels(kStopTimer, 1));

    return script;
}

// Writes a tick routine that plays `script` and then loops to its first tick, with `samples` after it. The game's
// literal pool follows the samples.
amaze_game::TickRoutine ScriptRoutine(const std::vector<ScriptTick>& script, const std::vector<Bytes>& samples)
{
    return [script, samples](ArmAssembler& a, int queue)
    {
        const int done = a.NewLabel();
        const int jump = a.NewLabel();
        std::vector<int> blocks;
        std::vector<int> sample_labels;
        for (size_t i = 0; i < script.size(); i++)
        {
            blocks.push_back(a.NewLabel());
        }
        for (size_t i = 0; i < samples.size(); i++)
        {
            sample_labels.push_back(a.NewLabel());
        }

        // Player 0, while it plays: jump to the tick of the cursor, or to the first.
        amaze_game::EnterPlayingTick(a, done);
        a.LoadConstant(0, kCursor);
        a.Ldr(0, 0);
        a.Cmp(0, 0);
        a.B(jump, Condition::kNe);
        a.LoadAddress(0, blocks[0]);
        a.Bind(jump);
        a.Bx(0);

        // Each tick: its commands, the place after it and the cursor.
        for (size_t i = 0; i < script.size(); i++)
        {
            a.Bind(blocks[i]);
            for (const snd::Command& command : script[i].commands)
            {
                a.LoadConstant(12, command.args[3]);
                a.LoadConstant(0, static_cast<uint32_t>(command.id));
                a.LoadConstant(1, command.args[0]);
                if (command.id == snd::CommandId::kSetUpPcmChannel)
                {
                    a.LoadAddress(2, sample_labels.at(command.args[1]));
                }
                else
                {
                    a.LoadConstant(2, command.args[1]);
                }
                a.LoadConstant(3, command.args[2]);
                amaze_game::CallQueue(a, queue);
            }

            const TestPlace& after = script[i].after;
            for (const auto& [offset, value] :
                 {std::pair{amaze::kPlayerOrder, after.order}, std::pair{amaze::kPlayerTick, after.tick},
                  std::pair{amaze::kPlayerSpeed, after.speed}, std::pair{amaze::kPlayerTempo, after.tempo}})
            {
                a.Mov(0, static_cast<uint32_t>(value));
                a.Strb(0, 4, static_cast<int>(offset));
            }
            a.Mov(0, static_cast<uint32_t>(after.rows_left));
            a.Strh(0, 4, static_cast<int>(amaze::kPlayerRowsLeft));
            a.LoadAddress(0, blocks[(i + 1) % script.size()]);
            a.LoadConstant(1, kCursor);
            a.Str(0, 1);
            a.B(done);
        }

        a.Bind(done);
        a.Pop(0x8010);

        // The samples, in main memory as the game loads them.
        for (size_t s = 0; s < samples.size(); s++)
        {
            a.Bind(sample_labels[s]);
            for (size_t b = 0; b < samples[s].size(); b += 4)
            {
                a.Word(xsflib::LoadLe32(&samples[s][b]));
            }
        }
    };
}

// The sound data: song 0 with the orders 0 and 1 and two patterns of kRows rows, a descriptor of sample 0 and the
// samples.
Bytes TestSoundData()
{
    const amaze_files::TestSong song{
        .orders = {0, 1, 0xFF}, .instruments = {0, 1}, .samples = {0, 1}, .patterns = {0, 1}};
    std::array<std::vector<Bytes>, 10> sections;
    sections[amaze::kSongSection] = {amaze_files::SongRecord(song)};
    sections[amaze::kSampleInfoSection] = {amaze_files::SampleInfoRecord(
        {.sample = 0, .flags = amaze::SampleInfo::kLoopFlag, .length = 16, .loop_end = 16, .rate = kDescriptorRate})};
    sections[amaze::kPatternSection] = {amaze_files::PatternRecord(kRows), amaze_files::PatternRecord(kRows)};
    sections[amaze::kSampleSection] = TestSamples();

    return amaze_files::SoundDataFile(sections);
}

// The synthetic game that plays `script`, with the sound data in its image.
amaze_game::SyntheticGame TestGame(const std::vector<ScriptTick>& script)
{
    return amaze_game::BuildSyntheticGame(ScriptRoutine(script, TestSamples()),
                                          {{amaze::kSoundDataPath, TestSoundData()}});
}

// Returns the conversion of music number 0 of the game that plays `script`, with `loops` passes of its loop.
azs::Conversion ConvertScript(const std::vector<ScriptTick>& script, int loops)
{
    const amaze_game::SyntheticGame synthetic = TestGame(script);
    const ntr::Rom rom = ntr::Rom::Parse(synthetic.image);
    const amaze::PieceStart start;
    const azs::Pieces pieces{.game = synthetic.game,
                             .image = amaze::PlayImage(rom, synthetic.game),
                             .pieces = {{start, 0, azs::PieceName(start)}}};

    return azs::ConvertPiece(rom, pieces, 0, loops, "xyz2midi");
}

// Returns the events with the status byte `status` at `tick`, in their order.
std::vector<seqlib::midi::Event> At(const seqlib::midi::File& file, uint8_t status, uint64_t tick)
{
    std::vector<seqlib::midi::Event> events;
    for (const seqlib::midi::Event& e : file.Find(status))
    {
        if (e.tick == tick)
        {
            events.push_back(e);
        }
    }

    return events;
}

// Returns the last value of controller `controller` at `tick` on `channel`, or -1 for none.
int Controller(const seqlib::midi::File& file, int channel, uint64_t tick, int controller)
{
    int value = -1;
    for (const seqlib::midi::Event& e : At(file, static_cast<uint8_t>(0xB0 | channel), tick))
    {
        if (e.bytes[1] == controller)
        {
            value = e.bytes[2];
        }
    }

    return value;
}

// Returns the ticks of the events with the status byte `status`.
std::vector<uint64_t> Ticks(const seqlib::midi::File& file, uint8_t status)
{
    std::vector<uint64_t> ticks;
    for (const seqlib::midi::Event& e : file.Find(status))
    {
        ticks.push_back(e.tick);
    }

    return ticks;
}

// A piece's name is its number and its state's suffix. FindPieces finds nothing in an image of a game without a row.
void TestNames()
{
    const Bytes other = ntdlib::testing::nds_files::BuildImage(ntdlib::testing::nds_files::Image{}).first;
    std::vector<std::string> warnings;

    const std::optional<azs::Pieces> none = azs::FindPieces(ntr::Rom::Parse(other), warnings);

    XSFLIB_CHECK(!none && warnings.empty());
    XSFLIB_CHECK(azs::PieceName({.number = 7, .suffix = "_SECTION1"}) == "7_SECTION1");
    XSFLIB_CHECK(azs::PieceName({.number = 12}) == "12");
}

// The conversion of the script with one pass of its loop.
//
// - The player's first tick shows the place that play left, tick 0 of the row. Tick 16 plays the script's first tick
//   again, and the place after it is the place after tick 0. The walk therefore finds the loop from tick 1 to tick 17.
// - A MIDI tick is a tick of the player.
// - Channel 0 is MIDI channel 0, and channel 1 is MIDI channel 1. Sample 0's descriptor gives its rate, 16,364 Hz.
//   Sample 1 has no descriptor: it takes the rate of its first note, 33,513,982 / 2 / 1024 = 16,364.25 Hz, 16,364 to
//   the nearest Hz. At kTimer both play key 60, and at kOctaveUp key 72.
// - The notes of sample 1 play its 32 points once. They end in the tick after their start.
// - A note on tick 9 starts 9.5 frames after the first tick: between two frames.
void TestConversion()
{
    const azs::Conversion c = ConvertScript(TestScript(), 1);

    // The SoundFont.
    const seqlib::sf2::Records sf2 = seqlib::sf2::Read(c.sf2);
    XSFLIB_REQUIRE(sf2.Count("shdr", seqlib::sf2::kSampleHeaderSize) == 3);
    XSFLIB_CHECK(std::lround(ntr::PointsPlayed(ntr::kSystemClockHz, kTimer)) == 16364);
    for (size_t s = 0; s < 2; s++)
    {
        const uint8_t* header = sf2.Record("shdr", seqlib::sf2::kSampleHeaderSize, s);
        XSFLIB_CHECK(xsflib::LoadLe32(header + 36) == 16364 && header[40] == 60);
    }

    // The loop and the length.
    const seqlib::midi::File midi = seqlib::midi::Read(c.midi);
    XSFLIB_CHECK(c.performance.loop && c.performance.loop->start == 1 && c.performance.loop->end == 17);
    XSFLIB_CHECK(c.performance.end_tick == 17 && c.performance.loops == 1 && !c.performance.truncated);
    const double frames = kSlowTick + 1 + (17 - kSlowTick - 1) * 1.5;
    const double frame_seconds = static_cast<double>(ntr::kFrameCycles) / ntr::kSystemClockHz;
    XSFLIB_CHECK(std::fabs(c.performance.seconds - frames * frame_seconds) < 1e-9);

    // The notes.
    XSFLIB_CHECK((Ticks(midi, 0x90) == std::vector<uint64_t>{0, 8, 16}));
    XSFLIB_CHECK((Ticks(midi, 0x80) == std::vector<uint64_t>{6, 15, 17}));
    XSFLIB_CHECK((Ticks(midi, 0x91) == std::vector<uint64_t>{0, 4, 9, 16}));
    XSFLIB_CHECK((Ticks(midi, 0x81) == std::vector<uint64_t>{1, 5, 10, 17}));
    XSFLIB_CHECK(At(midi, 0x90, 0)[0].bytes[1] == 60 && At(midi, 0x90, 8)[0].bytes[1] == 72);
    XSFLIB_CHECK(At(midi, 0x91, 0)[0].bytes[1] == 60 && At(midi, 0x91, 4)[0].bytes[1] == 72 &&
                 At(midi, 0x91, 9)[0].bytes[1] == 60);

    // The pans, the levels and the bend.
    XSFLIB_CHECK(Controller(midi, 0, 0, 10) == 64 && Controller(midi, 1, 0, 10) == 0 &&
                 Controller(midi, 1, 4, 10) == 127);
    XSFLIB_CHECK(Controller(midi, 0, 8, 10) < 64 && Controller(midi, 0, 8, 10) > 0);
    XSFLIB_CHECK(Controller(midi, 0, 2, 11) < Controller(midi, 0, 0, 11));
    XSFLIB_CHECK(Controller(midi, 0, 12, 11) < Controller(midi, 0, 8, 11) &&
                 Controller(midi, 0, 14, 11) == Controller(midi, 0, 8, 11));
    const std::vector<seqlib::midi::Event> bend = At(midi, 0xE0, 5);
    XSFLIB_REQUIRE(bend.size() == 1);
    XSFLIB_CHECK((bend[0].bytes[1] | bend[0].bytes[2] << 7) < 8192);

    // The report.
    XSFLIB_CHECK((c.performance.presets == std::vector<int>{0, 1}));
    XSFLIB_CHECK(c.samples == 2 && c.channels == 2 && c.sfz.files.empty());
    XSFLIB_CHECK(c.performance.approximations.size() == 2 &&
                 c.performance.approximations.at(ntdlib::sequence_export::kNoInterpolation) == 7 &&
                 c.performance.approximations.at(
                     "note on the player's average tick (the console plays the tick on the next frame)") == 1);
    XSFLIB_REQUIRE(c.warnings.size() == 1);
    XSFLIB_CHECK(c.warnings[0].starts_with("the conversion leaves out the sound driver's command 0x"));
}

// A piece without a note isn't converted.
void TestNoNote()
{
    std::vector<ScriptTick> script = TestScript();
    for (ScriptTick& tick : script)
    {
        tick.commands.clear();
    }

    XSFLIB_CHECK(seqlib::testing::Throws<ntdlib::sequence_export::NotConverted>([&] { ConvertScript(script, 1); }));
}

// The record of the conversion's files with two passes of the loop: their FNV-1a hash. The other tests check the
// values that the commands give.
void TestRecord()
{
    const azs::Conversion c = ConvertScript(TestScript(), 2);

    ntdlib::testing::Fnv1a hash;
    for (const Bytes* file : {&c.midi, &c.sf2})
    {
        hash.Add(file->size(), 8);
        for (const uint8_t b : *file)
        {
            hash.Add(b, 1);
        }
    }

    XSFLIB_CHECK(hash.Value() == 0xD3C161079C766B3D);
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("sequence_export_amaze",
                                    []
                                    {
                                        TestNames();
                                        TestConversion();
                                        TestNoNote();
                                        TestRecord();
                                    });
}
