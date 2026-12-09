// SPDX-License-Identifier: MIT

// Tests of the DSE conversion of the revolution build, SSD on the Wii (ntdlib/sequence_export/dse): the waves in DSP
// ADPCM with their headers, the tuning on AX, the pans and levels of SSD's table of mix levels, the sends to bus A, the
// voices that AX ends, the warnings of notes that play nothing, and the front end of the Wii titles. The expected
// values follow from the decoding of DSP ADPCM and from SSD's arithmetic of a voice on AX, as the driver's model gives
// it (ntdlib/dse/driver.h): SSD's table gives 16,000 Hz, 32,000 Hz and 64,000 Hz at keys 48, 60 and 72, and its table
// of mix levels moves each side linearly from full level to 23,239/32,768 at pan 64.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <regex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/known_bugs.h"
#include "xsflib/testing/check.h"
#include "xsflib/testing/temp_folder.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/dse/player.h"
#include "ntdlib/rvl/snd/ssd_setups.h"
#include "ntdlib/sequence_export/dse/convert.h"
#include "ntdlib/sequence_export/dse/game_input.h"
#include "ntdlib/sequence_export/dse/instruments.h"
#include "ntdlib/sequence_export/dse/performance.h"
#include "ntdlib/sequence_export/dse/sequence_input.h"
#include "ntdlib/sequence_export/frame.h"
#include "ntdlib/sequence_export/linear_pan.h"
#include "ntdlib/testing/dse_song_files.h"
#include "ntdlib/wave/adpcm.h"
#include "sequence_export_dse_cases.h"

namespace
{

using namespace sequence_export_dse_cases;
using ntdlib::dse::Build;
using ntdlib::dse::ByteOrder;
using ntdlib::wave::DspAdpcmNibbleAddress;

constexpr Build kRevolution = Build::kRevolution;
constexpr int kAxTick = ntdlib::dse::Driver::kRevolutionTickMicroseconds;

// Predictor 0 gives each sample its nibble shifted by the scale. Predictor 1 adds the nibble to the sample before it.
constexpr std::array<int16_t, 16> kCoefs = {0, 0, 2048, 0};

// `count` frames of DSP ADPCM, each of the predictor and scale `pred_scale` and 7 bytes of `byte`.
Bytes Frames(int count, uint8_t pred_scale, uint8_t byte)
{
    Bytes frames;
    for (int i = 0; i < count; i++)
    {
        frames.push_back(pred_scale);
        frames.insert(frames.end(), 7, byte);
    }

    return frames;
}

// Wave 0: a one-shot of 20 samples from a history of 100. Predictor 1 and nibbles of 1 give 101 to 114 in the first
// frame. Predictor 0 and nibbles of 3 give 3 in the second.
files::DspWave ShortWave()
{
    return {.samples = 20,
            .end = DspAdpcmNibbleAddress(19u),
            .coefs = kCoefs,
            .pred_scale = 0x10,
            .hist1 = 100,
            .frames = files::Join({Frames(1, 0x10, 0x11), Frames(1, 0x00, 0x33)})};
}

// Wave 1: a header of 30 samples, with a loop from sample 16 to sample 27. The first pass gives 101 to 128. Each repeat
// starts from the loop's state, a history of 0, and gives 1 to 12.
files::DspWave LoopWave()
{
    return {.samples = 30,
            .loops = true,
            .loop_start = DspAdpcmNibbleAddress(16u),
            .end = DspAdpcmNibbleAddress(27u),
            .coefs = kCoefs,
            .pred_scale = 0x10,
            .hist1 = 100,
            .loop_pred_scale = 0x10,
            .frames = Frames(3, 0x10, 0x11)};
}

// Waves 2 and 3: 1,400 samples of 7 at 32,000 Hz, 43.75 ms at key 60. Wave 2 is a one-shot, and wave 3 loops over the
// whole wave. Each repeat gives the first pass again.
files::DspWave LongWave(bool loops)
{
    return {.samples = 1400,
            .loops = loops,
            .loop_start = DspAdpcmNibbleAddress(0u),
            .end = DspAdpcmNibbleAddress(1399u),
            .coefs = kCoefs,
            .frames = Frames(100, 0x00, 0x77)};
}

// The Wii's bank of the song's id with waves 0 to 3. Program 0 plays wave 2, program 1 wave 3, and program 2 wave 3 at
// pan 0x20.
Bytes WiiBank()
{
    constexpr ByteOrder kBig = ByteOrder::kBig;
    return files::WiiBankFile(files::kBankId, {ShortWave(), LoopWave(), LongWave(false), LongWave(true)},
                              {{0, files::Program(0, 0x7F, {}, {{.wave = 2}}, kBig)},
                               {1, files::Program(1, 0x7F, {}, {{.wave = 3}}, kBig)},
                               {2, files::Program(2, 0x7F, {}, {{.wave = 3, .pan = 0x20}}, kBig)}});
}

// A conductor at 120 BPM that waits 96 ticks, and a track that plays key 60 of `program` for 96 ticks at the channel's
// pan `pan` with a send of 0x50 to bus A.
std::vector<Bytes> WiiTracks(uint8_t program, uint8_t pan = 0x40)
{
    return {files::Join({{0, 0, 0, 0, 0xA4, 0x78, 0x92, 0x60, 0x98}}),
            files::Join({{1, 1, 0, 0},
                         {0xA9, 0x7F, 0xAA, 0x00, 0xAC, program, 0xE0, 0x7F, 0xE8, pan, 0xCB, 0x00, 0x50, 0xA0, 0x05},
                         files::Note(0x7F, 0, 0, 0x60, 1),
                         {0x92, 0x60, 0x98}})};
}

// A big-endian song of WiiTracks and the Wii's bank, read.
struct WiiFiles
{
    explicit WiiFiles(uint8_t program, uint8_t pan = 0x40)
        : song(ntdlib::dse::Song::Parse(files::SongFile(WiiTracks(program, pan), ByteOrder::kBig))),
          bank(ntdlib::dse::WaveBank::Parse(WiiBank()))
    {
    }

