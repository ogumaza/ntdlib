// SPDX-License-Identifier: MIT

// Tests of the game's row (ntdlib/rockstar/game.h), the stream player (ntdlib/rockstar/player.h) and the player's known
// bugs (ntdlib/rockstar/known_bugs.h), on code and streams that the tests build. No game data.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/known_bugs.h"
#include "xsflib/testing/check.h"

#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/rockstar/game.h"
#include "ntdlib/rockstar/known_bugs.h"
#include "ntdlib/rockstar/player.h"
#include "ntdlib/rockstar/streams.h"
#include "ntdlib/testing/game_words.h"

using xsflib::testing::ErrorOf;

namespace
{

namespace rockstar = ntdlib::rockstar;
namespace ntr = ntdlib::ntr;

constexpr uint64_t kSecond = ntr::kSystemClockHz;

const rockstar::Game& TheGame()
{
    return rockstar::Games()[0];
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

// The left side of each output sample of `out` from `first` on, less the bias.
std::vector<int> LeftOf(const std::vector<ntr::SoundOutput>& out, std::size_t first, std::size_t count)
{
    std::vector<int> left;
    for (std::size_t i = first; i < first + count && i < out.size(); i++)
    {
        left.push_back(out[i].left - ntr::kMiddleBias);
    }

    return left;
}

bool AllEqual(const std::vector<int>& values, int value)
{
    return !values.empty() && std::ranges::all_of(values, [&](int v) { return v == value; });
}

void TestRows()
{
    XSFLIB_CHECK(ntdlib::testing::FindsEachRow(rockstar::Games(), rockstar::GameOf));
    XSFLIB_CHECK(rockstar::GameOf("YGXJ", ntdlib::testing::CodeOf(TheGame())) == nullptr);

    // Code that differs in one word.
    std::vector<ntr::GameWord> words = rockstar::WordsOf(TheGame());
    words[0].value ^= 1;
    XSFLIB_CHECK(rockstar::GameOf("YGXE", ntdlib::testing::CodeWithWords(words)) == nullptr);
}

void TestStations()
{
    // The table's words up to -1.
    std::vector<ntr::GameWord> words = rockstar::WordsOf(TheGame());
    const uint32_t table = TheGame().stations;
    for (const auto& [i, word] : std::array<std::array<uint32_t, 2>, 4>{{{0, 0}, {1, 2}, {2, 11}, {3, 0xFFFFFFFF}}})
    {
        words.push_back({.address = table + 4 * i, .value = word});
    }
    const ntr::LoadedCode code = ntdlib::testing::CodeWithWords(words);
    XSFLIB_CHECK(rockstar::StationsOf(TheGame(), code, 30) == (std::vector<uint32_t>{0, 2, 11}));

    // A stream that the table doesn't have, and a table without an end.
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::StationsOf(TheGame(), code, 11); }).empty());
    const ntr::LoadedCode endless = ntdlib::testing::CodeWithWords(rockstar::WordsOf(TheGame()), 0x200000, 0);
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::StationsOf(TheGame(), endless, 30); }).empty());
}

void TestChannelSettings()
{
    XSFLIB_CHECK(rockstar::ChannelTimer(TheGame(), 16000) == 1047);
    XSFLIB_CHECK(rockstar::ChannelTimer(TheGame(), 11025) == 1519);
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>([&] { rockstar::ChannelTimer(TheGame(), 0); }).empty());
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>([&] { rockstar::ChannelTimer(TheGame(), 200); }).empty());

    XSFLIB_CHECK(rockstar::PlaysOnce(TheGame(), 9) && !rockstar::PlaysOnce(TheGame(), 8));
}

