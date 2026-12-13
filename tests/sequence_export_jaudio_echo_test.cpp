// SPDX-License-Identifier: MIT

// Tests of the echo in a JAudio game's FX lines (jaudio/echo.h).
//
// A line of one tap that plays d seconds late at a gain of g repeats at g each d seconds. It falls by 60 dB in
// d * 60 / (-20 * log10(g)) seconds. The sends come from JASystem's mixer configurations. The times of whole games come
// from their code: the game's library plays one note in the CPU emulator with its send and without it, and the
// difference of the two outputs is measured.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "seqlib/midi/reverb.h"
#include "xsflib/testing/check.h"

#include "jaudio_fx_lines.h"
#include "ntdlib/jaudio/fx_lines.h"
#include "ntdlib/jaudio/mix_configs.h"
#include "ntdlib/sequence_export/jaudio/echo.h"
#include "ntdlib/sequence_export/jaudio/envelope.h"
#include "ntdlib/sequence_export/jaudio/game.h"

namespace
{

using namespace ntdlib::sequence_export::jaudio;
using xsflib::testing::Check;

constexpr float kHalf = 0.70710678f; // a step of the pan at the centre

// The sends of a voice with the default mixers, and on the auto mixer.
constexpr FxSends kDefaultSends = {kHalf, kHalf, 0.0f, 0.0f};
constexpr FxSends kAutoSends = {0.0f, 0.0f, kHalf, kHalf};

// Lines 0 and 1 of one tap, at `gain` after the line's `subframes` and no other. Line 0 goes to the left side, line 1
// to the right side.
GameFxLines OneTap(uint16_t subframes, int16_t gain, uint16_t level = 0x4000)
{
    GameFxLines fx;
    for (std::size_t line = 0; line < 2; line++)
    {
        fx.lines[line] = {.flags = 1,
                          .subframes = subframes,
                          .buses = {line == 0 ? ntdlib::jaudio::kLeftBus : ntdlib::jaudio::kRightBus},
                          .levels = {level},
                          .filter = {0, 0, 0, 0, 0, 0, gain, 0}};
    }

    return fx;
}

// The seconds in which repeats of `gain` each `delay` seconds fall by 60 dB.
double FallTime(double delay, double gain)
{
    return delay * 60.0 / (-20.0 * std::log10(gain));
}

void CheckSends(const FxSends& sends, const FxSends& expected, const std::string& what)
{
    bool same = true;
    std::string found;
    for (std::size_t line = 0; line < sends.size(); line++)
    {
        same = same && std::abs(sends[line] - expected[line]) < 1e-5f;
        found += " " + std::to_string(sends[line]);
    }
    Check(same, what + ":" + found);
}

void TestEchoLine()
{
    // Pikmin 2's lines 0 and 1. Their filter's largest gain is at 0 Hz: 0x34e + 0x34e + 0x126b + 0x2097 + 0x346d
    // - 0x1000 is 24075. Each line goes to a side at 0x1000/32768 and to the surround matrix's left rear bus. The
    // matrix adds that bus to a side at up to 0x6784/32768.
    const EchoLine pikmin2 = EchoLineOf(jaudio_fx_lines::Pikmin2(), 0.25f);
    Check(pikmin2.delay == 48 && pikmin2.feedback == 24075 / 32768.0f &&
              pikmin2.volume == 0.125f * (1.0f + 2.0f * 0x6784 / 32768.0f) && pikmin2.voice_level == 0.25f,
          "Pikmin 2's echo is FX lines 0 and 1 of the start-up scene");

    // A game whose lines come from a file gets the echo with them, where the voice level is known.
    GameRules rules;
    SetFxLines(rules, jaudio_fx_lines::Pikmin2());
    Check(rules.fx_lines && !rules.echo, "the echo is unknown without the voice level");
    rules.voice_level = 0.25f;
    SetFxLines(rules, OneTap(10, 0x2000));
    Check(rules.fx_lines->lines[0].subframes == 10 && rules.echo && rules.echo->delay == 10 &&
              rules.echo->feedback == 0.25f && rules.echo->voice_level == 0.25f,
          "the echo follows the lines of the file");

    // The largest gain of two taps of opposite signs, one sample apart, is at half the rate: the sum of their sizes.
    GameFxLines opposite = OneTap(10, 0x2000);
    for (std::size_t line = 0; line < 2; line++)
    {
        opposite.lines[line].filter[5] = -0x1000;
    }
    Check(std::abs(EchoLineOf(opposite, 1.0f).feedback - 0x3000 / 32768.0f) < 1e-6f,
          "the feedback is the filter's largest gain over the frequencies");

    // 100 sub-frames at 48 kHz are 66.7 of those at the GameCube's rate.
    GameFxLines fast = OneTap(100, 0x2000);
    fast.rate = 48000.0;
    Check(EchoLineOf(fast, 1.0f).delay == 67, "the delay is in sub-frames of the GameCube's rate");
    Check(EchoLineOf(OneTap(10, 0x2000), 1.0f).volume == 0.5f, "one line goes to each side");

    // A line that feeds another line plays no more of it.
    GameFxLines feeding = OneTap(10, 0x2000);
    feeding.lines[0].buses[1] = ntdlib::jaudio::kFxLineBuses[1];
    feeding.lines[0].levels[1] = 0x7000;
    Check(EchoLineOf(feeding, 1.0f).volume == 0.5f, "a feed into another line is left out");

    // Lines 2 and 3 have no part in the echo.
    GameFxLines only_dolby;
    only_dolby.lines[2] = OneTap(10, 0x2000).lines[0];
    Check(EchoLineOf(only_dolby, 1.0f).volume == 0.0f, "the echo is lines 0 and 1");
}

void TestSends()
{
    using ntdlib::jaudio::MixConfigs;

    CheckSends(FxSendsOf(ntdlib::jaudio::kDefaultMixConfigs), kDefaultSends, "the default mixers");
    CheckSends(FxSendsOf(MixConfigs{0xffff, 0x210, 0x352, 0x412, 0, 0}), kAutoSends, "the auto mixer");
    CheckSends(FxSendsOf(MixConfigs{0x150, 0x210, 0x420, 0xffff, 0, 0}), {0.0f, 1.0f, 0.0f, 0.0f},
               "only mixer 0 switches to the auto mixer");
    CheckSends(FxSendsOf(MixConfigs{0x157, 0x217, 0x520, 0, 0x830, 0}), {0.0f, 0.0f, 1.0f, 0.0f},
               "a full send to line 2");
    CheckSends(FxSendsOf(MixConfigs{0x150, 0x210, 0x830, 0x910, 0x720, 0x220}), {}, "mixers that feed no line");
    CheckSends(FxSendsOf(MixConfigs{0x350, 0x410, 0x500, 0x632, 0, 0}), {}, "mixers without the effect send");
    CheckSends(FxSendsOf(MixConfigs{0x320, 0x320, 0x420, 0x524, 0x626, 0x602}), {1.0f, 1.0f, 1.0f, 1.0f},
               "two mixers into a line add up to a full send at most");
    CheckSends(FxSendsOf(MixConfigs{0x321, 0x321, 0x421, 0, 0, 0}), {1.0f, kHalf, 0.0f, 0.0f},
               "two halves into a line add up");
    CheckSends(FxSendsOf(MixConfigs{0x322, 0x412, 0x525, 0x623, 0, 0}), {1.0f, kHalf, kHalf, 0.0f},
               "each nibble scales the send");
}

void TestNames()
{
    Check(FxSendsName(kDefaultSends) == "FX lines 0 and 1", "two lines");
    Check(FxSendsName({0.0f, 0.0f, 1.0f, 0.0f}) == "FX line 2", "one line");
    Check(FxSendsName({1.0f, 0.0f, 0.1f, 1.0f}) == "FX lines 0, 2 and 3", "three lines");
}

void TestResponses()
{
    FxResponses responses(OneTap(64, 0x3fff));
    const FxResponse both = responses.Of(kDefaultSends);
    const double expected = FallTime(64 * 80 / kGameDspRate, 0x3fff / 32768.0);
    Check(!both.silent && both.time && std::abs(*both.time / expected - 1.0) < 0.01,
          "the lines fall as their repeats do: " + std::to_string(both.time.value_or(0)));
    Check(responses.Of(kDefaultSends).time == both.time, "a second call returns the same response");
    const FxResponse dolby = responses.Of(kAutoSends);
    Check(dolby.silent && !dolby.time, "lines 2 and 3 are off");

    GameFxLines muted = OneTap(64, 0x3fff, 0);
    muted.lines[2] = OneTap(64, 0x3fff).lines[0];
    FxResponses mixed(muted);
    Check(mixed.Of(kDefaultSends).silent, "lines without a level are silent");
    Check(!mixed.Of(kAutoSends).silent && mixed.Of(kAutoSends).time, "one side is heard on its own");

    // The delay is in samples of the game's rate.
    GameFxLines fast = OneTap(96, 0x3fff);
    fast.rate = 48000.0;
    const FxResponse scaled = FxResponses(fast).Of(kDefaultSends);
    const double scaled_time = FallTime(96 * 80 / 48000.0, 0x3fff / 32768.0);
    Check(scaled.time && std::abs(*scaled.time / scaled_time - 1.0) < 0.01,
          "a game's rate sets the time: " + std::to_string(scaled.time.value_or(0)));

    // A line of the greatest length that a game's buffer gives.
    const FxResponse longest = FxResponses(OneTap(128, 0x4000)).Of(kDefaultSends);
    const double longest_time = FallTime(128 * 80 / kGameDspRate, 0.5);
    Check(longest.time && std::abs(*longest.time / longest_time - 1.0) < 0.01, "the longest delay");
}

// Converters of several pieces ask for the responses at the same time.
void TestThreads()
{
    FxResponses responses(OneTap(8, 0x2000));
    std::array<std::optional<double>, 8> times;
    std::vector<std::thread> threads;
    for (std::size_t i = 0; i < times.size(); i++)
    {
        threads.emplace_back([&responses, &times, i]
                             { times[i] = responses.Of(i % 2 ? kDefaultSends : kAutoSends).time; });
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    for (std::size_t i = 0; i < times.size(); i++)
    {
        Check(times[i].has_value() == (i % 2 == 1) && times[i] == times[i % 2], "each thread gets the same response");
    }
}

// The times of games, against those of their code (see the top of the file). Two steps of Reverb Time are 5 %.
void TestGames()
{
    const auto check = [](const std::string& game, const GameFxLines& fx, const FxSends& sends, double game_time)
    {
        const std::optional<double> time = FxResponses(fx).Of(sends).time;
        const int value = time ? seqlib::midi::ReverbTimeValue(*time) : -1;
        Check(std::abs(value - seqlib::midi::ReverbTimeValue(game_time)) <= 2,
              game + ": " + std::to_string(time.value_or(0)) + " s, the game " + std::to_string(game_time) + " s");
    };
    const auto rules = [](const std::string& sha1)
    {
        return RulesOf(sha1).fx_lines.value();
    };

    check("Four Swords Adventures", rules("8c55097f2cc9f5800fd8ab96da4e3b09727e0a39"), kDefaultSends, 1.643);
    const GameFxLines pikmin = rules("9ae6b40b8e9eacfda6ed0b5d59ff1e680373a018");
    check("Pikmin, line 2", pikmin, {0.0f, 0.0f, 1.0f, 0.0f}, 0.800);
    check("Pikmin, line 0", pikmin, {1.0f, 0.0f, 0.0f, 0.0f}, 1.878);
    const GameFxLines jungle_beat = rules("8cf5a451fc0533f8922e4cd0b922029a4d1f5129");
    check("Donkey Kong Jungle Beat", jungle_beat, kDefaultSends, 2.325);
    check("Donkey Kong Jungle Beat, the auto mixer", jungle_beat, kAutoSends, 2.325);
    check("Pikmin 2", jaudio_fx_lines::Pikmin2(), kDefaultSends, 2.678);
    check("Pikmin 2, the auto mixer", jaudio_fx_lines::Pikmin2(), kAutoSends, 2.408);

    // The Wind Waker's lines 0 and 1, and Luigi's Mansion's. Their line 2 differs.
    GameFxLines wind_waker = OneTap(32, 0x3fff, 0x2000);
    wind_waker.lines[2] = OneTap(56, 0x5800).lines[0];
    wind_waker.lines[3] = OneTap(56, 0x5800).lines[1];
    check("The Wind Waker", wind_waker, kDefaultSends, 0.794);
    check("The Wind Waker, the auto mixer", wind_waker, kAutoSends, 2.570);
    GameFxLines mansion = OneTap(32, 0x3fff, 0x2000);
    mansion.lines[2] = {.flags = 1,
                        .subframes = 24,
                        .buses = {ntdlib::jaudio::kFxLineSends[10], ntdlib::jaudio::kSurroundBus},
                        .levels = {0x4000, 0x4000},
                        .filter = {0, 0, 0, 0, 0, 0, 0x4fff, 0}};
    check("Luigi's Mansion", mansion, kDefaultSends, 0.782);
    check("Luigi's Mansion, line 2", mansion, {0.0f, 0.0f, 1.0f, 0.0f}, 0.876);

    // The Wii's games. Each line of Galaxy 2 also feeds the other line of its pair.
    check("Super Mario Galaxy", rules("01611ea8ef87b9a6fcec990ec7c9accfb7c00720"), kDefaultSends, 2.328);
    const GameFxLines galaxy2 = rules("037ac96ba485f943bdabef4e18b579df9a985f99");
    check("Super Mario Galaxy 2", galaxy2, kDefaultSends, 1.374);
    check("Super Mario Galaxy 2, the auto mixer", galaxy2, kAutoSends, 1.679);
    check("Super Mario Galaxy 2, lines 2 and 3", galaxy2, {0.0f, 0.0f, 1.0f, 1.0f}, 1.662);
    check("Twilight Princess", rules("f3e93983847ccbb9d801ad047faea0182ab466cc"), kDefaultSends, 1.579);
    const GameFxLines new_play_control = rules("9f42f65be7f7159faa14b003524476d624e1227f");
    check("New Play Control! Pikmin, line 0", new_play_control, kDefaultSends, 1.871);
    check("New Play Control! Pikmin, lines 2 and 3", new_play_control, {0.0f, 0.0f, 1.0f, 1.0f}, 0.797);
    check("New Play Control! Pikmin, line 2", new_play_control, {0.0f, 0.0f, 1.0f, 0.0f}, 0.797);

    const GameFxLines double_dash = rules("a90e5f2b804e154a043f8b89e0bd9d33f4798a99");
    Check(FxResponses(double_dash).Of(kAutoSends).silent && !FxResponses(double_dash).Of(kDefaultSends).silent,
          "Double Dash's lines 2 and 3 have no level");

    // The Wind Waker HD, USA and Japanese releases. The game plays the default mixers' sends silent. Its lines 0 and 1
    // fell 60 dB in 2.561 s in a run of its mixer, with a sample written into a line after start-up.
    for (const std::string sha1 :
         {"c66c0103a5c7c1292b5fc6c3371ed1458035cde7", "aa3077a9dafc178e46b80b4e5d975550cb28c517"})
    {
        const GameFxLines wind_waker_hd = rules(sha1);
        Check(FxResponses(wind_waker_hd).Of(kDefaultSends).silent,
              "The Wind Waker HD's default mixers send to no line");
        check("The Wind Waker HD, the auto mixer", wind_waker_hd, kAutoSends, 2.561);
    }
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("sequence_export_jaudio_echo",
                                    []
                                    {
                                        TestEchoLine();
                                        TestSends();
                                        TestNames();
                                        TestResponses();
                                        TestThreads();
                                        TestGames();
                                    });
}