    SequenceFiles Get() const
    {
        return {.song = &song, .banks = {&bank}};
    }

    ntdlib::dse::Song song;
    ntdlib::dse::WaveBank bank;
};

// The cents above `sample_rate` at which AX plays a voice at `pitch`: 32,000 Hz times the ratio of SSD's frequency.
double AxCents(uint16_t pitch, uint32_t sample_rate)
{
    const uint32_t ratio = ntdlib::dse::RevolutionRatio(ntdlib::dse::RevolutionFrequency(pitch));
    return 1200.0 * std::log2(32000.0 * ratio / 65536.0 / sample_rate);
}

// A bank of the Wii holds its waves in DSP ADPCM, each after its header. A one-shot wave decodes from the header's
// history and ends at its last sample. A loop runs from the address of its start to the address of the header's end,
// and a repeat that differs from the first pass plays from the loop's state after the first pass. Samples that end
// inside a wave play as zeros, with a warning.
void TestDspWaves()
{
    const ntdlib::dse::WaveBank bank = ntdlib::dse::WaveBank::Parse(WiiBank());
    Check(bank.byte_order == ByteOrder::kBig && bank.wave_coding == ntdlib::dse::WaveCoding::kDspAdpcm &&
              bank.waves.size() == 4,
          "the Wii's bank reads, in DSP ADPCM");

    const SequenceFiles bank_files = {.banks = {&bank}};
    BankSet set(bank_files);
    std::vector<int16_t> one_shot;
    for (int16_t s = 101; s <= 114; s++)
    {
        one_shot.push_back(s);
    }
    one_shot.insert(one_shot.end(), 6, 3);
    const Pcm* short_wave = set.Wave(files::kBankId, 0);
    Check(short_wave != nullptr && short_wave->channels.size() == 1 && short_wave->channels[0] == one_shot &&
              !short_wave->loop && short_wave->sample_rate == 32000,
          "a one-shot wave decodes from the header's history to its last sample");

    std::vector<int16_t> looped;
    for (int16_t s = 101; s <= 128; s++)
    {
        looped.push_back(s);
    }
    for (int16_t s = 1; s <= 12; s++)
    {
        looped.push_back(s);
    }
    const Pcm* loop_wave = set.Wave(files::kBankId, 1);
    Check(loop_wave != nullptr && loop_wave->channels.size() == 1 && loop_wave->channels[0] == looped &&
              loop_wave->loop && loop_wave->loop_start == 28 && loop_wave->loop_end == 40,
          "a loop's repeat from the loop's state follows the first pass, and the loop plays it");

    const Pcm* same_repeat = set.Wave(files::kBankId, 3);
    Check(same_repeat != nullptr && same_repeat->channels.size() == 1 && same_repeat->channels[0].size() == 1400 &&
              same_repeat->loop && same_repeat->loop_start == 0 && same_repeat->loop_end == 1400,
          "a repeat that gives the first pass again loops on the first pass");
    Check(set.Warnings().empty(), "the waves read without a warning");

    // The samples end after wave 0's first frame.
    ntdlib::dse::WaveBank cut = bank;
    cut.samples->resize(ntdlib::dse::DspWaveHeader::kSize + 8);
    const SequenceFiles cut_files = {.banks = {&cut}};
    BankSet cut_set(cut_files);
    std::vector<int16_t> padded(one_shot.begin(), one_shot.begin() + 14);
    padded.resize(20, 0);
    const Pcm* cut_wave = cut_set.Wave(files::kBankId, 0);
    Check(cut_wave != nullptr && cut_wave->channels.size() == 1 && cut_wave->channels[0] == padded &&
              cut_set.Warnings() ==
                  std::vector<std::string>{"w32512_0: the wave runs past its samples' end (played with zeros)"},
          "samples that end inside a wave play as zeros, with a warning");
}

// A zone of the revolution build plays each key at AX's rate: 32,000 Hz times the ratio of SSD's frequency, whatever
// the wave's format. A wave of 32,000 Hz plays key 60 at its rate and key 72 an octave above it.
void TestTuning()
{
    const PresetZone zone{.format = 1, .build = kRevolution};
    Check(TuningOf(zone, 32000, 60) == ZoneTuning{.root_key = 60} &&
              std::abs(ZoneCents(TuningOf(zone, 32000, 72), 72) - 1200.0) <= 0.5,
          "SSD's frequencies: key 60 at 32,000 Hz, and key 72 an octave above");

    constexpr uint32_t kRate = 22050;
    const PresetZone tuned{.format = 1, .tuning = -300, .build = kRevolution};
    bool alone = true;
    bool runs = true;
    bool bends = true;
    for (int key = 0; key < 128; key++)
    {
        const auto pitch = static_cast<uint16_t>(tuned.tuning + (key << 8));
        alone = alone && std::abs(ZoneCents(TuningOf(tuned, kRate, key), key) - AxCents(pitch, kRate)) <= 0.5;
        const std::optional<double> bend = TimerBend(tuned, kRate, key, static_cast<uint16_t>(pitch + 0x80));
        bends = bends && bend &&
                std::abs(ZoneCents(TuningOf(tuned, kRate, key), key) + 100.0 * *bend -
                         AxCents(static_cast<uint16_t>(pitch + 0x80), kRate)) < 0.01;
    }
    for (const TunedZone& run : TunedZones(tuned, kRate))
    {
        for (int key = run.zone.low_key; key <= run.zone.high_key; key++)
        {
            const auto pitch = static_cast<uint16_t>(tuned.tuning + (key << 8));
            runs = runs && std::abs(ZoneCents(run.tuning, key) - AxCents(pitch, kRate)) <= 0.5;
        }
    }
    Check(alone, "a zone tuned at a key plays it at AX's rate");
    Check(runs, "every key's run plays it at AX's rate");
    Check(bends, "a bend plays AX's rate at the bent pitch");

    // Key 96 of wave 3 (32,000 Hz) under a tuning of 128/256 (0xD3). The zone plays key 96 at 256,000 Hz, and the bend
    // gives AX's rate at the tuned pitch.
    const ntdlib::dse::Song song = ntdlib::dse::Song::Parse(files::SongFile(
        {files::Join({{0, 0, 0, 0, 0xA4, 0x78, 0x92, 0x60, 0x98}}),
         files::Join({{1, 1, 0, 0},
                      {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x01, 0xE0, 0x7F, 0xE8, 0x40, 0xD3, 0x80, 0x00, 0xA0, 0x08},
                      files::Note(0x7F, 0, 0, 0x30, 1),
                      {0x92, 0x30, 0x98}})},
        ByteOrder::kBig));
    const ntdlib::dse::WaveBank wii_bank = ntdlib::dse::WaveBank::Parse(WiiBank());
    const SequenceFiles song_files = {.song = &song, .banks = {&wii_bank}};
    const Performance p = Perform(song_files, {.build = kRevolution, .tick_microseconds = kAxTick});
    const PresetZone wave_zone{.format = 1, .build = kRevolution};
    const double expected = (AxCents(96 * 256 + 128, 32000) - ZoneCents(TuningOf(wave_zone, 32000, 96), 96)) / 100.0;
    std::vector<float> pitches;
    for (const std::vector<TrackEvent>& track : p.tracks)
    {
        for (const TrackEvent& e : track)
        {
            if (e.kind == EventKind::kPitch)
            {
                pitches.push_back(e.semitones);
            }
        }
    }
    Check(!pitches.empty() && std::ranges::all_of(pitches, [&](float s) { return std::abs(s - expected) < 0.01; }),
          "a tuned note's bend plays AX's rate");

    const ntdlib::dse::WaveBank bank = ntdlib::dse::WaveBank::Parse(WiiBank());
    const std::vector<PresetZone> zones =
        PresetZones(bank, {.bank = files::kBankId, .program = 0, .build = kRevolution});
    Check(zones.size() == 1 && zones[0].build == kRevolution, "a preset's zones take its build");
}

// The fits of an envelope read 200 s of its levels at SSD's tick too. A decay to 0x40 of 90 s fits as the same
// envelope at the DS's tick, which takes as many ms.
void TestEnvelopeFit()
{
    const ntdlib::dse::EnvelopeValues slow = {.multiplier = 16,
                                              .attack_begin = 0x7F,
                                              .attack_time = 0,
                                              .decay_time = 0x6F,
                                              .sustain_level = 0x40,
                                              .hold_time = 0,
                                              .sustain_time = 0x7F,
                                              .release_time = 0x28};
    const std::optional<int32_t> decay_ticks = ntdlib::dse::EnvelopeTicks(16, 0x6F, kAxTick);
    const Sf2Envelope ax = ConvertEnvelope(slow, kAxTick);
    const Sf2Envelope ds = ConvertEnvelope(slow, kTenMs);
    Check(decay_ticks && *decay_ticks * 3 > 80000 && ax.sustain == ds.sustain && ax.decay == ds.decay &&
              ax.sustain < seqlib::sf2::kMaxCentibels,
          "a decay of 90 s settles in the fit at SSD's tick");
}

// A release sounds until its level reaches 0 in the revolution build: SSD's step of its voices (0x80150F3C in Line
// Attack Heroes' main program) stops a voice only at level 0, and AX plays level 1 at full volume. The DS's builds give
// every voice a hardware volume of 0 below level 12. In CutTrack, the cut note decays at once to level 6, its split's
// sustain, before key 67 takes its voice. Its release rings on in the revolution build. The DS's builds count it as
// faded.
void TestInaudibleLevel()
{
    const uint16_t lowest = ntdlib::dse::RevolutionLevel(127, 127, 1);

    Check(InaudibleLevel(kRevolution) == 1 && lowest > 0, "AX plays every level above 0");
    Check(InaudibleLevel(ntdlib::dse::Build::kLater) == kInaudibleLevel && kInaudibleLevel == 12,
          "the DS's builds keep their level");

    TestFiles test;
    auto& split = test.bank.instruments->programs.at(1)->splits.at(1);
    split[0x2A] = 1;
    split[0x2B] = 6;
    const Conversion c = ConvertEffect(test, CutTrack(), {.build = kRevolution, .tick_microseconds = kAxTick});
    Check(c.performance.approximations.contains(kCut) && c.performance.approximations.at(kCut) == 1,
          "a cut release at level 6 rings on");
    const Conversion ds = ConvertEffect(test, CutTrack());
    Check(!ds.performance.approximations.contains(kCut), "the DS's builds count the release as faded");
}

// SSD's table of mix levels pans the revolution build. Each side falls linearly from full level to 23,239/32,768 at
// pan 64: pan 32 gives 28,003.5 and 11,619.5 out of 32,768. The sin/cos law gives that balance at -0.4992, and the
// gain is 0.9252 against 1.0030 at the centre. The centre is the loudest pan, and the zones take no cut.
void TestPanLaws()
{
    Check(std::abs(PanPositionOf(kRevolution, 0) + 1.0) < 1e-9 &&
              std::abs(PanPositionOf(kRevolution, 127) - 1.0) < 1e-9 &&
              std::abs(PanPositionOf(kRevolution, 64)) < 1e-9 &&
              std::abs(PanPositionOf(kRevolution, 32) + 0.4992) < 0.0005,
          "the positions of SSD's pans");
    Check(std::abs(PanGainOf(kRevolution, 0) - 1.0) < 1e-9 && std::abs(PanGainOf(kRevolution, 64) - 1.0030) < 0.0005 &&
              std::abs(PanGainOf(kRevolution, 32) - 0.9252) < 0.0005,
          "the gains of SSD's pans");
    Check(PanControllerOf(kRevolution, 32) == 32 && PanControllerOf(kRevolution, 64) == 64 &&
              PanControllerOf(Build::kLater, 32) == ntdlib::sequence_export::PanController(32),
          "CC10 of SSD's pans, and of the DS's");
    Check(PanCutOf(kRevolution) == 0.0 && PanCutOf(Build::kLater) == ntdlib::sequence_export::PanCut(),
          "SSD's zones take no cut");
    const PresetZone side{.volume = 127, .pan = 32, .build = kRevolution};
    const PresetZone centre{.volume = 127, .pan = 64, .build = kRevolution};
    Check(std::abs(ZoneLevel(side) - 0.9252 / 1.0030) < 0.001 && std::abs(ZoneLevel(centre) - 1.0) < 1e-9 &&
              ZoneHeadroomDb(centre, false) == 0.0,
          "a zone's level by SSD's pan");
}

// A performance of a channel of the revolution build. The track sends 0x50 to bus `bus`, plays a note at pan 0x40 and
// another at pan 0x20.
Performance ChannelPerformance(Build build, uint8_t bus, std::array<uint8_t, 2> bus_levels)
{
    const TestFiles test;
    const Bytes track = files::Join({{1, 0, 0, 0},
                                     {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40, 0xCB, bus, 0x50},
                                     files::Note(0x7F, 0, 0, 0x18, 1),
                                     {0x92, 0x18, 0xE8, 0x20},
                                     files::Note(0x7F, 0, 0, 0x18, 1),
                                     {0x92, 0x18, 0x98}});
    return ConvertEffect(
               test, track,
               {.build = build, .tick_microseconds = build == kRevolution ? kAxTick : kTenMs, .bus_levels = bus_levels})
        .performance;
}

// The settings of the channel of ChannelPerformance: CC91, CC10 and CC11, each value as it changes.
std::vector<std::vector<uint8_t>> ChannelSettings(Build build, uint8_t bus, std::array<uint8_t, 2> bus_levels)
{
    const Performance p = ChannelPerformance(build, bus, bus_levels);
    std::vector<std::vector<uint8_t>> settings(3);
    for (const TrackEvent& e : p.tracks.at(0))
    {
        const int index = e.kind == EventKind::kReverb       ? 0
                          : e.kind == EventKind::kPan        ? 1
                          : e.kind == EventKind::kExpression ? 2
                                                             : -1;
        if (index >= 0 && (settings[index].empty() || settings[index].back() != e.value))
        {
            settings[index].push_back(e.value);
        }
    }

    return settings;
}

// CC91 contains the send to bus A at the bus's level, squared, against the voice's level: (0x50 / 127 × level / 127)²
// in steps of 1/127. A send to bus B and the DS's builds give 0. CC10 contains the position of SSD's pan, and CC11
// the root of its gain: pan 0x20 plays below the centre in SSD, and above it on the DS.
void TestChannelSettings()
{
    const auto send = [](double level)
    {
        const double linear = 0x50 / 127.0 * level / 127.0;
        return static_cast<uint8_t>(std::lround(127.0 * linear * linear));
    };
    const std::vector<std::vector<uint8_t>> full = ChannelSettings(kRevolution, 0, {127, 0});
    const std::vector<std::vector<uint8_t>> half = ChannelSettings(kRevolution, 0, {64, 0});
    const std::vector<std::vector<uint8_t>> bus_b = ChannelSettings(kRevolution, 1, {127, 127});
    const std::vector<std::vector<uint8_t>> ds = ChannelSettings(Build::kLater, 0, {127, 0});

    Check(full[0] == std::vector<uint8_t>{send(127)} && send(127) == 50, "CC91 at bus A's level of 127");
    Check(half[0] == std::vector<uint8_t>{send(64)} && send(64) == 13, "CC91 at bus A's level of 64");
    Check(bus_b[0] == std::vector<uint8_t>{0} && ds[0] == std::vector<uint8_t>{0}, "no CC91 for bus B, or on the DS");
    Check(full[1] == std::vector<uint8_t>{64, 32}, "CC10 at SSD's positions");
    Check(ds[1] == std::vector<uint8_t>{64, ntdlib::sequence_export::PanController(0x20)}, "CC10 on the DS");
    Check(full[2].size() == 2 && full[2][1] < full[2][0] && ds[2].size() == 2 && ds[2][1] > ds[2][0],
          "CC11 falls at pan 0x20 in SSD, and rises on the DS");
}

// The effect on bus A has no model, and the file gets no reverb time. The approximations count the notes that send to
// it. A bus A without an effect, and the DS's builds, list nothing.
void TestBusAEffectHasNoTime()
{
    constexpr char kUnknown[] = "reverb time of the effect on bus A (unknown: the synth's default)";
    const Performance full = ChannelPerformance(kRevolution, 0, {127, 0});
    const Performance no_effect = ChannelPerformance(kRevolution, 0, {0, 0});
    const Performance ds = ChannelPerformance(Build::kLater, 0, {127, 0});

    Check(full.reverb_times.empty() && full.approximations.contains(kUnknown) && full.approximations.at(kUnknown) == 2,
          "the notes that send to bus A count");
    Check(!no_effect.approximations.contains(kUnknown) && !ds.approximations.contains(kUnknown),
          "no effect on bus A, and the DS, list nothing");
}

// A split's pan and level in the SoundFont of the revolution build: pan 0x20 at -0.4992 × 500, and an attenuation of
// 2.5 times the gain against the centre's. The centre's zone takes no attenuation. The split at 0x20 under a channel
// at 0x60 plays at the centre, 1.003 / 0.925 of its part: its zone stops at full level, an approximation.
void TestZonePans()
{
    const WiiFiles side(2);
    const WiiFiles centre(1);
    const WiiFiles summed(2, 0x60);
    const PerformOptions options = {.build = kRevolution, .tick_microseconds = kAxTick};
    const Conversion side_c = ConvertSequence(side.Get(), "side", options, kProgram);
    const Conversion centre_c = ConvertSequence(centre.Get(), "centre", options, kProgram);
    const Conversion summed_c = ConvertSequence(summed.Get(), "summed", options, kProgram);
    CheckFiles(side_c, "the song at pan 0x20");
    CheckFiles(centre_c, "the song at the centre");
    CheckFiles(summed_c, "the split at 0x20 under a channel at 0x60");

    const double gain = PanGainOf(kRevolution, 0x20) / PanGainOf(kRevolution, 64);
    const auto expected = std::pair<int, int>{-250, static_cast<int>(std::lround(2.5 * -200.0 * std::log10(gain)))};
    const std::vector<std::pair<int, int>> sides = PansAndAttenuations(side_c.sf2, "w32512_3");
    const std::vector<std::pair<int, int>> centres = PansAndAttenuations(centre_c.sf2, "w32512_3");
    Check(!sides.empty() && std::ranges::all_of(sides, [&](const auto& z) { return z == expected; }),
          "pan 0x20 at SSD's position and gain");
    Check(!centres.empty() && std::ranges::all_of(centres, [](const auto& z) { return z == std::pair<int, int>{}; }),
          "the centre without a cut");
    Check(side_c.sfz.files.size() == 1 && side_c.sfz.files[0].text.find(" pan=-49.9") != std::string::npos,
          "the SFZ region of pan 0x20 at SSD's position");

    constexpr char kAboveFull[] = "zone above full level (stops at full level in SoundFont)";
    const std::vector<std::pair<int, int>> summed_zones = PansAndAttenuations(summed_c.sf2, "w32512_3");
    Check(PanGainOf(kRevolution, 64) > PanGainOf(kRevolution, 0x60) && !summed_zones.empty() &&
              std::ranges::all_of(summed_zones, [](const auto& z) { return z.second == 0; }),
          "a zone above full level: no attenuation");
    Check(summed_c.performance.approximations.contains(kAboveFull) &&
              summed_c.performance.approximations.at(kAboveFull) == 1 &&
              !side_c.performance.approximations.contains(kAboveFull) &&
              !centre_c.performance.approximations.contains(kAboveFull),
          "the zone above full level is an approximation, and only there");
}

// The times in ms of the note-offs of a performance.
std::vector<double> NoteOffMs(const Performance& p)
{
    std::vector<double> offs;
    const double tick_ms = 60000.0 / (p.tempo.at(0).bpm * p.timebase);
    for (const std::vector<TrackEvent>& track : p.tracks)
    {
        for (const TrackEvent& e : track)
        {
            if (e.kind == EventKind::kNoteOff)
            {
                offs.push_back((e.tick + e.after) * tick_ms);
            }
        }
    }

    return offs;
}

// The revolution build plays on the driver alone, with the waves of the Wii's bank. A note of 1 s on the one-shot wave
// ends once AX passes the wave's last sample, 43.75 ms after the voice's start, and the driver's check of its voices
// stops it within a frame. The voice starts in the frame after the note's tick, and the song's tick of 10.4 ms rounds
// the start. The note on the looping wave ends with its length.
void TestOneShotEnds()
{
    const WiiFiles one_shot(0);
    const WiiFiles looping(1);
    const PerformOptions options = {.build = kRevolution, .tick_microseconds = kAxTick};
    const Performance ended = Perform(one_shot.Get(), options);
    const Performance held = Perform(looping.Get(), options);
    const std::vector<double> ended_offs = NoteOffMs(ended);
    const std::vector<double> held_offs = NoteOffMs(held);

    Check(ended_offs.size() == 1 && ended_offs[0] >= 43.75 && ended_offs[0] <= 43.75 + 2 * 3.0 + 500.0 / 48,
          "a one-shot wave's note ends with the wave");
    Check(held_offs.size() == 1 && std::abs(held_offs[0] - 1000.0) < 1.0, "a looping wave's note ends with its length");
    Check(ended.warnings.empty() && held.warnings.empty(), "the songs play without a warning");
}

// The revolution build reads a wave's header only from a bank in DSP ADPCM. The one-shot wave of TestOneShotEnds in a
// bank of the DS's coding (WaveCoding::kNitro), with the same bytes, has no header there: AX plays the wave until the
// driver stops it, as it plays a wave without a header. The voice plays on past the wave's 43.75 ms, through the note
// of 1 s, where the bank in DSP ADPCM ends it with the wave.
void TestHeaderOnlyInDspBanks()
{
    const WiiFiles dsp(0);
    WiiFiles nitro(0);
    nitro.bank.wave_coding = ntdlib::dse::WaveCoding::kNitro;
    const auto playing_at = [](const SequenceFiles& f, int ticks)
    {
        ntdlib::dse::Driver driver(kRevolution, kAxTick);
        ntdlib::dse::LoadBanks(driver, f);
        Check(ntdlib::dse::StartSequence(driver, f), "the song starts");
        for (int tick = 0; tick < ticks; tick++)
        {
            driver.Tick(0);
        }
        int playing = 0;
        for (int v = 0; v < driver.VoiceCount(); v++)
        {
            playing += driver.GetVoice(v).playing ? 1 : 0;
        }

        return playing;
    };

    // 100 ticks of 3 ms: 300 ms, past the wave's end and before the note's.
    const int dsp_playing = playing_at(dsp.Get(), 100);
    const int nitro_playing = playing_at(nitro.Get(), 100);

    Check(dsp_playing == 0, "a one-shot wave of a bank in DSP ADPCM ends");
    Check(nitro_playing == 1, "a wave of a bank in the DS's coding plays until the driver stops it");
}

// A looping song of the revolution build: the probe of a pass plays a copy of the driver, and the performance goes on
// from where the probe started. SSD's sequencer is the later build's: the notes and the loop come at the same ticks as
// on the DS.
void TestLoop()
{
    const TestFiles test;
    const std::vector<Bytes> tracks = {files::Join({{0, 0, 0, 0, 0xA4, 0x78, 0x99, 0x92, 0x30, 0x98}}),
                                       files::Join({{1, 1, 0, 0},
                                                    {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0x99},
                                                    files::Note(0x7F, 0, 0, 0x18, 1),
                                                    {0x92, 0x18},
                                                    files::Note(0x7F, 4, 0, 0x18, 1),
                                                    {0x92, 0x18, 0x98}})};
    const ntdlib::dse::Song song = ntdlib::dse::Song::Parse(files::SongFile(tracks));
    SequenceFiles song_files = test.Song();
    song_files.song = &song;
    const Performance revolution =
        Perform(song_files, {.loops = 2, .build = kRevolution, .tick_microseconds = kAxTick});
    const Performance ds = Perform(song_files, {.loops = 2});
    const auto note_ons = [](const Performance& p)
    {
        std::vector<std::pair<uint32_t, int>> ons;
        for (const std::vector<TrackEvent>& track : p.tracks)
        {
            for (const TrackEvent& e : track)
            {
                if (e.kind == EventKind::kNoteOn)
                {
                    ons.emplace_back(e.tick, e.key);
                }
            }
        }
        std::ranges::sort(ons);
        return ons;
    };
    Check(revolution.loop && ds.loop && revolution.loop->start == ds.loop->start &&
              revolution.loop->end == ds.loop->end && note_ons(revolution).size() >= 4 &&
              note_ons(revolution) == note_ons(ds),
          "the notes and the loop of a looping song");
}

// VoiceView::volume of the revolution build: the voice's level on AX on the DS's scale, rounded up. A quiet note keeps
// a volume above 0, where the DS's quotient under 23 gives 0.
void TestVoiceVolume()
{
    const WiiFiles loud(1);
    std::vector<Bytes> tracks = WiiTracks(1);
    tracks[1][4 + 7] = 0x10;  // the channel's volume
    tracks[1][4 + 15] = 0x10; // the note's velocity
    const ntdlib::dse::Song quiet = ntdlib::dse::Song::Parse(files::SongFile(tracks, ByteOrder::kBig));
    SequenceFiles quiet_files = loud.Get();
    quiet_files.song = &quiet;

    bool exact = true;
    bool audible = true;
    for (const SequenceFiles& f : {loud.Get(), quiet_files})
    {
        ntdlib::dse::Driver driver(kRevolution, kAxTick);
        ntdlib::dse::LoadBanks(driver, f);
        Check(ntdlib::dse::StartSequence(driver, f), "the song starts");
        int playing = 0;
        for (int tick = 0; tick < 50; tick++)
        {
            driver.Tick(0);
            for (int v = 0; v < driver.VoiceCount(); v++)
            {
                const ntdlib::dse::VoiceView voice = driver.GetVoice(v);
                if (voice.playing && voice.started)
                {
                    playing++;
                    exact = exact && voice.volume == (voice.mix_level * 127 + 0x7FFF) / 0x8000;
                    audible = audible && voice.mix_level > 0 && voice.volume > 0;
                }
            }
        }
        Check(playing > 0, "the note plays");
    }
    Check(exact, "the volume is the level on AX over 32,768, times 127, rounded up");
    Check(audible, "a quiet note's volume stays above 0");
}

// The notes that play nothing in SSD give warnings in the revolution build: on a channel without a program, by track,
// and on a channel that selects a bank of an id that no bank holds, by id. Track 0 selects a program but no bank: its
// channel keeps the empty bank of its reset, and its two notes find no program. The DS's builds give neither warning.
void TestSilentNotes()
{
    const TestFiles test;
    const Bytes no_program = files::Join({{1, 0, 0, 0},
                                          {0xAC, 0x00, 0xE0, 0x7F},
                                          files::Note(0x7F, 0, 0, 0x18, 1),
                                          {0x92, 0x18},
                                          files::Note(0x7F, 4, 0, 0x18, 1),
                                          {0x92, 0x18, 0x98}});
    const Bytes missing_bank = files::Join({{1, 1, 0, 0},
                                            {0xA9, 0x7A, 0xAA, 0x33, 0xAC, 0x00, 0xE0, 0x7F},
                                            files::Note(0x7F, 0, 0, 0x18, 1),
                                            {0x92, 0x30, 0x98}});
    const ntdlib::dse::Song song = ntdlib::dse::Song::Parse(files::SongFile({no_program, missing_bank}));
    SequenceFiles song_files = test.Song();
    song_files.song = &song;

    const Performance revolution = Perform(song_files, {.build = kRevolution, .tick_microseconds = kAxTick});
    const Performance ds = Perform(song_files);
    const auto has = [](const Performance& p, const std::string& warning)
    {
        return std::ranges::find(p.warnings, warning) != p.warnings.end();
    };
    const std::string bank_warning =
        "bank 0x7A33 isn't in the song's wave banks. Note events on a channel that selects it play nothing: 1";
    const std::string program_warning = "track 0: note events on a channel without a program play nothing: 2";
    Check(has(revolution, bank_warning), "a bank that no file holds");
    Check(has(revolution, program_warning), "a channel without a program");
    Check(!has(ds, bank_warning) && !has(ds, program_warning), "the DS's builds don't warn");
}

// The MIDI file that GameInput writes into `folder`.
Bytes WrittenMidi(const std::filesystem::path& folder)
{
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(folder))
    {
        if (entry.path().extension() == ".mid")
        {
            return ntdlib::sequence_export::ReadFile(entry.path()).value_or(Bytes{});
        }
    }