void TestRefills()
{
    // Two chunks of PCM, the first at 32 and the second at -32: the channel plays the second from the refills, then
    // stops after the pass.
    const rockstar::StreamRecord record = PcmRecord(2 * rockstar::kPcmChunkSamples + 100);
    std::vector<uint8_t> bytes(record.sector_size, 0x20);
    std::fill(bytes.begin() + rockstar::kPcmChunkSamples, bytes.end(), static_cast<uint8_t>(-32));
    rockstar::StreamPlayer player(TheGame(), 1, record, bytes);
    XSFLIB_CHECK(player.Samples().size() == 2 * rockstar::kPcmChunkSamples);

    std::vector<ntr::SoundOutput> out;
    player.Run(13 * kSecond, out);

    const ntr::ChannelControl control = player.Unit().ControlOf(TheGame().channel);
    XSFLIB_CHECK(control.repeat == ntr::ChannelRepeat::kLoop && control.format == ntr::ChannelFormat::kPcm8);
    XSFLIB_CHECK(control.pan == 0x40 && control.volume == 0x7F);
    const auto at = [](double seconds)
    {
        return static_cast<std::size_t>(seconds * ntr::kOutputRate);
    };
    const std::vector<int> first = LeftOf(out, at(1.0), 1000);
    const std::vector<int> second = LeftOf(out, at(8.0), 1000);
    XSFLIB_CHECK(AllEqual(first, first[0]) && first[0] > 0);
    XSFLIB_CHECK(AllEqual(second, second[0]) && second[0] < 0);
    XSFLIB_CHECK(AllEqual(LeftOf(out, at(12.5), 1000), 0));
    XSFLIB_CHECK(!player.Playing());
}

void TestOneShotSamples()
{
    // A half of the buffer for each refill that reads the stream: the runs of stream 7 at 196,608 and 200,000 bytes.
    constexpr uint32_t kHalf = rockstar::kPcmChunkSamples / 2;
    XSFLIB_CHECK(rockstar::OneShotSamples(TheGame(), 7, PcmRecord(196608)) == 2 * kHalf);
    XSFLIB_CHECK(rockstar::OneShotSamples(TheGame(), 7, PcmRecord(200000)) == 3 * kHalf);
    XSFLIB_CHECK(rockstar::OneShotSamples(TheGame(), 9, PcmRecord(rockstar::kPcmChunkSamples + 1)) == kHalf);

    // A stream that fits, one that loops, and one of IMA-ADPCM.
    XSFLIB_CHECK(rockstar::OneShotSamples(TheGame(), 9, PcmRecord(rockstar::kPcmChunkSamples)) == 0);
    XSFLIB_CHECK(rockstar::OneShotSamples(TheGame(), 8, PcmRecord(196608)) == 0);
    rockstar::StreamRecord adpcm = PcmRecord(196608);
    adpcm.adpcm = true;
    XSFLIB_CHECK(rockstar::OneShotSamples(TheGame(), 9, adpcm) == 0);
}

void TestOneShotRefills()
{
    // Two chunks of PCM in a stream that plays once, the first at 32 and the second at -32: the game sets the volume
    // to 0 as the channel starts the second chunk, which never sounds.
    const rockstar::StreamRecord record = PcmRecord(2 * rockstar::kPcmChunkSamples);
    std::vector<uint8_t> bytes(record.sector_size, 0x20);
    std::fill(bytes.begin() + rockstar::kPcmChunkSamples, bytes.end(), static_cast<uint8_t>(-32));
    rockstar::StreamPlayer player(TheGame(), 9, record, bytes);
    XSFLIB_CHECK(player.Samples().size() == rockstar::kPcmChunkSamples);

    std::vector<ntr::SoundOutput> out;
    player.Run(8 * kSecond, out);

    const auto at = [](double seconds)
    {
        return static_cast<std::size_t>(seconds * ntr::kOutputRate);
    };
    const std::vector<int> first = LeftOf(out, at(6.0), 1000);
    XSFLIB_CHECK(AllEqual(first, first[0]) && first[0] > 0);
    XSFLIB_CHECK(AllEqual(LeftOf(out, at(6.25), at(1.5)), 0));
    XSFLIB_CHECK(!player.Playing());
}

void TestOnce()
{
    // A stream of `once` plays its size once: 1,000 samples.
    const rockstar::StreamRecord record = PcmRecord(1002);
    const std::vector<uint8_t> bytes(record.sector_size, 0x20);
    rockstar::StreamPlayer player(TheGame(), 9, record, bytes, {.start_clock = 100});
    XSFLIB_CHECK(player.Samples().size() == 1000);
    XSFLIB_CHECK(player.Playing());

    std::vector<ntr::SoundOutput> out;
    player.Run(kSecond / 4, out);

    XSFLIB_CHECK(player.Unit().ControlOf(TheGame().channel).repeat == ntr::ChannelRepeat::kOneShot);
    XSFLIB_CHECK(!player.Playing());
    XSFLIB_CHECK(AllEqual(LeftOf(out, 100, 1000), LeftOf(out, 100, 1)[0]) && LeftOf(out, 100, 1)[0] > 0);
    XSFLIB_CHECK(AllEqual(LeftOf(out, 4000, 1000), 0));

    // Another stream that fits the buffer loops in the game. The player plays it once too.
    rockstar::StreamPlayer looped(TheGame(), 8, record, bytes);
    looped.Run(kSecond / 4, out);
    XSFLIB_CHECK(looped.Unit().ControlOf(TheGame().channel).repeat == ntr::ChannelRepeat::kLoop);
    XSFLIB_CHECK(!looped.Playing());
}

