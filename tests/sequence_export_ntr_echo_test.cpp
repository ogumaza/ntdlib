// SPDX-License-Identifier: MIT

// Tests of the reverb time of the DS's capture reverb (ntdlib/sequence_export/ntr/echo_time.h). Channels 1 and 3 play
// each half of the buffer half a buffer after the captures record it, at the channels' volume over 128. The echo
// therefore repeats every half buffer, each repeat that factor of the one before, and its reverb time is the time of a
// fall of 60 dB.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "xsflib/testing/check.h"

#include "ntdlib/ntr/archive_player.h"
#include "ntdlib/ntr/main_memory.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/snd/unit_driver.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/sequence_export/ntr/echo_time.h"
#include "ntdlib/sequence_export/steps/reverb_times.h"

using xsflib::testing::Check;

namespace
{

namespace snd = ntdlib::ntr::snd;

using ntdlib::ntr::Reverb;
using ntdlib::sequence_export::ntr::EchoTime;

// A game's echo in melonDS 1.1, run as a black box: the spacing of the repeats in the output, and the fall from each
// repeat to the next. Each run plays the game's code, with the reverb that the game starts.
struct MelonRun
{
    const char* what;
    Reverb reverb;
    double spacing_ms;
    double fall_db;
};

// Pokémon Platinum (USA, rev 1): SEQ_TITLE00 patched to single notes of its first program. The game calls
// NNS_SndCaptureStartReverb (0x020B8ED0) with 0x1000 bytes at 16,000 Hz and volume 30. The ending's volume of 15 was
// written over the call's argument. Pokémon Mystery Dungeon: Blue Rescue Team (USA): SND_BGM_M_SYS_TITLE_01 patched to
// single notes, 0x900 bytes at 16,000 Hz and volume 45 (0x0206EFE8). Super Princess Peach (USA): the reverb routine
// 0x020C8AF4 called with each level at the first call of the play routine 0x020C8F88, then set A's sound 22, one note
// of program 21. Its buffer is two halves of 1,536 words at a timer of 1,024. The spacings are the peaks of the
// autocorrelation of each run's output after the direct note.
constexpr MelonRun kMelonRuns[] = {
    {"Pokémon Platinum's titles", {.size = 0x1000, .sample_rate = 16000, .volume = 30}, 63.93, 12.6},
    {"Pokémon Platinum's ending", {.size = 0x1000, .sample_rate = 16000, .volume = 15}, 63.93, 18.5},
    {"Blue Rescue Team", {.size = 0x900, .sample_rate = 16000, .volume = 45}, 36.02, 9.0},
    {"Super Princess Peach at 40", {.size = 0x3000, .sample_rate = 16364, .volume = 40}, 186.83, 10.15},
    {"Super Princess Peach at 30", {.size = 0x3000, .sample_rate = 16364, .volume = 30}, 186.62, 12.62},
    {"Super Princess Peach at 20", {.size = 0x3000, .sample_rate = 16364, .volume = 20}, 187.30, 16.11},
    {"Super Princess Peach at 10", {.size = 0x3000, .sample_rate = 16364, .volume = 10}, 187.31, 22.13},
    {"Super Princess Peach at 8", {.size = 0x3000, .sample_rate = 16364, .volume = 8}, 184.65, 24.11},
};

// The steps of General MIDI 2's Reverb Time between two times: 40 ln of their ratio.
double StepsApart(double a, double b)
{
    return std::abs(40.0 * std::log(a / b));
}

// Each time is within 2 steps of the time of the game's echo in melonDS.
void TestMelonRuns()
{
    for (const MelonRun& run : kMelonRuns)
    {
        const std::optional<double> time = EchoTime(run.reverb);
        const double melon = run.spacing_ms / 1000.0 * 60.0 / run.fall_db;
        Check(time && StepsApart(*time, melon) <= 2.0, std::string(run.what) + ": " +
                                                           (time ? std::to_string(*time) : "none") + " s, melonDS " +
                                                           std::to_string(melon) + " s");
    }
}

// The echo's delay is a half buffer at the channels' timer, and its gain the volume over 128. Super Princess Peach's
// timer of 1,024 gives 3,072 samples in 187.7 ms. A volume of 127 plays at 128/128.
void TestEcho()
{
    const std::optional<ntdlib::ntr::ReverbEcho> peach =
        ntdlib::ntr::EchoOf({.size = 0x3000, .sample_rate = 16364, .volume = 10});
    Check(peach && std::abs(peach->delay - 3072.0 * 1024 / 0xFFB0FF) < 1e-12 && peach->gain == 10.0 / 128,
          "Super Princess Peach's echo");

    const std::optional<ntdlib::ntr::ReverbEcho> pcm8 =
        ntdlib::ntr::EchoOf({.size = 0x3000, .pcm8 = true, .sample_rate = 16364, .volume = 127});
    Check(pcm8 && std::abs(pcm8->delay - 6144.0 * 1024 / 0xFFB0FF) < 1e-12 && pcm8->gain == 1.0,
          "a buffer of PCM8 holds a sample in each byte, and 127 plays at 128/128");
}

// The approximation of an echo that the console rounds to 8 bits comes only with a time and a note that sends to it.
void TestEightBitTail()
{
    namespace steps = ntdlib::sequence_export::steps;
    std::map<std::string, uint32_t> approximations;
    steps::AddEightBitTail(approximations, "the echo", true, {.sum = 0, .notes = 0});
    steps::AddEightBitTail(approximations, "the echo", false, {.sum = 40, .notes = 1});
    const bool none = approximations.empty();
    steps::AddEightBitTail(approximations, "the echo", true, {.sum = 120, .notes = 3});

    Check(none && approximations.size() == 1 && approximations[steps::EightBitTail("the echo")] == 3,
          "the 8-bit approximation counts the notes that send to a timed echo");
}

// A reverb without a volume, whose repeats don't fall, or without a buffer of whole words, or without a rate, has no
// time.
void TestNoTime()
{
    Check(!EchoTime({.size = 0x1000, .sample_rate = 16000, .volume = 0}), "no time at volume 0");
    Check(!EchoTime({.size = 0x1000, .sample_rate = 16000, .volume = 127}), "no time at volume 127");
    Check(!EchoTime({.size = 0x1004, .sample_rate = 16000, .volume = 30}), "no time for halves that aren't words");
    Check(!EchoTime({.size = 0x1000, .sample_rate = 0, .volume = 30}), "no time without a rate");
}

// The input's wave and the reverb's buffer, as the model check plays them.
constexpr uint32_t kInputWave = ntdlib::ntr::kMainMemory + 0x1000;
constexpr uint32_t kEchoBuffer = ntdlib::ntr::kMainMemory + 0x2000;
constexpr int kPlayOnce = 2;
constexpr int kCentre = 64;
constexpr int kFullVolume = 127;

// The passes that the check compares.
constexpr int kComparedPasses = 4;

// The samples of the two halves of `reverb`'s buffer, the left half and then the right, once the input has been
// captured and after each of kComparedPasses passes more. A pass is the echo's delay (EchoOf). The input is a wave of
// PCM16 that changes with each sample. It plays once at the centre, at the reverb's timer, for half a pass. The other
// half of each pass stays silent, so the input reaches each place in the buffer once, and the passes after it repeat
// it.
std::vector<std::vector<int32_t>> PassesOf(const Reverb& reverb)
{
    snd::UnitDriver system;
    system.Start();
    std::span<uint8_t> memory = system.Memory();

    const ntdlib::ntr::ReverbEcho echo = *ntdlib::ntr::EchoOf(reverb);
    const uint32_t samples = reverb.size / 2 / (reverb.pcm8 ? 1 : 2);
    const uint32_t input_samples = samples / 2;
    const auto pass = static_cast<uint64_t>(std::llround(echo.delay * ntdlib::ntr::kSystemClockHz / 2));
    const std::size_t input = kInputWave - ntdlib::ntr::kMainMemory;
    for (uint32_t i = 0; i < input_samples; i++)
    {
        const auto value = static_cast<int16_t>(static_cast<int32_t>((i * 7919) % 60001) - 30000);
        memory[input + i * 2] = static_cast<uint8_t>(value & 0xFF);
        memory[input + i * 2 + 1] = static_cast<uint8_t>((value >> 8) & 0xFF);
    }

    // The delay is a half of the buffer at the timer that ReverbCommands writes for channels 1 and 3.
    const snd::CommandList start_reverb = ntdlib::ntr::ReverbCommands(reverb, kEchoBuffer);
    int timer = 0;
    for (const snd::Command& command : start_reverb)
    {
        if (command.id == snd::CommandId::kSetUpPcmChannel)
        {
            timer = snd::ReadPcmChannelSetup(command).timer;
            Check(pass == static_cast<uint64_t>(samples) * static_cast<uint64_t>(timer),
                  std::to_string(reverb.sample_rate) + " Hz, " + std::to_string(reverb.size) +
                      " bytes: the delay is a half at the timer that ReverbCommands writes");
        }
    }
    system.SoundDriver().Frame(true, std::span(&start_reverb, 1));
    system.Unit().Run(snd::kFrameClocks / 2);

    const snd::CommandList start_input = {
        snd::CommandOf(snd::PcmChannelSetup{.channel = 0,
                                            .data = kInputWave,
                                            .format = 1,
                                            .loop = kPlayOnce,
                                            .loop_length = static_cast<int>(input_samples / 2),
                                            .volume = kFullVolume,
                                            .timer = timer,
                                            .pan = kCentre}),
        {snd::CommandId::kStartTimer, {1, 0, 0, 0}}};
    system.SoundDriver().Frame(true, std::span(&start_input, 1));

    // Three quarters of a pass on, the input has ended, and the places that it reached aren't yet written again.
    system.Unit().Run(pass * 3 / 4);

    std::vector<std::vector<int32_t>> passes;
    for (int p = 0; p <= kComparedPasses; p++)
    {
        std::vector<int32_t>& buffer = passes.emplace_back();
        const std::size_t start = kEchoBuffer - ntdlib::ntr::kMainMemory;
        for (uint32_t i = 0; i < samples * 2; i++)
        {
            if (reverb.pcm8)
            {
                buffer.push_back(static_cast<int8_t>(memory[start + i]));
            }
            else
            {
                buffer.push_back(static_cast<int16_t>(memory[start + i * 2] | memory[start + i * 2 + 1] << 8));
            }
        }
        system.Unit().Run(pass);
    }

    return passes;
}

// How one half of a pass repeats the half before it: the shift of the samples, and the samples that the factor misses
// by more than one point at that shift.
struct HalfMatch
{
    int shift = 0;
    int misses = 0;
    bool shows_shift = false; // a repeat of the half before has a sample of more than one point
};

// The farthest shift that MatchHalf tries.
constexpr int kFarthestShift = 8;

// Matches the half of `samples` samples at `start` of `pass` against the half before at `factor` over 128: each sample
// against the one `shift` places earlier in its loop. Gives the shift with the fewest misses, the smallest on a tie.
HalfMatch MatchHalf(const std::vector<int32_t>& pass, const std::vector<int32_t>& before, std::size_t start,
                    std::size_t samples, int32_t factor)
{
    HalfMatch best{.misses = static_cast<int>(samples) + 1};
    bool shows_shift = false;
    for (std::size_t i = 0; i < samples; i++)
    {
        shows_shift = shows_shift || std::abs(before[start + i] * factor / 128.0) > 1.0;
    }

    for (int distance = 0; distance <= kFarthestShift; distance++)
    {
        for (const int shift : {distance, -distance})
        {
            int misses = 0;
            for (std::size_t i = 0; i < samples; i++)
            {
                const auto n = static_cast<std::ptrdiff_t>(samples);
                const std::ptrdiff_t from = ((static_cast<std::ptrdiff_t>(i) - shift) % n + n) % n;
                const double expected = before[start + static_cast<std::size_t>(from)] * factor / 128.0;
                misses += std::abs(pass[start + i] - expected) > 1.0 ? 1 : 0;
            }
            if (misses < best.misses)
            {
                best = {.shift = shift, .misses = misses};
            }
        }
    }

    best.shows_shift = shows_shift;

    return best;
}

// GBATEK's start delay of a PCM channel: its first sample comes 3 timer periods after its start. No document says
// when a capture first writes. The range rests on two assumptions. A capture writes from its first timer overflow. A
// capture starts no later than its channel. Channels 1 and 3 and their captures start together. A repeat then lands
// from 0 to 2 samples further on in the buffer than the sample that it was read from.
constexpr int kMostShift = 3 - 1;

// The model check: the console's mode of the sound unit, with the SDK's driver and NNS_SndCaptureStartReverb's
// commands, repeats each sample of the buffer on each pass at the echo's gain (EchoOf), to one point of the buffer's
// format. It covers every volume, PCM16 and PCM8, four rates and two sizes. Every half that a pass can show a shift in
// keeps one shift, from 0 to kMostShift. At the lowest volumes of PCM8, a repeat rounds to 0 and shows none.
void TestModel()
{
    int failures = 0;
    for (const int rate : {8000, 16000, 16364, 32000})
    {
        for (const uint32_t size : {0x100u, 0x400u})
        {
            for (const bool pcm8 : {false, true})
            {
                for (int volume = 1; volume <= 127 && failures < 5; volume++)
                {
                    const Reverb reverb{.size = size, .pcm8 = pcm8, .sample_rate = rate, .volume = volume};
                    const std::vector<std::vector<int32_t>> passes = PassesOf(reverb);
                    const auto factor = static_cast<int32_t>(std::lround(ntdlib::ntr::EchoOf(reverb)->gain * 128));
                    const std::size_t samples = passes[0].size() / 2;
                    const auto heard = static_cast<std::size_t>(
                        std::ranges::count_if(passes[0], [](int32_t sample) { return sample != 0; }));

                    std::string shifts;
                    int most_misses = 0;
                    std::optional<int> shift;
                    bool one_shift = true;
                    for (std::size_t p = 1; p < passes.size(); p++)
                    {
                        for (const std::size_t start : {std::size_t{0}, samples})
                        {
                            const HalfMatch match = MatchHalf(passes[p], passes[p - 1], start, samples, factor);
                            if (match.shows_shift)
                            {
                                one_shift = one_shift && (!shift || *shift == match.shift);
                                shift = match.shift;
                            }
                            most_misses = std::max(most_misses, match.misses);
                            shifts += " " + std::to_string(match.shift) + "/" + std::to_string(match.misses);
                        }
                    }

                    const bool ok = one_shift && (!shift || (*shift >= 0 && *shift <= kMostShift)) &&
                                    most_misses == 0 && heard >= samples / 2;
                    const std::string what = std::to_string(rate) + " Hz, " + std::to_string(size) + " bytes, " +
                                             (pcm8 ? "PCM8" : "PCM16") + ", volume " + std::to_string(volume);
                    Check(ok, what + ": each pass repeats the last at the volume's factor; shift/misses" + shifts +
                                  ", " + std::to_string(heard) + " samples heard");
                    failures += ok ? 0 : 1;
                }
            }
        }
    }
}

} // namespace

int main()
{
    TestMelonRuns();
    TestEcho();
    TestNoTime();
    TestEightBitTail();
    TestModel();

    return xsflib::testing::Summary("sequence_export_ntr_echo");
}