    return {};
}

// The front end of a Wii title: a big-endian song plays every big-endian wave bank of its folder, a song without one
// gives a warning, and GameInput converts the songs at SSD's tick with the levels of the buses and the start of a song
// of the title's setup. Line Attack Heroes starts its effect on bus A at level 127, and its songs at volume 126. A
// title without a known setup has no sends, and starts its songs at the model's default volume of 127.
void TestFrontEnd()
{
    const Bytes song = files::SongFile(WiiTracks(1), ByteOrder::kBig);
    const Bytes other_bank = files::WiiBankFile(0x7E00, {LongWave(false)}, {});
    const dse_files::NamedFiles named = {
        {"bgm.bin/bgm.smd", song},
        {"bgm.bin/a.swd", WiiBank()},
        {"bgm.bin/b.swd", other_bank},
        {"other.bin/lone.smd", song},
    };
    std::vector<std::string> warnings;
    const std::vector<SequenceInput> inputs = ReadSequences(named.files, warnings);
    Check(inputs.size() == 1 && inputs[0].name == "bgm" &&
              inputs[0].bank_paths == std::vector<std::string>{"bgm.bin/a.swd", "bgm.bin/b.swd"} &&
              inputs[0].banks.size() == 2,
          "a song of the Wii plays every bank of its folder");
    Check(warnings == std::vector<std::string>{"other.bin/lone.smd: no wave bank goes with the song"},
          "a song of the Wii without a bank");

    const auto convert = [&named](const std::string& sha1)
    {
        const xsflib::testing::TempFolder folder("sequence_export_dse_revolution_test");
        std::set<std::string> folders;
        const GameInput input("title", named.files, {.build = kRevolution, .main_program_sha1 = sha1}, std::regex(""),
                              folders, true);
        const int failed = input.Convert(folder.Path(), 1, kProgram, "samples", xsflib::KnownBugSetting::kFollowMode);
        return failed == 0 ? WrittenMidi(folder.Path()) : Bytes{};
    };
    const auto direct = [&inputs](std::array<uint8_t, 2> bus_levels, const ntdlib::dse::StartParameters& song_start)
    {
        return ConvertSequence(inputs.at(0).Files(), "bgm",
                               {.build = kRevolution,
                                .tick_microseconds = kAxTick,
                                .song_start = song_start,
                                .bus_levels = bus_levels},
                               kProgram)
            .midi;
    };
    const ntdlib::dse::StartParameters line_attack_start =
        ntdlib::rvl::snd::SsdSongStart(*ntdlib::rvl::snd::SsdSetupOf(ntdlib::rvl::snd::kLineAttackHeroesSha1));
    const Bytes known = convert(ntdlib::rvl::snd::kLineAttackHeroesSha1);
    const Bytes unknown = convert("0000000000000000000000000000000000000000");
    Check(line_attack_start.flags == 4 && line_attack_start.volume == 126 && line_attack_start.volume_ms == 0,
          "Line Attack Heroes starts its songs at volume 126, at once");
    Check(!known.empty() && known == direct({127, 0}, line_attack_start) && known != direct({127, 0}, {}),
          "a known title at SSD's tick, with its setup's bus levels and start of a song");
    Check(!unknown.empty() && unknown == direct({0, 0}, {}) && unknown != known,
          "a title without a known setup has no sends");

    // The input gives the setup and the output folders that it converts into.
    std::set<std::string> folders = {"bgm.bin"};
    const GameInput input("title", named.files,
                          {.build = kRevolution, .main_program_sha1 = ntdlib::rvl::snd::kLineAttackHeroesSha1},
                          std::regex(""), folders, true);
    const GameInput none("title", named.files, {.build = kRevolution}, std::regex("no such song"), folders, true);

    Check(input.Setup() == ntdlib::rvl::snd::SsdSetupOf(ntdlib::rvl::snd::kLineAttackHeroesSha1) &&
              none.Setup() == nullptr,
          "the input gives the title's setup");
    Check(input.SelectedFolders() == std::vector<std::string>{"bgm.bin_2"} && none.SelectedFolders().empty(),
          "the input gives the output folders of its selected songs");
}

} // namespace

int main()
{
    TestDspWaves();
    TestTuning();
    TestEnvelopeFit();
    TestInaudibleLevel();
    TestPanLaws();
    TestChannelSettings();
    TestBusAEffectHasNoTime();
    TestZonePans();
    TestOneShotEnds();
    TestHeaderOnlyInDspBanks();
    TestLoop();
    TestVoiceVolume();
    TestSilentNotes();
    TestFrontEnd();

    return xsflib::testing::Summary("DSE conversion: the revolution build");
}