void TestAdpcmLength()
{
    // A stream of IMA-ADPCM of 21 blocks, as stream 17 of the USA release: its size on sectors is 43,520 bytes, and
    // the channel plays 62,416 of its 86,016 samples. A run of the game's load of stream 17 set the channel to 15,604
    // words of the buffer, with no alarm to refill it.
    std::vector<int16_t> saw(rockstar::kLeastAdpcmChunks * rockstar::kAdpcmChunkSamples);
    for (std::size_t i = 0; i < saw.size(); i++)
    {
        saw[i] = static_cast<int16_t>(static_cast<int>(i % 400) * 100 - 20000);
    }
    const std::vector<uint8_t> blocks = rockstar::EncodeStream(true, saw);
    rockstar::StreamRecord record = {.format_tag = 0x11,
                                     .channels = 1,
                                     .rate = 16000,
                                     .bits = 4,
                                     .size = 43520,
                                     .sector_size = 43520,
                                     .adpcm = true,
                                     .blocks = 9};
    const rockstar::StreamPlayer cut(TheGame(), 17, record, std::span(blocks).first(record.size));
    XSFLIB_CHECK(cut.Samples().size() == 62416);
    XSFLIB_CHECK(std::ranges::equal(cut.Samples(), rockstar::PlayedSamples(record, blocks, 62416)));

    // EncodeStream's shortest stream doesn't fit the buffer, and the player plays every chunk of it.
    record = rockstar::Resized(record, static_cast<uint32_t>(blocks.size()));
    const rockstar::StreamPlayer whole(TheGame(), 17, record, blocks);
    XSFLIB_CHECK(whole.Samples().size() == rockstar::kLeastAdpcmChunks * rockstar::kAdpcmChunkSamples);
}

void TestFade()
{
    // A station's fade: 0x28 in the start's frame, then a step in the driver's frame after each frame of the game.
    const rockstar::StreamRecord record = PcmRecord(2 * rockstar::kPcmChunkSamples);
    const std::vector<uint8_t> bytes(record.sector_size, 0x20);
    rockstar::StreamPlayer player(TheGame(), 0, record, bytes, {.fade_step = TheGame().station_fade});
    std::vector<ntr::SoundOutput> out;
    const auto volume = [&]
    {
        return player.Unit().ControlOf(TheGame().channel).volume;
    };

    // The game's next frame comes 1,010,320 clocks after the start, and reaches the channel in the driver's sixth
    // frame. The next comes 2 video frames later, in the driver's 13th.
    player.Run(1, out);
    XSFLIB_CHECK(volume() == 0x28);
    player.Run(6 * ntr::snd::kFrameClocks - 2, out);
    XSFLIB_CHECK(volume() == 0x28);
    player.Run(1, out);
    XSFLIB_CHECK(volume() == 0x50);
    player.Run(7 * ntr::snd::kFrameClocks, out);
    XSFLIB_CHECK(volume() == 0x78);
    player.Run(6 * ntr::snd::kFrameClocks, out);
    XSFLIB_CHECK(volume() == 0x7F);
}

void TestEnhanced()
{
    const rockstar::StreamRecord record = PcmRecord(1002);
    const std::vector<uint8_t> bytes(record.sector_size, 0x20);
    rockstar::StreamPlayer player(TheGame(), 9, record, bytes, {.enhanced = true});
    std::vector<float> out;
    player.Run(kSecond / 4, out);
    XSFLIB_CHECK(!out.empty() && std::ranges::any_of(out, [](float sample) { return sample != 0.0f; }));
}

// A run with the output of the other mode throws before it plays, in either mode.
void TestWrongOutputMode()
{
    const rockstar::StreamRecord record = PcmRecord(1002);
    const std::vector<uint8_t> bytes(record.sector_size, 0x20);
    rockstar::StreamPlayer console(TheGame(), 9, record, bytes);
    rockstar::StreamPlayer enhanced(TheGame(), 9, record, bytes, {.enhanced = true});
    std::vector<ntr::SoundOutput> samples;
    std::vector<float> floats;

    const std::string mixes = ErrorOf<std::logic_error>([&] { enhanced.Run(kSecond / 4, samples); });
    const std::string doesnt_mix = ErrorOf<std::logic_error>([&] { console.Run(kSecond / 4, floats); });

    XSFLIB_CHECK(mixes == "the player mixes in the enhanced mode");
    XSFLIB_CHECK(doesnt_mix == "the player doesn't mix in the enhanced mode");
    XSFLIB_CHECK(samples.empty() && floats.empty());
    XSFLIB_CHECK(console.Clock() == 0 && enhanced.Clock() == 0);
}

void TestKnownBugs()
{
    // A chunk of IMA-ADPCM whose first block starts at 0x7FF8 with the step 32767. The first nibble, 0, passes 0x7FFF:
    // kAdpcmOverflow plays 4095 (high byte 15), and the fix plays 0x7FFF (127).
    const rockstar::StreamRecord record = {.format_tag = 0x11,
                                           .channels = 1,
                                           .rate = 16000,
                                           .bits = 4,
                                           .size = rockstar::kAdpcmChunkBytes,
                                           .sector_size = rockstar::kAdpcmChunkBytes,
                                           .adpcm = true};
    std::vector<uint8_t> bytes(record.size, 0);
    xsflib::StoreLe16(bytes.data(), 0x7FF8);
    bytes[2] = 88;
    const auto second = [&](const rockstar::StreamPlayerOptions& options)
    {
        const rockstar::StreamPlayer player(TheGame(), 21, record, bytes, options);
        return player.Samples()[1];
    };

    XSFLIB_CHECK(second({}) == 15);
    XSFLIB_CHECK(second({.enhanced = true}) == 127);
    XSFLIB_CHECK(second({.enhanced = true, .known_bugs = xsflib::KnownBugSetting::kPlay}) == 15);
    XSFLIB_CHECK(second({.known_bugs = xsflib::KnownBugSetting::kFix}) == 127);

    // The fix of the game's code: one word of the decoder, found by its original word.
    const std::array<ntr::GameWord, 1> original = {{{0x02173A44, 0xC1A0C008}}};
    const std::array<ntr::GameWord, 1> fixed = {{{0x02173A44, 0xC1A0C00E}}};
    const ntr::LoadedCode code = ntdlib::testing::CodeWithWords(original);
    ntr::LoadedCode changed = code;
    changed.bytes[0x02173A44 - changed.address] ^= 1;

    const std::vector<ntr::CodeFix> fixes = rockstar::CodeFixesOf(code);

    XSFLIB_REQUIRE(fixes.size() == 1);
    XSFLIB_CHECK(fixes[0].bug == &rockstar::kAdpcmOverflow && std::ranges::equal(fixes[0].original, original));
    XSFLIB_CHECK(std::ranges::equal(fixes[0].fixed, fixed));
    XSFLIB_CHECK(rockstar::CodeFixesOf(changed).empty());
}

void TestRefusals()
{
    const rockstar::StreamRecord record = PcmRecord(1002);
    const std::vector<uint8_t> bytes(record.sector_size, 0x20);
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>(
                      [&] { rockstar::StreamPlayer(TheGame(), 9, record, bytes, {.start_clock = 1024}); })
                      .empty());
    XSFLIB_CHECK(
        !ErrorOf<std::invalid_argument>([&] { rockstar::StreamPlayer(TheGame(), 9, record, bytes, {.next_frame = 0}); })
             .empty());
    XSFLIB_CHECK(
        !ErrorOf<std::invalid_argument>([&] { rockstar::StreamPlayer(TheGame(), 9, record, bytes, {.level = 0x80}); })
             .empty());
    rockstar::StreamRecord stereo = record;
    stereo.channels = 2;
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { rockstar::StreamPlayer(TheGame(), 9, stereo, bytes); }).empty());
}

} // namespace

int main()
{
    TestRows();
    TestStations();
    TestChannelSettings();
    TestRefills();
    TestOneShotSamples();
    TestOneShotRefills();
    TestOnce();
    TestAdpcmLength();
    TestFade();
    TestEnhanced();
    TestWrongOutputMode();
    TestKnownBugs();
    TestRefusals();

    return xsflib::testing::Summary("the game's row, the stream player and its known bugs");
}
