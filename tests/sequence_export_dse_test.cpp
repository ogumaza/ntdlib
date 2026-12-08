// SPDX-License-Identifier: MIT

// Tests of the conversion of DSE's songs and sound effects (ntdlib/sequence_export/dse): the presets, the waves, the
// envelopes, the LFOs and the performance of a sequence, on the files of dse_song_files.h. The expected values are
// worked out by hand from the files and from the driver's model: its keys, its envelopes' levels and its timers.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/sf2/reader.h"
#include "seqlib/sf2/soundfont.h"
#include "seqlib/sf2/sources.h"
#include "seqlib/sfz/track_file.h"
#include "xsflib/bytes.h"
#include "xsflib/known_bugs.h"
#include "xsflib/testing/check.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/dse/known_bugs.h"
#include "ntdlib/dse/player.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/sequence_export/dse/convert.h"
#include "ntdlib/sequence_export/dse/instruments.h"
#include "ntdlib/sequence_export/dse/performance.h"
#include "ntdlib/sequence_export/dse/sequence_input.h"
#include "ntdlib/sequence_export/psg_samples.h"
#include "ntdlib/testing/dse_song_files.h"
#include "ntdlib/testing/sequence_export_check.h"
#include "sequence_export_dse_cases.h"

namespace
{

using namespace sequence_export_dse_cases;

// The zones of the bank's programs.
void TestPresetZones()
{
    const TestFiles test;
    const std::vector<PresetZone> one = PresetZones(test.bank, {.bank = files::kBankId, .program = 1});
    const std::vector<PresetZone> two = PresetZones(test.bank, {.bank = files::kBankId, .program = 2});
    Check(one.size() == 2 && two.size() == 2, "a zone for each split");
    if (one.size() != 2 || two.size() != 2)
    {
        return;
    }

    // Program 1's volume 0x70 times the split's 0x7F, over 127.
    const ntdlib::dse::EnvelopeValues unscaled = {.multiplier = 0,
                                                  .attack_begin = 0,
                                                  .attack_time = 0x08,
                                                  .decay_time = 0x0C,
                                                  .sustain_level = 0x50,
                                                  .hold_time = 0x04,
                                                  .sustain_time = 0x30,
                                                  .release_time = 0x20};
    Check(one[0].low_key == 0 && one[0].high_key == 63 && one[0].wave == 1 && one[0].format == 0 &&
              one[0].tuning == 100 && one[0].volume == 0x70 && one[0].pan == 0x20 && one[0].envelope == unscaled,
          "program 1's first split");
    // A coarse tuning of -1 adds -256 to the tuning of -300.
    Check(one[1].low_key == 48 && one[1].high_key == 127 && one[1].wave == 2 && one[1].format == 2 &&
              one[1].tuning == -556 && one[1].pan == 0x60,
          "program 1's second split, with its coarse tuning");
    Check(two[0].format == 3 && two[1].format == 4 && two[1].low_velocity == 0x20 && two[1].low_key == 64,
          "program 2's PSG and noise, from velocity 0x20");

    // A channel's channel_values takes the place of a split's value up to 0x7F.
    ntdlib::dse::EnvelopeValues channel_values;
    channel_values.attack_time = 0x7F;
    channel_values.release_time = 0x10;
    channel_values.sustain_level = 0x80;
    const std::vector<PresetZone> overridden =
        PresetZones(test.bank, {.bank = files::kBankId, .program = 1, .envelope = channel_values});
    Check(overridden.size() == 2 && overridden[0].envelope.attack_time == 0x7F &&
              overridden[0].envelope.release_time == 0x10 && overridden[0].envelope.sustain_level == 0x50 &&
              overridden[1].envelope.release_time == 0x10,
          "the channel's envelope values up to 0x7F take the splits' place");
    Check(PresetZones(test.bank, {.bank = files::kBankId, .program = 4}).empty() &&
              PresetZones(test.bank, {.bank = files::kBankId, .program = 200}).empty(),
          "a program that the bank lacks has no zones");

    // The oldest build plays a split's envelope multiplier of 16 or more as 1. The other builds keep it.
    ntdlib::dse::WaveBank steep = test.bank;
    steep.instruments->programs[1]->splits[0][ntdlib::dse::SplitView::kEnvelopeMultiplier] = 60;

    const std::vector<PresetZone> oldest =
        PresetZones(steep, {.bank = files::kBankId, .program = 1, .build = ntdlib::dse::Build::kOldest});
    const std::vector<PresetZone> later = PresetZones(steep, {.bank = files::kBankId, .program = 1});

    Check(oldest.size() == 2 && later.size() == 2 && oldest[0].envelope.multiplier == 1 &&
              later[0].envelope.multiplier == 60 && oldest[1].envelope == later[1].envelope,
          "the oldest build plays a multiplier of 60 as 1");
}

// The waves. A bank without samples plays its waves from the main bank's. The main bank's samples hold the bytes
// i * 7 and i * 13 + 5 for each i.
void TestWaves()
{
    const TestFiles test;
    BankSet banks(test.Song());
    const Pcm* pcm16 = banks.Wave(files::kBankId, 0);
    const Pcm* pcm8 = banks.Wave(files::kBankId, 1);
    const Pcm* adpcm = banks.Wave(files::kBankId, 2);
    const Pcm* psg = banks.Wave(files::kBankId, 3);
    const Pcm* noise = banks.Wave(files::kBankId, 4);
    const Pcm* lacking = banks.Wave(files::kBankId, 5);

    // 64 words of PCM16 from 0: 128 samples, looped from word 4, sample 8.
    Check(pcm16 != nullptr && pcm16->channels[0].size() == 128 && pcm16->channels[0][0] == 0x0500 &&
              pcm16->channels[0][1] == 0x1207 && pcm16->loop && pcm16->loop_start == 8 && pcm16->loop_end == 128 &&
              pcm16->sample_rate == 32000,
          "PCM16 from the main bank's samples, looped");
    // 32 words of PCM8 from 0x100: byte 0x100 is 128 * 7 = 0x380, and byte 0x101 is 128 * 13 + 5 = 0x685.
    Check(pcm8 != nullptr && pcm8->channels[0].size() == 128 && pcm8->channels[0][0] == -128 * 256 &&
              pcm8->channels[0][1] == -123 * 256 && !pcm8->loop && pcm8->sample_rate == 16000,
          "PCM8, once");
    // 32 words of IMA-ADPCM: a word of header and 248 samples, looped from word 9: sample (9 - 1) * 8.
    Check(adpcm != nullptr && adpcm->channels[0].size() == 248 && adpcm->loop && adpcm->loop_start == 64 &&
              adpcm->sample_rate == 22050,
          "IMA-ADPCM, looped after its header");
    Check(psg != nullptr && psg->channels[0] == ntdlib::sequence_export::PsgSamples(3) && psg->loop &&
              psg->loop_start == 0 && psg->loop_end == 128 &&
              psg->sample_rate == ntdlib::sequence_export::kPsgSampleRate,
          "the PSG at the wave's duty of 3");
    Check(noise != nullptr && noise->channels[0] == ntdlib::sequence_export::NoiseSamples() && noise->loop,
          "the noise");
    Check(lacking == nullptr &&
              banks.Warnings() == std::vector<std::string>{"w32512_5: no bank holds the wave's samples"},
          "a wave that the main bank lacks gives a warning");
    Check(BankSet::WaveName(files::kBankId, 1) == "w32512_1", "the waves' names");
}

// The envelopes' fits to the driver's levels. A voice plays the square of its envelope's level over 127.
void TestEnvelopes()
{
    // The splits' default: attack, hold and decay of 0 start at full level, and a sustain time of 0x7F holds it.
    const ntdlib::dse::EnvelopeValues held = {.multiplier = 1,
                                              .attack_begin = 0,
                                              .attack_time = 0,
                                              .decay_time = 0,
                                              .sustain_level = 0x7F,
                                              .hold_time = 0,
                                              .sustain_time = 0x7F,
                                              .release_time = 0x28};
    const std::vector<uint8_t> levels = ntdlib::dse::EnvelopeLevels(held, kTenMs, 100);
    const Sf2Envelope sf2 = ConvertEnvelope(held, kTenMs);
    Check(std::ranges::all_of(levels, [](uint8_t level) { return level == 127; }) && sf2.attack == -12000 &&
              sf2.sustain == 0,
          "an envelope at full level from its start");

    // The driver's release falls linearly in level to 0 in its ticks. At half of them, the voice plays (1/2)^2:
    // -12.0 dB. SoundFont's release falls 100 dB in its time.
    const std::optional<int32_t> ticks = ntdlib::dse::EnvelopeTicks(1, 0x28, kTenMs);
    const double release_ms = std::pow(2.0, sf2.release / 1200.0) * 1000.0;
    const double half_db = ticks ? -100.0 * (*ticks * kTickMs / 2.0) / release_ms : 0.0;
    Check(ticks && std::abs(half_db + 12.04) < 0.5,
          "the release passes the driver's level at half its time within 0.5 dB: " + std::to_string(half_db));
    // The driver's level falls by 127 / ticks in each tick of the release, from the first.
    const std::vector<uint8_t> released = ntdlib::dse::EnvelopeLevels(held, kTenMs, *ticks + 2, 0);
    Check(released.size() == static_cast<std::size_t>(*ticks + 2) && released.back() == 0 &&
              std::abs(released[static_cast<std::size_t>(*ticks / 2 - 1)] - 63.5) <= 1.0,
          "the driver's release falls linearly");

    // Program 0's split: an attack from 0x20 and a decay to a sustain of 0x60. The sustain plays 40 * log10(96 / 127) =
    // -4.86 dB: 48.6 cB, and (96 / 127)^2 = 57.1 % of full amplitude.
    const ntdlib::dse::EnvelopeValues slow = {.multiplier = 1,
                                              .attack_begin = 0x20,
                                              .attack_time = 0x10,
                                              .decay_time = 0x20,
                                              .sustain_level = 0x60,
                                              .hold_time = 0,
                                              .sustain_time = 0x7F,
                                              .release_time = 0x28};
    const Sf2Envelope slow_sf2 = ConvertEnvelope(slow, kTenMs);
    const SfzEnvelope slow_sfz = ConvertEnvelopeForSfz(slow, kTenMs);
    Check(slow_sf2.sustain == 49 && std::abs(slow_sfz.sustain - 57.14) < 0.01, "the sustain's level");
    // The decay starts where the driver's does: the attack of 0x10 takes a tick and the level holds for another, then
    // the decay of 0x20 takes 3 ticks to the sustain.
    const std::vector<uint8_t> fall = ntdlib::dse::EnvelopeLevels(slow, kTenMs, 8);
    const double decay_starts_ms = (slow_sfz.attack + slow_sfz.hold) * 1000.0;
    Check(ntdlib::dse::EnvelopeTicks(1, 0x10, kTenMs) == 1 && ntdlib::dse::EnvelopeTicks(1, 0x20, kTenMs) == 3 &&
              fall == std::vector<uint8_t>{127, 127, 116, 106, 96, 96, 96, 96} &&
              std::abs(decay_starts_ms - 2.0 * kTickMs) < 1e-6,
          "the decay starts after two ticks at full level: " + std::to_string(decay_starts_ms) + " ms");
    // SoundFont's decay falls 100 dB in its time. It reaches the sustain's 4.86 dB after about 3 ticks.
    const double sustain_ms = std::pow(2.0, slow_sf2.decay / 1200.0) * 1000.0 * 4.862 / 100.0;
    Check(std::abs(sustain_ms - 3.0 * kTickMs) < kTickMs,
          "the decay reaches the sustain within a tick of the driver's: " + std::to_string(sustain_ms) + " ms");

    // No attack, no hold and no decay: the level falls from full, from the first tick, linearly to 0 in the ticks of
    // the sustain's time. At half of those ticks, the voice plays (1/2)^2: -12.0 dB. SoundFont's decay falls 100 dB in
    // its time.
    const ntdlib::dse::EnvelopeValues fading = {.multiplier = 1,
                                                .attack_begin = 0,
                                                .attack_time = 0,
                                                .decay_time = 0,
                                                .sustain_level = 0x7F,
                                                .hold_time = 0,
                                                .sustain_time = 0x60,
                                                .release_time = 0x28};
    const std::optional<int32_t> fading_ticks = ntdlib::dse::EnvelopeTicks(1, 0x60, kTenMs);
    const std::vector<uint8_t> fading_levels = ntdlib::dse::EnvelopeLevels(fading, kTenMs, 1);
    Check(fading_ticks && *fading_ticks > 254 && fading_levels[0] == 126, "the level falls from the first tick");
    const Sf2Envelope fading_sf2 = ConvertEnvelope(fading, kTenMs);
    const SfzEnvelope fading_sfz = ConvertEnvelopeForSfz(fading, kTenMs);
    const double half_ms = fading_ticks ? *fading_ticks * kTickMs / 2.0 : 0.0;
    const double fading_db =
        -100.0 * (half_ms - fading_sfz.hold * 1000.0) / (std::pow(2.0, fading_sf2.decay / 1200.0) * 1000.0);
    Check(fading_sf2.sustain == 1440 && std::abs(fading_db + 12.04) < 3.0,
          "a fall from the first tick passes the driver's level at half its time within 3 dB: " +
              std::to_string(fading_db));
}

// The tick of 16.715 ms: each of the driver's stages takes fewer ticks, each a video frame long, and the envelopes'
// times follow the driver's.
void TestSlowTickEnvelopes()
{
    constexpr int kSlow = ntdlib::dse::Driver::kSlowTickMicroseconds;
    const ntdlib::dse::EnvelopeValues e = {.multiplier = 1,
                                           .attack_begin = 0,
                                           .attack_time = 0x30,
                                           .decay_time = 0x40,
                                           .sustain_level = 0x40,
                                           .hold_time = 0,
                                           .sustain_time = 0x7F,
                                           .release_time = 0x50};
    const std::optional<int32_t> ten = ntdlib::dse::EnvelopeTicks(1, 0x50, kTenMs);
    const std::optional<int32_t> slow = ntdlib::dse::EnvelopeTicks(1, 0x50, kSlow);
    Check(ten && slow && std::abs(*slow - *ten * 10000.0 / kSlow) <= 1.0, "a stage's ticks follow the tick");

    constexpr double kFrameMs = 1000.0 * 560190 / 33513982.0;
    const Sf2Envelope a = ConvertEnvelope(e, kTenMs);
    const Sf2Envelope b = ConvertEnvelope(e, kSlow);
    const auto ms = [](int timecents)
    {
        return std::pow(2.0, timecents / 1200.0) * 1000.0;
    };
    // The driver's release lasts the same number of ticks in either tick. The release's fit is the same against it.
    const double ten_ratio = ms(a.release) / (*ten * kTickMs);
    const double slow_ratio = ms(b.release) / (*slow * kFrameMs);
    Check(std::abs(slow_ratio / ten_ratio - 1.0) < 0.002 && a.release != b.release,
          "the release follows the driver's release in frames: " + std::to_string(ms(a.release)) + " and " +
              std::to_string(ms(b.release)) + " ms");
    Check(std::abs(ms(a.attack) - ms(b.attack)) < 2.0 * kFrameMs, "the attack keeps its time within two frames");
    Check(a.sustain == b.sustain, "the sustain doesn't depend on the tick");
    const SfzEnvelope sfz = ConvertEnvelopeForSfz(e, kSlow);
    Check(std::abs(sfz.release * 1000.0 - ms(b.release) * 0.6949) < 1.0, "SFZ's release from the same fit");
}

// A preset's LFO with a phase of 50 ms runs whole ticks, like the driver's: 5 ticks of 10 ms, or 2 of 16.715 ms. A
// phase shorter than a tick takes one tick. Waveform 0 takes two phases for a cycle.
void TestLfoTicks()
{
    PresetKey key;
    key.lfos[0] = {.type = 1, .output = 1, .waveform = 0, .amplitude = 100, .phase_ms = 50};
    key.lfos[1] = {.type = 1, .output = 1, .waveform = 0, .amplitude = 100, .phase_ms = 5};
    const std::vector<LfoShape> ten = PresetLfos(key, ntdlib::dse::Driver::kTickMicroseconds);
    const std::vector<LfoShape> slow = PresetLfos(key, ntdlib::dse::Driver::kSlowTickMicroseconds);
    Check(ten.size() == 2 && slow.size() == 2, "both LFOs");
    Check(ten.size() == 2 && ten[0].hz == 10.0 && ten[1].hz == 50.0, "10 ms: 5 ticks a phase, and one tick");
    Check(slow.size() == 2 && std::abs(slow[0].hz - 1e6 / (2.0 * 2 * 16'715)) < 1e-9 &&
              std::abs(slow[1].hz - 1e6 / (2.0 * 16'715)) < 1e-9,
          "16.715 ms: 2 ticks a phase, and one tick");

    // The oldest build's waveform 3 swings over twice the amplitude in four phases, the other builds' over the
    // amplitude in two.
    PresetKey triangle;
    triangle.lfos[0] = {.type = 1, .output = 1, .waveform = 3, .amplitude = 100, .phase_ms = 50};

    const std::vector<LfoShape> later = PresetLfos(triangle, ntdlib::dse::Driver::kTickMicroseconds);
    triangle.build = ntdlib::dse::Build::kOldest;
    const std::vector<LfoShape> oldest = PresetLfos(triangle, ntdlib::dse::Driver::kTickMicroseconds);

    Check(later.size() == 1 && oldest.size() == 1 && later[0].hz == 10.0 && oldest[0].hz == 5.0 &&
              oldest[0].depth == 2 * later[0].depth,
          "the oldest build's waveform 3: half the rate and twice the depth");
}

// The performer. Track 4 plays keys 57, 53 and 50 (octave 4 and keys 9, 5 and 2) at velocity 127, 16 ticks apart, on
// MIDI track 4. Tracks 0 to 3 loop back to their loops' starts. The settings give 48 ticks to a quarter note.
void TestPerform()
{
    const TestFiles test;
    const Performance p = Perform(test.Song());
    const std::vector<TrackEvent> ons = EventsOf(p, 4, EventKind::kNoteOn);
    std::vector<std::pair<uint32_t, int>> keys;
    for (const TrackEvent& e : ons)
    {
        keys.emplace_back(e.tick, e.key);
    }
    Check(keys == std::vector<std::pair<uint32_t, int>>{{0, 57}, {16, 53}, {32, 50}} &&
              std::ranges::all_of(ons, [](const TrackEvent& e) { return e.value == 127; }),
          "track 4's notes, keys and velocities");
    const std::vector<TrackEvent> reverb = EventsOf(p, 4, EventKind::kReverb);
    Check(!reverb.empty() && reverb[0].tick == 0 &&
              std::ranges::all_of(reverb, [](const TrackEvent& e) { return e.value == 0; }),
          "the driver has no reverb send: CC91 0 from the start");
    Check(std::ranges::all_of(p.tracks, ntdlib::testing::ReverbBeforeNotes),
          "every part: CC91 before its first note-on");
    Check(p.timebase == 48 && !p.tempo.empty(), "the timebase and the tempo");
    Check(p.loop.has_value() && !p.truncated, "the song loops");
    Check(!p.presets.empty() &&
              std::ranges::all_of(p.presets, [](const PresetKey& key) { return key.bank == files::kBankId; }),
          "the presets of the song's bank");

    // A sound effect plays on the first sequence of the pool. Effect 1 plays keys 48 and 52 at velocity 0x60, 24
    // ticks apart, and ends.
    const ntdlib::dse::SoundEffects effects = ntdlib::dse::SoundEffects::Parse(EffectsFile());
    SequenceFiles effect = test.Song();
    effect.song = nullptr;
    effect.effects = &effects;
    effect.effect = 1;
    const Performance fx = Perform(effect);
    const std::vector<TrackEvent> fx_ons = EventsOf(fx, 0, EventKind::kNoteOn);
    Check(fx_ons.size() == 2 && fx_ons[0].tick == 0 && fx_ons[0].key == 48 && fx_ons[0].value == 0x60 &&
              fx_ons[1].tick == 24 && fx_ons[1].key == 52 && !fx.loop && !fx.truncated,
          "a sound effect's notes");

    // An effect whose track ends more than 10 s after its last sound has died away: the two notes, a wait of 2000
    // ticks (20 s) and the end. The performance ends where the sound dies away. After a wait of 900 ticks (9 s), it
    // ends with the track.
    const auto ending = [](uint16_t wait)
    {
        Bytes track =
            files::Join({{1, 0, 0, 0},
                         {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                         files::Note(0x60, 0, 0, 0x18, 1),
                         {0x92, 0x18},
                         files::Note(0x60, 4, 0),
                         {0x92, 0x18, 0x93, static_cast<uint8_t>(wait), static_cast<uint8_t>(wait >> 8), 0x98}});
        return EffectOf(track);
    };
    const ntdlib::dse::SoundEffects late_effects = ending(2000);
    const ntdlib::dse::SoundEffects in_time_effects = ending(900);
    effect.effect = 0;
    effect.effects = &late_effects;
    const Performance late = Perform(effect);
    effect.effects = &in_time_effects;
    const Performance in_time = Perform(effect);
    Check(EventsOf(late, 0, EventKind::kNoteOn).size() == 2 && late.end_tick >= 48 && late.end_tick < 300 &&
              late.seconds < 3.0 && !late.truncated,
          "a track's end long after the last sound: the performance ends at the sound");
    Check(in_time.end_tick == 948 && !in_time.truncated, "a track's end within 10 s of it: the performance ends there");

    effect.effects = &effects;
    effect.effect = 0;
    const Performance refused = Perform(effect);
    Check(EventsOf(refused, 0, EventKind::kNoteOn).empty() &&
              refused.warnings == std::vector<std::string>{"the driver refuses the sound effect"},
          "an empty slot plays nothing");
}

// A song whose track 1 holds a note of 3000 ticks and then loops 50 ticks of waits, and whose track 2 plays a note,
// waits 1100 ticks, plays another note, waits `last` ticks and ends, without a loop. Track 1's passes repeat from the
// start, but track 2 hasn't gone round a loop before it ends. The song then holds track 1's note. It ends 10 s after
// its last change, the note at tick 1100. At 120 beats a minute and 48 ticks a beat, a tick takes 10.4167 ms of the
// driver's nominal time, and 10.4156 ms of the time that kTickMs gives. 10 s therefore comes 960.09 ticks after tick
// 1100, in tick 2061. A wait of 50 ticks ends track 2 in the tick that ends one of track 1's passes.
// With the tick of 16.715 ms, the driver's ticks come once a video frame, and a sequence's ticks keep their times: the
// MIDI tempo follows the driver's tick against its nominal length.
void TestSlowTick()
{
    const TestFiles test;
    const Performance ten = Perform(test.Song());
    const Performance slow = Perform(test.Song(), {.tick_microseconds = ntdlib::dse::Driver::kSlowTickMicroseconds});
    constexpr double kFrameMs = 1000.0 * 560190 / 33513982.0;
    Check(ten.tick_microseconds == 10000 && slow.tick_microseconds == 16715, "the performance keeps its tick");
    Check(EventsOf(slow, 4, EventKind::kNoteOn).size() == EventsOf(ten, 4, EventKind::kNoteOn).size() &&
              EventsOf(slow, 4, EventKind::kNoteOn)[1].tick == 16,
          "the notes keep their ticks");
    // A tick of the sequence takes tempo / timebase microseconds of the driver's nominal ticks.
    const double ten_bpm = ten.tempo.at(0).bpm * kTickMs / 10.0;
    const double slow_bpm = slow.tempo.at(0).bpm * kFrameMs / 16.715;
    Check(std::abs(ten_bpm - slow_bpm) < 1e-9, "the tempo follows the tick: " + std::to_string(ten.tempo[0].bpm) +
                                                   " and " + std::to_string(slow.tempo[0].bpm));
    Check(std::abs(ten.seconds - slow.seconds) < 2.0 * kFrameMs / 1000.0,
          "the length keeps its time within two frames: " + std::to_string(ten.seconds) + " and " +
              std::to_string(slow.seconds) + " s");
}

// With every voice held (dse::HeldVoicesOf), the test song's notes start no voice: track 4 writes no note.
void TestHeldVoices()
{
    const TestFiles test;
    const Performance free = Perform(test.Song());
    const Performance held = Perform(test.Song(), {.held_voices = 0xFFFF});
    Check(!EventsOf(free, 4, EventKind::kNoteOn).empty() && EventsOf(held, 4, EventKind::kNoteOn).empty(),
          "the held voices play no note");
    Check(held.unstarted.size() > free.unstarted.size(), "the notes go unstarted");
}

void TestHeldSound()
{
    const TestFiles test;
    const Bytes select = {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40};
    for (const uint8_t last : {uint8_t{0x18}, uint8_t{0x32}})
    {
        const ntdlib::dse::Song song = ntdlib::dse::Song::Parse(files::SongFile(
            {files::Join({{0, 0, 0, 0, 0xA4, 0x78, 0x98}}),
             files::Join({{1, 1, 0, 0}, select, files::Note(0x60, 0, 0, 3000, 2), {0x99, 0x92, 0x32, 0x98}}),
             files::Join({{2, 2, 0, 0},
                          select,
                          files::Note(0x60, 4, 0, 0x18, 1),
                          {0x93, 0x4C, 0x04},
                          files::Note(0x60, 7, 0),
                          {0x92, last, 0x98}})}));
        SequenceFiles files = test.Song();
        files.song = &song;
        const Performance p = Perform(files);
        std::vector<uint32_t> ticks;
        for (const TrackEvent& e : EventsOf(p, 2, EventKind::kNoteOn))
        {
            ticks.push_back(e.tick);
        }
        const std::string wait = " (a last wait of " + std::to_string(last) + " ticks)";
        Check(ticks == std::vector<uint32_t>{0, 1100},
              "a track without a loop plays on while another holds a note" + wait);
        Check(p.holds && !p.loop && p.end_tick == 2061 && !p.truncated,
              "the held note ends the song 10 s after the last change" + wait);
    }
}

// The conversions of the song and of the sound effect.
void TestConvert()
{
    const TestFiles test;
    const Conversion c = ConvertSequence(test.Song(), "song", {}, kProgram);
    CheckFiles(c, "the song");
    // Program 3 plays wave 5. The main bank has no wave 5.
    Check(c.warnings == std::vector<std::string>{"w32512_5: no bank holds the wave's samples"},
          "a warning for the wave without samples alone");

    // The PSG's timer steps it once a period, 16 samples of its wave: the zone plays at a PCM wave's rate of the same
    // timer, 16 times the step's rate.
    const std::vector<PresetZone> two = PresetZones(test.bank, {.bank = files::kBankId, .program = 2});
    if (two.size() == 2)
    {
        PresetZone pcm = two[0];
        pcm.format = 0;
        const ZoneTuning psg_tuning = TuningOf(two[0], ntdlib::sequence_export::kPsgSampleRate);
        const ZoneTuning pcm_tuning = TuningOf(pcm, ntdlib::sequence_export::kPsgSampleRate);
        Check(std::abs((psg_tuning.coarse * 100 + psg_tuning.fine) - (pcm_tuning.coarse * 100 + pcm_tuning.fine)) <= 1,
              "the PSG's tuning");
    }

    // Program 1's first zone: a volume of 112 and a pan of 0x20. (112 / 127)^2 = 0.77775, and the pan's gain against
    // the centre's is hypot(32, 96) / hypot(64, 64) = 1.11803.
    const std::vector<PresetZone> one = PresetZones(test.bank, {.bank = files::kBankId, .program = 1});
    Check(!one.empty() && std::abs(ZoneLevel(one[0]) - 0.86955) < 1e-4, "a zone's level with its pan");

    const ntdlib::dse::SoundEffects effects = ntdlib::dse::SoundEffects::Parse(EffectsFile());
    SequenceFiles effect = test.Song();
    effect.song = nullptr;
    effect.effects = &effects;
    effect.effect = 1;
    const Conversion fx = ConvertSequence(effect, "fx_001", {}, kProgram);
    CheckFiles(fx, "the sound effect");
    const std::string sf2(fx.sf2.begin(), fx.sf2.end());
    Check(sf2.find("Converted by xyz2midi from sound effect fx_001.") != std::string::npos, "the SoundFont's comment");
}

// A note that another note cuts rings on in its release where another note sounds on its part (CutTrack). The release
// of 8 ticks of keys 64 and 65 counts. A release of no ticks doesn't.
void TestCuts()
{
    const Bytes track = CutTrack();
    TestFiles test;
    const Conversion c = ConvertEffect(test, track);
    CheckFiles(c, "the cut");
    const std::vector<std::pair<uint32_t, int>> offs = NoteOffs(c.performance, 0);
    Check(std::ranges::count_if(offs, [](const auto& off) { return off.first == 12; }) == 1,
          "key 67 cuts a note at tick 12");
    Check(c.performance.approximations.contains(kCut) && c.performance.approximations.at(kCut) == 1,
          "the cut rings on in its release");

    test.bank.instruments->programs.at(1)->splits.at(1)[0x2E] = 0;
    const Conversion quick = ConvertEffect(test, track);
    Check(NoteOffs(quick.performance, 0) == offs && !quick.performance.approximations.contains(kCut),
          "a release of no ticks doesn't count");
}

// dse::Player's render of the song or the sound effect of `files`: the samples of each of the driver's ticks from the
// start, `ticks` of them.
std::vector<std::vector<ntdlib::ntr::SoundOutput>> TickRenders(const SequenceFiles& files, int ticks)
{
    ntdlib::dse::Player player;
    player.LoadBanks(files);
    player.Start(files);

    std::vector<std::vector<ntdlib::ntr::SoundOutput>> renders(static_cast<std::size_t>(ticks));
    for (std::vector<ntdlib::ntr::SoundOutput>& out : renders)
    {
        player.RunTick(out);
    }

    return renders;
}

// The ticks of the driver from the start of the song or the sound effect of `files`, `ticks` of them, with whether
// dse::Player's render is silent in each: every sample at the bias.
std::vector<bool> SilentTicks(const SequenceFiles& files, int ticks)
{
    std::vector<bool> silent;
    for (const std::vector<ntdlib::ntr::SoundOutput>& out : TickRenders(files, ticks))
    {
        const auto at_bias = [](const ntdlib::ntr::SoundOutput& s)
        {
            return s.left == 0x200 && s.right == 0x200;
        };
        silent.push_back(std::ranges::all_of(out, at_bias));
    }

    return silent;
}

// The ticks of the driver from a sound effect's start (SilentTicks).
std::vector<bool> SilentTicks(const TestFiles& test, const ntdlib::dse::SoundEffects& effects, int ticks)
{
    SequenceFiles effect = test.Song();
    effect.song = nullptr;
    effect.effects = &effects;
    return SilentTicks(effect, ticks);
}

// The level of each of the driver's ticks of a sound effect in dB: the RMS of dse::Player's render about the bias,
// both channels.
std::vector<double> TickLevels(const TestFiles& test, const ntdlib::dse::SoundEffects& effects, int ticks)
{
    SequenceFiles effect = test.Song();
    effect.song = nullptr;
    effect.effects = &effects;
    std::vector<double> levels;
    for (const std::vector<ntdlib::ntr::SoundOutput>& out : TickRenders(effect, ticks))
    {
        double sum = 0.0;
        for (const ntdlib::ntr::SoundOutput& s : out)
        {
            sum += std::pow(s.left - 0x200, 2) + std::pow(s.right - 0x200, 2);
        }
        levels.push_back(sum > 0.0 ? 10.0 * std::log10(sum / (2.0 * static_cast<double>(out.size()))) : -200.0);
    }

    return levels;
}

// The driver's ticks of dse::Player's render of a sound effect of `test` that plays `track`, `ticks` of them.
std::vector<std::vector<ntdlib::ntr::SoundOutput>> EffectRenders(const TestFiles& test, const Bytes& track, int ticks)
{
    const ntdlib::dse::SoundEffects effects = EffectOf(track);
    SequenceFiles effect = test.Song();
    effect.song = nullptr;
    effect.effects = &effects;
    return TickRenders(effect, ticks);
}

constexpr char kPhase[] = "note over a sounding note of its key and wave (their sum depends on their phase)";
constexpr char kExcusedStrike[] = "note that the driver starts in only one of two passes (repeats play the loop's)";

// The index in dse::Player's render of a sound effect of `test` that plays `track`, over the driver's first `ticks`
// ticks, of the first sample that differs from `other`'s render, or from the bias without `other`.
std::size_t FirstDifference(const TestFiles& test, const Bytes& track, const Bytes* other, int ticks)
{
    const auto render = [&](const Bytes& played)
    {
        std::vector<ntdlib::ntr::SoundOutput> samples;
        for (const std::vector<ntdlib::ntr::SoundOutput>& out : EffectRenders(test, played, ticks))
        {
            samples.insert(samples.end(), out.begin(), out.end());
        }
        return samples;
    };

    const std::vector<ntdlib::ntr::SoundOutput> samples = render(track);
    const std::vector<ntdlib::ntr::SoundOutput> base =
        other != nullptr ? render(*other)
                         : std::vector<ntdlib::ntr::SoundOutput>(samples.size(), {.left = 0x200, .right = 0x200});
    for (std::size_t i = 0; i < std::min(samples.size(), base.size()); i++)
    {
        if (samples[i].left != base[i].left || samples[i].right != base[i].right)
        {
            return i;
        }
    }

    return samples.size();
}

// Two voices of one wave at one pitch add by the phase between them. Program 0's split plays the PSG at duty 3 here,
// from full level at once, with a long release. A note of key 52 releases 2 ticks before a second note of the same key,
// 23 or 24 of the driver's ticks after the first. The second voice starts while the first still sounds. The driver
// starts each voice on one of the ARM7's frames of 2,728 * 64 clocks, 170.5 samples each. dse::Player's render anchors
// the phase: the second voice starts 46 or 48 frames after the first, and the loudest of the driver's ticks over the
// two voices differ by more than 5 dB between the two gaps. The MIDI file starts each note at its tick's time, and MIDI
// can't hold the phase. The approximations list the second note in both. A second note of another key, or one after the
// first voice has ended, adds by its power, and the approximations don't list it. So does a second note at velocity 32,
// whose hardware volume lies more than 20 dB under the first voice's: in dse::Player's render, the loudest ticks of the
// two gaps differ by under 1 dB, and the approximations don't list it.
void TestPhaseOfDoubledVoices()
{
    TestFiles test;
    std::span<uint8_t> split = test.bank.instruments->programs.at(0)->splits.at(0);
    split[ntdlib::dse::SplitView::kWave] = 3;
    split[ntdlib::dse::SplitView::kKeyGroup] = 2;
    split[ntdlib::dse::SplitView::kAttackTime] = 0;
    split[ntdlib::dse::SplitView::kReleaseTime] = 0x50;
    const auto track_of = [](uint8_t gap, int second_key, bool second_note, uint8_t velocity = 0x7F)
    {
        return files::Join({{1, 0, 0, 0},
                            {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                            files::Note(0x7F, 4, 0, static_cast<uint32_t>(gap - 2), 1),
                            {0x92, gap},
                            second_note ? files::Note(velocity, second_key, 0, static_cast<uint32_t>(gap - 2), 1)
                                        : Bytes{0x92, static_cast<uint8_t>(gap - 2)},
                            {0x92, 0x60, 0x98}});
    };

    // Samples of the ARM7's frame: 2,728 * 64 system clocks, and 1,024 clocks a sample.
    constexpr double kFrameSamples = 2728.0 * 64.0 / 1024.0;
    std::vector<double> peaks;
    for (const uint8_t gap : {uint8_t{23}, uint8_t{24}})
    {
        const Bytes track = track_of(gap, 4, true);
        const Bytes alone = track_of(gap, 4, false);
        const std::size_t first = FirstDifference(test, track, nullptr, 60);
        const std::size_t second = FirstDifference(test, track, &alone, 60);
        const double frames = static_cast<double>(second - first) / kFrameSamples;
        const int expected = gap == 23 ? 46 : 48;
        Check(std::abs(frames - expected) < 0.01, "dse::Player: the second voice starts " + std::to_string(frames) +
                                                      " frames after the first, " + std::to_string(expected) +
                                                      " expected");

        const std::vector<double> levels = TickLevels(test, EffectOf(track), 60);
        peaks.push_back(*std::max_element(levels.begin() + gap + 4, levels.begin() + gap + 10));

        const Conversion c = ConvertEffect(test, track);
        Check(c.performance.approximations.contains(kPhase) && c.performance.approximations.at(kPhase) == 1,
              "a second note " + std::to_string(gap) + " ticks after the first lists the phase");
    }
    Check(std::abs(peaks[0] - peaks[1]) > 5.0,
          "dse::Player: the two voices' sum depends on their phase: " + std::to_string(peaks[0]) + " and " +
              std::to_string(peaks[1]) + " dB");

    Check(!ConvertEffect(test, track_of(24, 5, true)).performance.approximations.contains(kPhase),
          "a second note of another key adds by its power");

    std::vector<double> quiet_peaks;
    for (const uint8_t gap : {uint8_t{23}, uint8_t{24}})
    {
        const std::vector<double> levels = TickLevels(test, EffectOf(track_of(gap, 4, true, 0x20)), 60);
        quiet_peaks.push_back(*std::max_element(levels.begin() + gap + 4, levels.begin() + gap + 10));
        Check(!ConvertEffect(test, track_of(gap, 4, true, 0x20)).performance.approximations.contains(kPhase),
              "a quiet second note " + std::to_string(gap) + " ticks after the first doesn't list the phase");
    }
    Check(std::abs(quiet_peaks[0] - quiet_peaks[1]) < 1.0,
          "dse::Player: a quiet second voice moves the sum by under 1 dB: " + std::to_string(quiet_peaks[0]) + " and " +
              std::to_string(quiet_peaks[1]) + " dB");
    split[ntdlib::dse::SplitView::kReleaseTime] = 0x10;
    Check(!ConvertEffect(test, track_of(24, 4, true)).performance.approximations.contains(kPhase),
          "a second note after the first voice has ended doesn't list the phase");
}

// The driver's tick in which an event of `p` at `tick` and `after` plays, at the performance's first tempo.
int DriverTickOf(const Performance& p, uint32_t tick, double after)
{
    const double ms_per_tick = 60000.0 / p.tempo.at(0).bpm / p.timebase;
    return static_cast<int>(std::lround((tick + after) * ms_per_tick / kTickMs));
}

// The keys and velocities of the notes that `p` lists as never started.
std::vector<std::pair<int, int>> UnstartedKeys(const Performance& p)
{
    std::vector<std::pair<int, int>> keys;
    for (const UnstartedNote& note : p.unstarted)
    {
        keys.emplace_back(note.key, note.velocity);
    }

    return keys;
}

// The driver sets a voice up on its hardware channel at the end of its tick. A second note of the same key in the
// same tick releases the first note's voice before then. dse::Player's render of the two notes is the render of the
// second note alone, sample for sample, and the render of the first note alone isn't silent. The MIDI file holds the
// second note only, and the first is listed as never started.
void TestDoubledNote()
{
    const TestFiles test;
    const auto track_of = [](bool first, bool second)
    {
        return files::Join({{1, 0, 0, 0},
                            {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                            first ? files::Note(0x7F, 4, 0, 0x18, 1) : Bytes{},
                            second ? files::Note(0x60, 4, 0, 0x18, 1) : Bytes{},
                            {0x92, 0x60, 0x98}});
    };
    const Bytes doubled = track_of(true, true);
    const Bytes first = track_of(true, false);
    const Bytes second = track_of(false, true);

    const std::size_t samples = FirstDifference(test, doubled, &doubled, 80); // the render's length
    const Conversion c = ConvertEffect(test, doubled);

    Check(FirstDifference(test, doubled, &second, 80) == samples,
          "dse::Player: two notes of a key in one tick play as the second alone");
    Check(FirstDifference(test, first, nullptr, 80) < samples, "dse::Player: the first note alone sounds");
    const std::vector<TrackEvent> ons = EventsOf(c.performance, 0, EventKind::kNoteOn);
    Check(ons.size() == 1 && ons[0].tick == 0 && ons[0].key == 52 && ons[0].value == 0x60,
          "the MIDI file holds the second note only");
    Check(UnstartedKeys(c.performance) == std::vector<std::pair<int, int>>{{52, 0x7F}} &&
              c.performance.unstarted[0].tick == 0,
          "the first note never starts");
    CheckFiles(c, "the doubled note");
}

// A note of one tick ends where the sequence's next tick releases it. At 250 beats a minute and 48 ticks a beat, a
// tick takes 5 ms, and the driver runs two of the sequence's ticks in most of its ticks of 10.4 ms. A note whose
// release comes in the driver's tick that starts it never plays. Eight notes of one tick, 49 ticks apart: dse::Player's
// render sounds after the driver's tick of each MIDI note, and nowhere else. The other notes are listed as never
// started. Program 0 takes a square pitch LFO, and the approximations list its waveform once for each note that starts.
void TestOneTickNotes()
{
    TestFiles test;
    std::array<uint8_t, 0x10>& lfo = test.bank.instruments->programs.at(0)->lfos.at(0);
    lfo = {0x00, 1, ntdlib::sequence_export::dse::kPitchOutput, 1};
    xsflib::StoreLe32(&lfo[4], 100);
    xsflib::StoreLe16(&lfo[8], 100);
    std::vector<Bytes> parts = {{1, 0, 0, 0}, {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40, 0xA4, 0xFA}};
    for (int n = 0; n < 8; n++)
    {
        parts.push_back(files::Note(0x7F, 4, 0, 1, 1));
        parts.push_back({0x92, 49});
    }
    parts.push_back({0x98});
    Bytes track;
    for (const Bytes& part : parts)
    {
        track.insert(track.end(), part.begin(), part.end());
    }
    constexpr int kTicks = 220;

    const std::vector<bool> silent = SilentTicks(test, EffectOf(track), kTicks);
    const Conversion c = ConvertEffect(test, track);

    // Each burst of sound starts one or two of the driver's ticks after the tick that set it up.
    std::vector<int> bursts;
    for (int t = 1; t < kTicks; t++)
    {
        if (!silent[static_cast<std::size_t>(t)] && silent[static_cast<std::size_t>(t - 1)])
        {
            bursts.push_back(t);
        }
    }
    const std::vector<TrackEvent> ons = EventsOf(c.performance, 0, EventKind::kNoteOn);
    const auto burst_after = [&](const TrackEvent& e)
    {
        const int tick = DriverTickOf(c.performance, e.tick, e.after);
        return std::ranges::any_of(bursts, [tick](int b) { return b >= tick + 1 && b <= tick + 2; });
    };
    Check(bursts.size() >= 1 && bursts.size() < 8,
          "dse::Player: " + std::to_string(bursts.size()) + " of the 8 notes sound");
    Check(ons.size() == bursts.size() && std::ranges::all_of(ons, burst_after),
          "the MIDI file holds the notes that sound: " + std::to_string(ons.size()));
    Check(c.performance.unstarted.size() == 8 - ons.size() &&
              std::ranges::all_of(c.performance.unstarted, [](const UnstartedNote& n) { return n.length == 1; }),
          "the other notes never start");
    const auto square =
        c.performance.approximations.find("LFO waveform other than a triangle (a triangle in SoundFont)");
    Check(square != c.performance.approximations.end() && square->second == ons.size(),
          "the approximations count the notes that start: " +
              std::to_string(square != c.performance.approximations.end() ? square->second : 0));
}

// Key groups 1 and 2 take voice 8 only here, and key group 1's priority, 8, is above key group 2's, 4. A note of
// program 1 takes the voice of a note of program 2 from the same tick before the driver sets it up. dse::Player's
// render of the two notes is the render of the second note alone, and the first note alone sounds. The MIDI file holds
// the second note only, and the first is listed as never started. Notes 4 ticks apart both play.
void TestTakenVoice()
{
    TestFiles test;
    std::vector<std::array<uint8_t, 8>>& groups = test.bank.instruments->key_groups;
    groups.at(1)[4] = 8;
    groups.at(1)[5] = 8;
    groups.at(2)[5] = 8;
    const auto track_of = [](bool first, bool second, uint8_t gap)
    {
        return files::Join({{1, 0, 0, 0},
                            {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x02, 0xE0, 0x7F, 0xE8, 0x40},
                            first ? files::Note(0x7F, 4, -1, 0x30, 1) : Bytes{},
                            first && gap > 0 ? Bytes{0x92, gap} : Bytes{},
                            {0xAC, 0x01},
                            second ? files::Note(0x60, 7, first ? 0 : -1, 0x30, 1) : Bytes{},
                            {0x92, 0x60, 0x98}});
    };
    const Bytes chord = track_of(true, true, 0);
    const Bytes first = track_of(true, false, 0);
    const Bytes second = track_of(false, true, 0);

    const std::size_t samples = FirstDifference(test, chord, &chord, 80); // the render's length
    const Conversion c = ConvertEffect(test, chord);
    const Conversion apart = ConvertEffect(test, track_of(true, true, 4));

    Check(FirstDifference(test, chord, &second, 80) == samples,
          "dse::Player: the chord plays as the second note alone");
    Check(FirstDifference(test, first, nullptr, 80) < samples, "dse::Player: the first note alone sounds");
    const std::vector<TrackEvent> ons = EventsOf(c.performance, 0, EventKind::kNoteOn);
    Check(ons.size() == 1 && ons[0].key == 43 && ons[0].value == 0x60, "the MIDI file holds the second note only");
    Check(UnstartedKeys(c.performance) == std::vector<std::pair<int, int>>{{40, 0x7F}} &&
              !c.performance.approximations.contains(kCut),
          "the first note never starts, and rings in no release");
    Check(EventsOf(apart.performance, 0, EventKind::kNoteOn).size() == 2 && apart.performance.unstarted.empty(),
          "notes 4 ticks apart both play");
    CheckFiles(c, "the taken voice");
}

// The last of the driver's ticks in which two renders differ, or -1 where none does.
int LastDifferentTick(const std::vector<std::vector<ntdlib::ntr::SoundOutput>>& a,
                      const std::vector<std::vector<ntdlib::ntr::SoundOutput>>& b)
{
    const auto same = [](const ntdlib::ntr::SoundOutput& x, const ntdlib::ntr::SoundOutput& y)
    {
        return x.left == y.left && x.right == y.right;
    };
    for (int t = static_cast<int>(std::min(a.size(), b.size())) - 1; t >= 0; t--)
    {
        const auto k = static_cast<std::size_t>(t);
        if (!std::ranges::equal(a[k], b[k], same))
        {
            return t;
        }
    }

    return -1;
}

// A note that never starts, whose voice it took from a note that sounds. Key group 1 allows a channel one voice here.
// Key 48 of program 0 holds the part. Key 64 of program 1 sounds in key group 1, and key 67 of the group takes its
// voice for one tick, at 250 beats a minute. Where the driver runs key 67's release in the tick that starts it, the
// note never starts. dse::Player's render anchors what the console does with key 64: from 2 of the driver's ticks after
// key 67's tick, the render is key 48's alone, where key 64 without key 67 sounds on. The console stops key 64. The
// MIDI file takes back key 67's note-on, whose exclusive class cut key 64, and key 64 rings on in its release under key
// 48. The approximations list the cut. Where key 67 starts, its note-on cuts key 64, and they list nothing.
void TestTakerThatNeverStarts()
{
    TestFiles test;
    test.bank.instruments->key_groups.at(1)[2] = 1;
    const auto track_of = [](bool held, bool taker, uint8_t gap)
    {
        return files::Join({{1, 0, 0, 0},
                            {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40, 0xA4, 0xFA},
                            files::Note(0x7F, 0, 0, 200, 1),
                            {0xAC, 0x01},
                            held ? files::Note(0x7F, 4, 1, 200, 1) : Bytes{},
                            {0x92, gap},
                            taker ? files::Note(0x7F, 7, 0, 1, 1) : Bytes{},
                            {0x92, 0xC8, 0x98}});
    };
    constexpr int kTicks = 120;

    int never = 0;
    int started = 0;
    for (uint8_t gap = 40; gap < 46; gap++)
    {
        const Conversion c = ConvertEffect(test, track_of(true, true, gap));
        const Performance& p = c.performance;
        const bool unstarted = std::ranges::any_of(p.unstarted, [](const UnstartedNote& n) { return n.key == 67; });
        const auto cut = p.approximations.find(kCut);
        const uint32_t cuts = cut != p.approximations.end() ? cut->second : 0;
        if (!unstarted)
        {
            started++;
            Check(cuts == 0, "a taker that starts cuts the held note in the MIDI file, and nothing is listed");
            continue;
        }

        never++;
        const auto all = EffectRenders(test, track_of(true, true, gap), kTicks);
        const auto held_alone = EffectRenders(test, track_of(true, false, gap), kTicks);
        const auto part_alone = EffectRenders(test, track_of(false, false, gap), kTicks);
        const int taken = DriverTickOf(p, gap, 0.0);
        Check(LastDifferentTick(all, part_alone) <= taken + 2 && LastDifferentTick(held_alone, part_alone) > taken + 10,
              "dse::Player: the console stops the held note where the taker that never starts takes its voice");
        Check(cuts == 1, "the approximations list the held note that rings on, gap " + std::to_string(gap));
    }
    Check(never > 0 && started > 0, "some takers start, and some never do");
}

// Two takers in one tick. Key group 1 takes voice 8 only, and allows a channel one voice. Key 48 of program 0 holds
// the part, and key 64 of program 1 sounds in key group 1. At tick 40, key 67 of the group takes key 64's voice, and
// key 65 of the group takes key 67's voice in the same tick. Key 67 never starts. dse::Player's render anchors what
// the console does with key 64. From 2 of the driver's ticks after the take, the render is that of key 48 and key 65
// without key 64. Without the takers, key 64 sounds on. The console stops key 64. The MIDI file takes back key 67's
// note-on, and key 65's note-on cuts key 64 in key 67's place. Key 65 shares key 64's part and preset, and the
// approximations list no cut.
void TestTwoTakersInOneTick()
{
    TestFiles test;
    std::array<uint8_t, 8>& group = test.bank.instruments->key_groups.at(1);
    group[2] = 1;
    group[4] = 8;
    group[5] = 8;
    const auto track_of = [](bool held, bool takers)
    {
        return files::Join({{1, 0, 0, 0},
                            {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                            files::Note(0x7F, 0, 0, 200, 1),
                            {0xAC, 0x01},
                            held ? files::Note(0x7F, 4, 1, 200, 1) : Bytes{},
                            {0x92, 40},
                            takers ? files::Note(0x7F, 7, held ? 0 : 1, 100, 1) : Bytes{},
                            takers ? files::Note(0x7F, 5, 0, 100, 1) : Bytes{},
                            {0x92, 0xC8, 0x98}});
    };
    constexpr int kTicks = 120;

    const auto all = EffectRenders(test, track_of(true, true), kTicks);
    const auto held_alone = EffectRenders(test, track_of(true, false), kTicks);
    const auto takers_alone = EffectRenders(test, track_of(false, true), kTicks);
    const Conversion c = ConvertEffect(test, track_of(true, true));
    const Performance& p = c.performance;
    const int taken = DriverTickOf(p, 40, 0.0);

    Check(LastDifferentTick(all, takers_alone) <= taken + 2 && LastDifferentTick(held_alone, takers_alone) > taken + 10,
          "dse::Player: the console stops key 64 where the takers take its voice");
    const std::vector<TrackEvent> ons = EventsOf(p, 0, EventKind::kNoteOn);
    Check(UnstartedKeys(p) == std::vector<std::pair<int, int>>{{67, 0x7F}} && ons.size() == 3 && ons[2].key == 65,
          "key 67 never starts, and key 65 plays");
    Check(!p.approximations.contains(kCut), "key 65's exclusive class cuts key 64, and no cut is listed");
    CheckFiles(c, "two takers in one tick");
}

// Two keys of a key group that allows a channel one voice, in one tick on one channel. Key group 1 takes voices 8 to
// 15. Key 64 starts first, and key 67 finds no voice of the group that ranks below it: the voice of key 64 started in
// the same tick. The driver keeps key 64 in both forms of dse::kKeyGroupOverflow, and the two keys sound together.
// dse::Player's render of the two differs from that of each key alone. The MIDI file holds both notes, on two parts:
// the group's exclusive class would cut key 64 on a shared part (PresetZone::exclusive_class). Key 65 of the group
// starts 4 ticks later and takes the voice of one of them. It goes to that note's part, the class cuts that note there,
// and no cut is listed.
void TestKeyGroupNotesOfOneTick()
{
    TestFiles test;
    std::array<uint8_t, 8>& group = test.bank.instruments->key_groups.at(1);
    group[2] = 1;
    group[4] = 8;
    group[5] = 15;
    const auto track_of = [](bool first, bool second, bool later)
    {
        return files::Join({{1, 0, 0, 0},
                            {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x01, 0xE0, 0x7F, 0xE8, 0x40},
                            first ? files::Note(0x7F, 4, 1, 100, 1) : Bytes{},
                            second ? files::Note(0x7F, 7, first ? 0 : 1, 100, 1) : Bytes{},
                            later ? Bytes{0x92, 4} : Bytes{},
                            later ? files::Note(0x7F, 5, 0, 100, 1) : Bytes{},
                            {0x92, 0xC8, 0x98}});
    };
    const Bytes both = track_of(true, true, false);
    const Bytes first = track_of(true, false, false);
    const Bytes second = track_of(false, true, false);

    const std::size_t samples = FirstDifference(test, both, &both, 80); // the render's length
    Check(FirstDifference(test, both, &first, 80) < samples && FirstDifference(test, both, &second, 80) < samples,
          "dse::Player: keys 64 and 67 sound together");

    for (const xsflib::KnownBugSetting bugs : {xsflib::KnownBugSetting::kFollowMode, xsflib::KnownBugSetting::kFix})
    {
        const std::string form = bugs == xsflib::KnownBugSetting::kFix ? "the fixed form" : "the console's form";
        const Conversion c = ConvertEffect(test, both, {.known_bugs = bugs});
        const std::vector<TrackEvent> ons = EventsOf(c.performance, 0, EventKind::kNoteOn);
        Check(ons.size() == 2 && ons[0].key != ons[1].key && ons[0].part != ons[1].part &&
                  c.performance.unstarted.empty(),
              form + ": keys 64 and 67 play on two parts");
        CheckFiles(c, form + ", two keys of a one-voice group in one tick");

        const Conversion taker = ConvertEffect(test, track_of(true, true, true), {.known_bugs = bugs});
        const Performance& p = taker.performance;
        const std::vector<TrackEvent> starts = EventsOf(p, 0, EventKind::kNoteOn);
        const std::vector<TrackEvent> ends = EventsOf(p, 0, EventKind::kNoteOff);
        const bool on_cut_part =
            starts.size() == 3 && std::ranges::any_of(ends,
                                                      [&](const TrackEvent& off)
                                                      {
                                                          return off.tick == starts[2].tick && off.note != starts[2].note &&
                                                                 off.part == starts[2].part;
                                                      });
        Check(on_cut_part && !p.approximations.contains(kCut),
              form + ": key 65 takes a voice of the two, and goes to the part of the note that it cuts");
        CheckFiles(taker, form + ", a later note of the group");
    }
}

// A song that reaches dse::kKeyGroupOverflow (files::KeyGroupOverflowSong), with key group 2 on voice 15, the last of
// key group 1's range. The DS's later build plays it on the player with 16 voices, and the revolution build on the
// driver alone with SSD's 64 voices. By default the conversion plays the bug as the game does: track 2's second split
// takes track 1's voice in the tick that starts track 1's note. The MIDI file leaves that note out and lists it as
// never started. PerformOptions::known_bugs of kFix plays the fix, and the MIDI file contains both notes.
void TestKeyGroupOverflow()
{
    const files::KeyGroupOverflowFiles overflow = files::KeyGroupOverflowSong(15);
    const ntdlib::dse::Song song = ntdlib::dse::Song::Parse(overflow.song);
    const ntdlib::dse::WaveBank bank = ntdlib::dse::WaveBank::Parse(overflow.bank);
    const ntdlib::dse::WaveBank main_bank = ntdlib::dse::WaveBank::Parse(files::MainBankFile());
    const SequenceFiles song_files = {.song = &song, .banks = {&bank}, .main_bank = &main_bank};
    using ntdlib::dse::Build;
    using ntdlib::dse::Driver;
    for (const auto& [build, tick] : {std::pair{Build::kLater, Driver::kTickMicroseconds},
                                      std::pair{Build::kRevolution, Driver::kRevolutionTickMicroseconds}})
    {
        const std::string name = build == Build::kLater ? "the later build" : "the revolution build";

        const Conversion played =
            ConvertSequence(song_files, "bgm0156", {.build = build, .tick_microseconds = tick}, kProgram);
        const Conversion fixed = ConvertSequence(
            song_files, "bgm0156",
            {.build = build, .tick_microseconds = tick, .known_bugs = xsflib::KnownBugSetting::kFix}, kProgram);

        const Performance& p = played.performance;
        const Performance& f = fixed.performance;
        Check(EventsOf(p, 1, EventKind::kNoteOn).empty() && EventsOf(p, 2, EventKind::kNoteOn).size() == 1 &&
                  UnstartedKeys(p).size() == 1,
              name + ": the console's form leaves track 1's note out");
        Check(EventsOf(f, 1, EventKind::kNoteOn).size() == 1 && EventsOf(f, 2, EventKind::kNoteOn).size() == 1 &&
                  f.unstarted.empty(),
              name + ": the fixed form writes track 1's note");
        Check(p.fixed_bugs.empty(), name + ": the console's form lists no fix");
        Check(f.fixed_bugs.size() == 1 && f.fixed_bugs[0].id == ntdlib::dse::kKeyGroupOverflow.id,
              name + ": the fixed form lists the fix of the key group's overflow");
        CheckFiles(played, name + ", the console's form");
        CheckFiles(fixed, name + ", the fixed form");
    }
}

// A track that ends in the tick of its last note frees the note's voices there. The driver still sets the voice up,
// at the volume that the voice's last note left it: 0 for a voice that hasn't played. dse::Player's render is silent.
// The MIDI file holds no note, and the note is listed as never started.
void TestNoteAtTrackEnd()
{
    const TestFiles test;
    const Bytes track = files::Join({{1, 0, 0, 0},
                                     {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                                     files::Note(0x7F, 4, 0, 0x18, 1),
                                     {0x98}});

    const std::size_t samples = FirstDifference(test, track, &track, 40); // the render's length
    const Conversion c = ConvertEffect(test, track);

    Check(FirstDifference(test, track, nullptr, 40) == samples, "dse::Player: the note at the track's end is silent");
    Check(EventsOf(c.performance, 0, EventKind::kNoteOn).empty() &&
              UnstartedKeys(c.performance) == std::vector<std::pair<int, int>>{{52, 0x7F}},
          "the note at the track's end never starts");
}

// A voice whose hardware volume is 0 is silent on the console, whatever its envelope's level. Program 0's split plays
// at 110 of 127, and its envelope rises from 0x20 to 127 and decays to 0x60. dse::Player's render anchors both cases.
//
// A note held at a channel volume of 12 is silent. The driver's quotient of the volumes, 12 * 110 * 127 / 8032, is
// under 23. The volume rises to 127 at tick 48, and the note sounds from there. Its part takes a CC11 of 0 until then.
// The note's voice ends after its release, and only there may CC120 stop the part.
//
// A note at a channel volume of 64 releases from tick 24. Its voice falls silent where the quotient 64 * 110 * level /
// 8032 drops under 23, at a level of 26, while the envelope still has about a fifth of its release to go. CC120 stops
// the part there. MIDI's release would ring on.
void TestSilentVoices()
{
    const TestFiles test;
    const ntdlib::dse::SoundEffects held = EffectOf(files::Join({{1, 0, 0, 0},
                                                                 {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x0C},
                                                                 files::Note(0x7F, 0, 0, 0x60, 1),
                                                                 {0x92, 0x30, 0xE0, 0x7F, 0x92, 0x30, 0x98}}));
    const ntdlib::dse::SoundEffects released = EffectOf(files::Join({{1, 0, 0, 0},
                                                                     {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x40},
                                                                     files::Note(0x7F, 0, 0, 0x18, 1),
                                                                     {0x92, 0x18, 0x93, 0x90, 0x01, 0x98}}));

    // The anchor: the held note is silent until the volume rises at tick 48, the driver's tick 50, and sounds after.
    const std::vector<bool> held_silent = SilentTicks(test, held, 90);
    Check(std::all_of(held_silent.begin(), held_silent.begin() + 49, [](bool s) { return s; }) &&
              std::none_of(held_silent.begin() + 52, held_silent.end(), [](bool s) { return s; }),
          "dse::Player: the quiet note is silent until its volume rises");

    SequenceFiles effect = test.Song();
    effect.song = nullptr;
    effect.effects = &held;
    const Performance p = Perform(effect);
    const std::vector<TrackEvent> expression = EventsOf(p, 0, EventKind::kExpression);
    const auto before_rise = [](const TrackEvent& e)
    {
        return e.tick < 48;
    };
    const auto sounding = [](const TrackEvent& e)
    {
        return e.tick == 48 && e.value > 0;
    };
    Check(!expression.empty() && expression.front().tick == 0 && expression.front().value == 0 &&
              std::ranges::all_of(expression | std::views::filter(before_rise),
                                  [](const auto& e) { return e.value == 0; }) &&
              std::ranges::any_of(expression, sounding),
          "the quiet note's part takes a CC11 of 0 until the volume rises");
    const std::vector<TrackEvent> note_offs = EventsOf(p, 0, EventKind::kNoteOff);
    Check(EventsOf(p, 0, EventKind::kNoteOn).size() == 1 && note_offs.size() == 1 &&
              std::ranges::all_of(EventsOf(p, 0, EventKind::kSoundOff),
                                  [&](const TrackEvent& e) { return e.tick >= note_offs[0].tick; }),
          "the quiet note stays one MIDI note, and no CC120 cuts it before its end");

    // The anchor of the release: the driver's ticks from the first that sounds to the first from which the render
    // stays silent. The commands of a tick reach the sound unit in the ARM7's next frame, for the note's start and for
    // its stop alike. The MIDI file starts the note at the start of the driver's tick that starts its voice.
    const std::vector<bool> released_silent = SilentTicks(test, released, 400);
    const auto first_sound = std::ranges::find(released_silent, false);
    int silent_from = static_cast<int>(released_silent.size());
    while (silent_from > 0 && released_silent[static_cast<std::size_t>(silent_from - 1)])
    {
        silent_from--;
    }
    const int sounding_ticks = silent_from - static_cast<int>(first_sound - released_silent.begin());
    Check(sounding_ticks > 25 && sounding_ticks < 350, "dse::Player: the release falls silent");

    effect.effects = &released;
    const Performance r = Perform(effect);
    const std::vector<TrackEvent> stops = EventsOf(r, 0, EventKind::kSoundOff);
    Check(stops.size() == 1 && std::abs(DriverTickOf(r, stops[0].tick, stops[0].after) - sounding_ticks) <= 1,
          "CC120 stops the release where its voice falls silent");
}

// The first of the driver's ticks from `from` in which the render is silent where `value` is true, or sounds where it
// is false (SilentTicks). The count of ticks where none is.
int FirstTick(const std::vector<bool>& silent, bool value, int from)
{
    const auto found = std::find(silent.begin() + from, silent.end(), value);
    return static_cast<int>(found - silent.begin());
}

// The event in `events` of kind kExpression with value 0, and the first after it with a value above 0. `events` ends
// where there is none.
std::pair<std::vector<TrackEvent>::const_iterator, std::vector<TrackEvent>::const_iterator> MuteOf(
    const std::vector<TrackEvent>& events)
{
    const auto muted = std::ranges::find(events, 0, &TrackEvent::value);
    const auto rises = std::find_if(muted, events.end(), [](const TrackEvent& e) { return e.value > 0; });
    return {muted, rises};
}

// A note cut short on a part that holds a silent note. Program 1 plays a key from 64 up with one voice, in key group 1.
// The key group allows two voices of a channel. At an expression of 20, a note of velocity 127 sounds and a note of
// velocity 64 is silent: the driver's quotient of the volumes is 20 * 112 * 127 / 8032 = 35, or 17 at half the
// velocity. Key 64 sounds from tick 0, and key 65 is held silent from tick 6. At tick 24, a silent key 67 takes key
// 64's voice, which stops at once on the console. The part then holds two silent notes. Its notes sound again once the
// expression rises to 127 at tick 48. The cut note rings on in its release in MIDI. The part therefore takes a CC11 of
// 0 from the cut until the expression rises. No CC120 stops the part: a CC120 would end key 65 while the console still
// plays it. dse::Player's render anchors the silence: the voices start sounding 2 of the driver's ticks after their
// tick.
void TestCutUnderASilentNote()
{
    const TestFiles test;
    const Bytes track = files::Join({{1, 0, 0, 0},
                                     {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x01, 0xE0, 0x7F, 0xE8, 0x40, 0xE3, 0x14},
                                     files::Note(0x7F, 4, 1, 0x60, 1),
                                     {0x92, 0x06},
                                     files::Note(0x40, 5, 0, 0x60, 1),
                                     {0x92, 0x12},
                                     files::Note(0x40, 7, 0, 0x30, 1),
                                     {0x92, 0x18, 0xE3, 0x7F, 0x92, 0x30, 0x98}});
    const ntdlib::dse::SoundEffects effects = EffectOf(track);

    // The anchor: the driver's ticks in which the render falls silent and sounds again.
    const std::vector<bool> silent = SilentTicks(test, effects, 140);
    const int lead = FirstTick(silent, false, 0);
    const int cut = FirstTick(silent, true, lead);
    const int again = FirstTick(silent, false, cut);
    Check(lead == 2 && cut > 25 && cut < 32 && again > 50 && again < 56,
          "dse::Player: the cut silences the part until the expression rises");

    const Conversion c = ConvertEffect(test, track);
    const Performance& p = c.performance;
    const std::vector<TrackEvent> expression = EventsOf(p, 0, EventKind::kExpression);
    const auto [muted, rises] = MuteOf(expression);
    Check(muted != expression.end() && rises != expression.end() &&
              std::abs(DriverTickOf(p, muted->tick, muted->after) + lead - cut) <= 1 &&
              std::abs(DriverTickOf(p, rises->tick, rises->after) + lead - again) <= 1,
          "the part takes a CC11 of 0 where the render falls silent, until it sounds again");

    const std::vector<std::pair<uint32_t, int>> offs = NoteOffs(p, 0);
    const std::vector<TrackEvent> stops = EventsOf(p, 0, EventKind::kSoundOff);
    const auto key_65_ends = std::ranges::find(offs, 65, &std::pair<uint32_t, int>::second);
    Check(key_65_ends != offs.end() && key_65_ends->first == 96 &&
              std::ranges::all_of(stops, [](const TrackEvent& e) { return e.tick >= 96; }),
          "no CC120 stops the part while it holds key 65");
}

// A release that sounds again. Program 0's release is set to 0x40: a release of about 50 of the driver's ticks. Key
// 48 sounds at an expression of 127. The expression falls to 12 at tick 24, and the note falls silent: the driver's
// quotient of the volumes, 12 * 110 * 127 / 8032, is under 23. The note releases at tick 30, and its part stops. The
// expression rises to 127 at tick 48 while the release still runs, and the release sounds again on the console until
// it falls silent. The part's stop therefore becomes a CC11 of 0, and its CC11 rises with the expression. No CC120
// stops the part before the release falls silent. dse::Player's render anchors the silence and the release.
void TestReleaseSoundsAgain()
{
    TestFiles test;
    test.bank.instruments->programs.at(0)->splits.at(0)[0x2E] = 0x40;
    const Bytes track = files::Join({{1, 0, 0, 0},
                                     {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40, 0xE3, 0x7F},
                                     files::Note(0x7F, 0, 0, 0x1E, 1),
                                     {0x92, 0x18, 0xE3, 0x0C, 0x92, 0x18, 0xE3, 0x7F, 0x92, 0x60, 0x98}});
    const ntdlib::dse::SoundEffects effects = EffectOf(track);

    // The anchor: the driver's ticks in which the render falls silent, sounds again and falls silent for good.
    const std::vector<bool> silent = SilentTicks(test, effects, 200);
    const int lead = FirstTick(silent, false, 0);
    const int muted_tick = FirstTick(silent, true, lead);
    const int again = FirstTick(silent, false, muted_tick);
    const int quiet = FirstTick(silent, true, again);
    Check(lead == 2 && again > 50 && again < 56 && quiet > again + 10 && FirstTick(silent, false, quiet) == 200,
          "dse::Player: the release sounds again once the expression rises");

    const Performance p = ConvertEffect(test, track).performance;
    const std::vector<TrackEvent> expression = EventsOf(p, 0, EventKind::kExpression);
    const auto [muted, rises] = MuteOf(expression);
    Check(muted != expression.end() && rises != expression.end() &&
              std::abs(DriverTickOf(p, rises->tick, rises->after) + lead - again) <= 1,
          "the part's CC11 rises where the release sounds again");
    const auto stops_late = [&](const TrackEvent& e)
    {
        return DriverTickOf(p, e.tick, e.after) + lead >= quiet - 1;
    };
    Check(NoteOffs(p, 0) == std::vector<std::pair<uint32_t, int>>{{30, 48}} &&
              std::ranges::all_of(EventsOf(p, 0, EventKind::kSoundOff), stops_late),
          "no CC120 stops the release before it falls silent");
}

// A voice that ends beside a release that sounds again. Key 64 of program 1, whose release is set to none, sounds at an
// expression of 20 for 24 ticks. Key 48 of program 0, whose release is set to 0x40, plays at velocity 64 and releases
// at tick 12. At an expression of 20 it is silent: the quotient 20 * 55 * 127 / 8032 is 17. At tick 24, key 64 ends at
// once, and the expression rises to 127: key 48's release sounds on. The part sounds on, and no CC120 stops it there.
// The performer updates every voice before a note leaves its part, so that an end never finds another voice's volume
// of the tick before. Here the driver frees key 64's voice a tick after its volume reaches 0, and the render can't tell
// the two orders apart. dse::Player's render anchors the sound: the part sounds without a break until key 48's release
// falls silent.
void TestEndBesideARelease()
{
    TestFiles test;
    test.bank.instruments->programs.at(0)->splits.at(0)[0x2E] = 0x40;
    test.bank.instruments->programs.at(1)->splits.at(1)[0x2E] = 0;
    const Bytes track = files::Join({{1, 0, 0, 0},
                                     {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x01, 0xE0, 0x7F, 0xE8, 0x40, 0xE3, 0x14},
                                     files::Note(0x7F, 4, 1, 0x18, 1),
                                     {0xAC, 0x00},
                                     files::Note(0x40, 0, -1, 0x0C, 1),
                                     {0x92, 0x18, 0xE3, 0x7F, 0x92, 0x60, 0x98}});
    const ntdlib::dse::SoundEffects effects = EffectOf(track);

    const std::vector<bool> silent = SilentTicks(test, effects, 120);
    const int lead = FirstTick(silent, false, 0);
    const int quiet = FirstTick(silent, true, lead);
    Check(lead == 2 && quiet > 40 && FirstTick(silent, false, quiet) == 120,
          "dse::Player: the part sounds without a break until the release falls silent");

    const Performance p = ConvertEffect(test, track).performance;
    const auto stops_late = [&](const TrackEvent& e)
    {
        return DriverTickOf(p, e.tick, e.after) + lead >= quiet - 1;
    };
    Check(NoteOffs(p, 0) == std::vector<std::pair<uint32_t, int>>{{12, 48}, {24, 64}} &&
              std::ranges::all_of(EventsOf(p, 0, EventKind::kSoundOff), stops_late),
          "no CC120 stops the part before the release falls silent");
}

// A stop that a note of another track makes. Program 0's release is set to 0x40, 56 of the driver's ticks, and
// program 2 plays the PSG without its LFOs, with the same release. Key groups 1 and 2 take voice 8 only, and key group
// 1's priority is above key group 2's. Track 1 plays at an expression of 20: key 48 of program 0 at velocity 64 is
// silent, and key 40 of program 2 sounds in key group 2. Key 48 releases at tick 12, and key 40 at tick 18. At tick 24,
// track 1's expression rises to 127, and a note of program 1 on track 2, at an expression of 0, takes key 40's voice.
// By the volumes of the tick before, track 1's part holds only key 48's silent release there, and CC120 stops the
// part. Key 48's release sounds from that tick on, until it falls silent. The part's stop therefore becomes a CC11 of
// 0 within the tick, and no CC120 stops the release. dse::Player's render anchors the sound: the part sounds without a
// break until key 48's release falls silent.
//
// The take cuts key 40's release 6 ticks in. Played without key 48, dse::Player's render falls silent within 2 of the
// driver's ticks of the take. Without the take, key 40's release sounds on for more than 10. The console stops the
// release there. Once the stop is lifted, the MIDI file plays key 40's release at an expression of 127, and the
// approximations list the cut once.
void TestStopByAnotherTrack()
{
    TestFiles test;
    test.bank.instruments->programs.at(0)->splits.at(0)[0x2E] = 0x40;
    auto& psg = *test.bank.instruments->programs.at(2);
    for (std::array<uint8_t, 0x10>& lfo : psg.lfos)
    {
        lfo.fill(0);
    }
    psg.splits.at(0)[0x2E] = 0x40;
    std::vector<std::array<uint8_t, 8>>& groups = test.bank.instruments->key_groups;
    groups.at(1)[4] = 8;
    groups.at(1)[5] = 8;
    groups.at(2)[5] = 8;
    const auto song_of = [](bool silent_note, bool taker)
    {
        return ntdlib::dse::Song::Parse(files::SongFile(
            {files::Join({{0, 0, 0, 0, 0xA4, 0x78, 0x98}}),
             files::Join({{1, 1, 0, 0},
                          {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40, 0xE3, 0x14},
                          silent_note ? files::Note(0x40, 0, 0, 12, 1) : Bytes{},
                          {0xAC, 0x02},
                          files::Note(0x7F, 4, -1, 18, 1),
                          {0x92, 0x18, 0xE3, 0x7F, 0x92, 0x60, 0x98}}),
             files::Join({{2, 2, 0, 0},
                          {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x01, 0xE0, 0x7F, 0xE8, 0x40, 0xE3, 0x00, 0x92, 0x18},
                          taker ? files::Note(0x7F, 4, 1, 12, 1) : Bytes{},
                          {0x92, 0x60, 0x98}})}));
    };
    const ntdlib::dse::Song song = song_of(true, true);
    SequenceFiles files = test.Song();
    files.song = &song;

    const Performance p = Perform(files);
    const int taken = DriverTickOf(p, 24, 0.0);
    const std::vector<bool> silent = SilentTicks(files, 200);
    const int lead = FirstTick(silent, false, 0);
    const int quiet = FirstTick(silent, true, lead);
    Check(quiet > taken + 20 && FirstTick(silent, false, quiet) == 200,
          "dse::Player: the part sounds without a break until key 48's release falls silent: " + std::to_string(quiet) +
              " against the take at " + std::to_string(taken));

    const auto stops_late = [&](const TrackEvent& e)
    {
        return DriverTickOf(p, e.tick, e.after) + lead >= quiet - 1;
    };
    Check(std::ranges::all_of(EventsOf(p, 1, EventKind::kSoundOff), stops_late),
          "no CC120 stops the release before it falls silent");

    // The anchor of the cut: key 40 without key 48, with the take and without it.
    const auto silent_from = [&](bool taker)
    {
        const ntdlib::dse::Song alone = song_of(false, taker);
        SequenceFiles played = test.Song();
        played.song = &alone;
        const std::vector<bool> ticks = SilentTicks(played, 200);
        return FirstTick(ticks, true, FirstTick(ticks, false, 0));
    };
    const int cut_silent = silent_from(true);
    const int ringing_silent = silent_from(false);
    Check(cut_silent <= taken + lead + 2 && ringing_silent > taken + lead + 10,
          "dse::Player: the take stops key 40's release: silent from " + std::to_string(cut_silent) + ", and from " +
              std::to_string(ringing_silent) + " without the take, against the take at " +
              std::to_string(taken + lead));
    Check(p.approximations.contains(kCut) && p.approximations.at(kCut) == 1,
          "the cut of key 40's release is listed once");
}

// Two notes of one part, one too quiet for the console's volumes. At an expression of 20, key 64 of program 1 at
// velocity 127 sounds, and key 65 at velocity 64 is silent (TestCutUnderASilentNote). dse::Player renders both as it
// renders key 64 alone. The part sounds, and its CC11 can't mute key 65. The MIDI file plays key 65 at its level. The
// approximations list it once.
void TestNotesOfTwoLevels()
{
    const TestFiles test;
    const auto track_of = [](bool quiet_note)
    {
        Bytes track = files::Join({{1, 0, 0, 0},
                                   {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x01, 0xE0, 0x7F, 0xE8, 0x40, 0xE3, 0x14},
                                   files::Note(0x7F, 4, 1, 0x30, 1)});
        if (quiet_note)
        {
            const Bytes quiet = files::Note(0x40, 5, 0, 0x30, 1);
            track.insert(track.end(), quiet.begin(), quiet.end());
        }
        track.insert(track.end(), {0x92, 0x30, 0x98});
        return track;
    };
    const Bytes both = track_of(true);
    const auto levels_of = [&](const Bytes& track)
    {
        return TickLevels(test, EffectOf(track), 80);
    };
    Check(levels_of(both) == levels_of(track_of(false)), "dse::Player: key 65 adds nothing to the render");

    const Performance p = ConvertEffect(test, both).performance;
    const std::string listed = "note below the lowest console volume on a part that sounds (plays at its level)";
    const std::vector<TrackEvent> expression = EventsOf(p, 0, EventKind::kExpression);
    Check(EventsOf(p, 0, EventKind::kNoteOn).size() == 2 &&
              std::ranges::all_of(expression, [](const TrackEvent& e) { return e.tick >= 48 || e.value > 0; }),
          "key 65 plays in the MIDI file, and the part's CC11 stays up");
    Check(p.approximations.contains(listed) && p.approximations.at(listed) == 1, "the approximations list key 65");
}

// A loop whose passes start silent. Track 1 loops from tick 0: an expression of 12, key 0 for 96 ticks, a wait of 48,
// an expression of 127, a wait of 24, an expression of 12 and a wait of 24. Program 0 plays at 110, and the driver's
// quotient of the volumes, 12 * 110 * 127 / 8032, is under 23: the note is silent until tick 48 and from tick 72 of
// each pass. The first pass's note starts on a part that sounded nothing before. The later passes' notes start on a
// part that is muted already, under the held note of the pass before. The passes play alike, and the loop is the first
// pass. dse::Player's render anchors the silence: every pass is silent until its expression rises, and sounds after.
void TestLoopOverAMute()
{
    const TestFiles test;
    const ntdlib::dse::Song song = ntdlib::dse::Song::Parse(
        files::SongFile({files::Join({{0, 0, 0, 0, 0xA4, 0x78, 0x98}}),
                         files::Join({{1, 1, 0, 0},
                                      {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40, 0x99, 0xE3, 0x0C},
                                      files::Note(0x7F, 0, 0, 0x60, 1),
                                      {0x92, 0x30, 0xE3, 0x7F, 0x92, 0x18, 0xE3, 0x0C, 0x92, 0x18, 0x98}})}));
    SequenceFiles files = test.Song();
    files.song = &song;

    // The anchor. A pass lasts 100 of the driver's ticks, and a tick's commands sound 4 of them later.
    const std::vector<bool> silent = SilentTicks(files, 300);
    const auto all_silent = [&](int from, int to)
    {
        return std::all_of(silent.begin() + from, silent.begin() + to, [](bool s) { return s; });
    };
    const auto all_sound = [&](int from, int to)
    {
        return std::none_of(silent.begin() + from, silent.begin() + to, [](bool s) { return s; });
    };
    Check(all_silent(0, 50) && all_sound(54, 76) && all_silent(80, 150) && all_sound(154, 176) && all_silent(180, 250),
          "dse::Player: each pass is silent until its expression rises");

    const Performance p = Perform(files);
    const std::vector<TrackEvent> expression = EventsOf(p, 1, EventKind::kExpression);
    Check(std::ranges::any_of(expression, [](const TrackEvent& e) { return e.value == 0; }),
          "the silent note's part takes a CC11 of 0");
    Check(p.loop && p.loop->start == 0 && p.loop->end == 96, "a loop whose passes start silent: the first pass");
}

// The ticks of the sequence at which dse::Player's track `track` of `files` goes back to its loop's start, over the
// driver's first `ticks` ticks.
std::vector<int> LoopTicks(const SequenceFiles& files, int track, int ticks)
{
    ntdlib::dse::Player player;
    player.LoadBanks(files);
    int tick = -1;
    std::vector<int> loops;
    ntdlib::dse::SequenceHooks hooks;
    hooks.on_tick = [&tick]
    {
        tick++;
    };
    hooks.on_loop = [&](int looped)
    {
        if (looped == track)
        {
            loops.push_back(tick);
        }
    };
    player.Driver().SetHooks(std::move(hooks));
    player.Start(files);

    for (int t = 0; t < ticks; t++)
    {
        player.RunTick();
    }

    return loops;
}

// A loop's last pass ends at the loop's end in the MIDI file. Track 1 loops from tick 0: an expression of 127, key 0
// for 994 ticks, a wait of 970, an expression of 64 and a wait of 24. The pass lasts 10.35 s, and the loop ends after
// one pass. The next pass raises the expression again, and the pass's note ends, in the driver's tick that runs tick
// 994. With the tick of 16.715 ms, that tick starts 0.88 of a sequence's tick after tick 994 at MIDI's tempo
// (Performance::frame_ticks). The MIDI file would put the change and the note's end there, past the loop's end. A
// player that loops from the loop's start to the end of the file would play each pass that much longer. dse::Player's
// loop anchors the loop's end: its track goes back to its loop's start every 994 ticks.
void TestPassEndsAtLoopEnd()
{
    const TestFiles test;
    const ntdlib::dse::Song song = ntdlib::dse::Song::Parse(
        files::SongFile({files::Join({{0, 0, 0, 0, 0xA4, 0x78, 0x98}}),
                         files::Join({{1, 1, 0, 0},
                                      {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40, 0x99, 0xE3, 0x7F},
                                      files::Note(0x7F, 0, 0, 994, 2),
                                      {0x93, 0xCA, 0x03, 0xE3, 0x40, 0x92, 0x18, 0x98}})}));
    SequenceFiles files = test.Song();
    files.song = &song;
    Check(LoopTicks(files, 1, 2100) == std::vector<int>{994, 1988}, "dse::Player: track 1 loops every 994 ticks");

    const Conversion c =
        ConvertSequence(files, "song", {.tick_microseconds = ntdlib::dse::Driver::kSlowTickMicroseconds}, kProgram);
    const Performance& p = c.performance;
    Check(p.loop && p.loop->start == 0 && p.loop->end == 994 && p.end_tick == 994, "the loop: the first pass");

    const seqlib::midi::File midi = seqlib::midi::Read(c.midi);
    const std::vector<seqlib::midi::Text> markers = seqlib::midi::Markers(midi);
    const auto loop_end = std::ranges::find(markers, std::string("loopEnd"), &seqlib::midi::Text::text);
    const auto ends_in_time = [&](const seqlib::midi::Track& track)
    {
        return track.end_tick <= loop_end->tick;
    };
    Check(loop_end != markers.end() && std::ranges::all_of(midi.tracks, ends_in_time),
          "no event comes after the loop's end");
}

// The value of opcode `opcode` in the first region of `sfz`'s files, such as " volume=", or 0 where the region leaves
// it out. With `key`, the first region whose keys hold it.
double RegionOpcode(const seqlib::sfz::Instruments& sfz, const std::string& opcode, std::optional<int> key = {})
{
    for (const seqlib::sfz::File& file : sfz.files)
    {
        for (std::size_t region = file.text.find("<region>"); region != std::string::npos;
             region = file.text.find("<region>", region + 1))
        {
            const std::size_t end = file.text.find('\n', region);
            const std::string line =
                file.text.substr(region, end == std::string::npos ? std::string::npos : end - region);
            const auto value = [&line](const std::string& name)
            {
                const std::size_t found = line.find(name);
                return found != std::string::npos ? std::stod(line.substr(found + name.size())) : 0.0;
            };
            if (key && (*key < value(" lokey=") || *key > value(" hikey=")))
            {
                continue;
            }

            return value(opcode);
        }
    }

    return 0.0;
}

// The driver's tick in which dse::Player's track 1 of `files` runs each tick of the sequence, over the driver's first
// `ticks` ticks.
std::vector<int> DriverTicksOfTrack(const SequenceFiles& files, int ticks)
{
    ntdlib::dse::Player player;
    player.LoadBanks(files);
    int driver_tick = 0;
    std::vector<int> of_ticks;
    ntdlib::dse::SequenceHooks hooks;
    hooks.on_tick = [&]
    {
        of_ticks.push_back(driver_tick);
    };
    player.Driver().SetHooks(std::move(hooks));
    player.Start(files);

    for (; driver_tick < ticks; driver_tick++)
    {
        player.RunTick();
    }

    return of_ticks;
}

// A song's render and its conversion.
struct RenderedSong
{
    std::vector<bool> silent;      // SilentTicks
    std::vector<int> driver_ticks; // DriverTicksOfTrack
    Conversion conversion;
};

RenderedSong RenderAndConvert(const SequenceFiles& files, int ticks)
{
    return {SilentTicks(files, ticks), DriverTicksOfTrack(files, ticks), ConvertSequence(files, "song", {}, kProgram)};
}

// Whether dse::Player's render plays the note that a track strikes at `tick`: the render starts to sound one or two of
// the driver's ticks after the driver's tick that runs `tick`. `silent` gives the render's ticks (SilentTicks), and
// `driver_ticks` the driver's tick of each of the sequence's ticks (DriverTicksOfTrack).
bool PlaysStrike(const std::vector<bool>& silent, const std::vector<int>& driver_ticks, int tick)
{
    const auto starts = [&silent](int d)
    {
        return !silent.at(static_cast<std::size_t>(d)) && silent.at(static_cast<std::size_t>(d - 1));
    };
    const int d = driver_ticks.at(static_cast<std::size_t>(tick));

    return starts(d + 1) || starts(d + 2);
}

// The strikes that the test of `p`'s loop left out, as its approximations count them.
uint32_t ExcusedStrikes(const Performance& p)
{
    const auto excused = p.approximations.find(kExcusedStrike);

    return excused != p.approximations.end() ? excused->second : 0;
}

// The ticks of the notes that `track` starts before tick `end`.
std::vector<uint32_t> NoteOnsBefore(const Performance& p, std::size_t track, uint32_t end)
{
    std::vector<uint32_t> ticks;
    for (const TrackEvent& e : EventsOf(p, track, EventKind::kNoteOn))
    {
        if (e.tick < end)
        {
            ticks.push_back(e.tick);
        }
    }

    return ticks;
}

// The strikes of a pass that the pass test leaves out (LoopRules::unstarted). At 160 beats a minute and 48 ticks a
// beat, a tick takes 7.81 ms, and the driver runs one or two of the sequence's ticks in each of its ticks of 10 ms.
// Track 1 loops on four notes of one tick, 13 ticks apart: a pass of 52 ticks, or 40.6 of the driver's ticks. Each pass
// therefore falls otherwise against the driver's ticks. A note whose release comes in the driver's tick that starts it
// never plays (TestOneTickNotes), and the notes that sound differ from pass to pass. Track 2 plays a note in the first
// pass only, then loops on a rest of 52 ticks. No pass repeats with every strike, and the first pass repeats with no
// excuse.
//
// dse::Player's render anchors the notes of each pass: a note sounds where the render starts to sound one or two of
// the driver's ticks after the driver's tick that runs it. The excuse leaves out a strike whose twin in the other pass
// the driver never started. The loop then marks the second pass, and contains the notes that the render plays there.
// Without the excuse, the loop falls back to the first pass. The approximations count the strikes that the excuse
// left out: the notes of track 1 that sound in only one of the second and the third pass.
void TestExcusedPass()
{
    const TestFiles test;
    constexpr int kGap = 13;
    constexpr int kPass = 4 * kGap;
    const Bytes setup = {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40};
    Bytes notes = {0x99};
    for (int n = 0; n < 4; n++)
    {
        const Bytes note = files::Note(0x7F, n, 0, 1, 1);
        notes.insert(notes.end(), note.begin(), note.end());
        notes.insert(notes.end(), {0x92, kGap});
    }
    notes.push_back(0x98);
    const ntdlib::dse::Song song = ntdlib::dse::Song::Parse(files::SongFile(
        {files::Join({{0, 0, 0, 0, 0xA4, 160, 0x98}}), files::Join({{1, 1, 0, 0}, setup, notes}),
         files::Join(
             {{2, 2, 0, 0}, setup, files::Note(0x7F, 9, 1, 0x0C, 1), {0x92, kPass, 0x99, 0x92, kPass, 0x98}})}));
    SequenceFiles files = test.Song();
    files.song = &song;
    constexpr int kTicks = 140;

    const auto [silent, driver_ticks, c] = RenderAndConvert(files, kTicks);
    const Performance& p = c.performance;

    // The notes of track 1 in the second and the third pass that the render plays, by their ticks in the pass.
    std::array<std::set<int>, 2> played;
    for (std::size_t pass = 0; pass < 2; pass++)
    {
        for (int n = 0; n < 4; n++)
        {
            if (PlaysStrike(silent, driver_ticks, static_cast<int>(pass + 1) * kPass + kGap * n))
            {
                played[pass].insert(kGap * n);
            }
        }
    }
    std::set<int> once;
    std::ranges::set_symmetric_difference(played[0], played[1], std::inserter(once, once.end()));

    std::set<int> loop_ons;
    for (const TrackEvent& e : EventsOf(p, 1, EventKind::kNoteOn))
    {
        if (e.tick >= kPass && e.tick < 2 * kPass)
        {
            loop_ons.insert(static_cast<int>(e.tick) - kPass);
        }
    }

    Check(!played[0].empty() && !played[1].empty() && !once.empty(),
          "dse::Player: the second and the third pass play other notes: " + std::to_string(played[0].size()) + " and " +
              std::to_string(played[1].size()) + ", " + std::to_string(once.size()) + " in one pass only");
    Check(p.loop && p.loop->start == kPass && p.loop->end == 2 * kPass, "the loop marks the second pass");
    Check(loop_ons == played[0], "the loop holds the notes that the render plays in the second pass");
    Check(ExcusedStrikes(p) == once.size(),
          "the approximations count the notes that sound in only one of the passes: " +
              std::to_string(ExcusedStrikes(p)));
}

// A note of one tick that starts in the first pass only. At 240 beats a minute and 48 ticks a beat, the driver runs
// about two of the sequence's ticks in each of its ticks. A pass of 46 ticks is 23.96 of the driver's ticks, and the
// note's place in the driver's tick moves by 0.04 of a tick in each pass. dse::Player's render anchors the starts: the
// note sounds in the first pass and in none of the six passes after it. A note of 6 ticks sounds in every pass, and it
// lasts the same there.
//
// The second pass repeats with every strike. The first repeats but for the note whose twin the driver stopped in the
// tick that started it. The first pass stays the loop, and the approximations count the strike.
void TestExcusedStrikeOfASettledPass()
{
    const TestFiles test;
    constexpr int kPass = 46;
    constexpr int kStrike = 23;
    constexpr int kPasses = 7;
    const ntdlib::dse::Song song = ntdlib::dse::Song::Parse(
        files::SongFile({files::Join({{0, 0, 0, 0, 0xA4, 240, 0x98}}),
                         files::Join({{1, 1, 0, 0},
                                      {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40, 0x99},
                                      files::Note(0x7F, 0, 0, 6, 1),
                                      {0x92, kStrike},
                                      files::Note(0x7F, 9, 0, 1, 1),
                                      {0x92, kPass - kStrike, 0x98}})}));
    SequenceFiles files = test.Song();
    files.song = &song;
    constexpr int kTicks = 200;

    const auto [silent, driver_ticks, c] = RenderAndConvert(files, kTicks);
    const Performance& p = c.performance;

    std::vector<int> played;
    std::vector<int> held;
    for (int pass = 0; pass < kPasses; pass++)
    {
        if (PlaysStrike(silent, driver_ticks, pass * kPass + kStrike))
        {
            played.push_back(pass);
        }
        if (PlaysStrike(silent, driver_ticks, pass * kPass))
        {
            held.push_back(pass);
        }
    }

    Check(played == std::vector<int>{0} && held.size() == kPasses,
          "dse::Player: the note of one tick sounds in the first pass only, and the other note in every pass");
    Check(p.loop && p.loop->start == 0 && p.loop->end == kPass, "the loop marks the first pass");
    Check(NoteOnsBefore(p, 1, kPass) == std::vector<uint32_t>{0, kStrike}, "the loop contains both notes");
    Check(ExcusedStrikes(p) == 1, "the approximations count the note: " + std::to_string(ExcusedStrikes(p)));
    CheckFiles(c, "the excused strike of a settled pass");
}

// A note of one tick that starts in the first of every three passes, where no pass settles. At 225 beats a minute and
// 48 ticks a beat, a tick takes 5/9 of the driver's tick, and a pass of 105 ticks takes 58 of them and a third.
//
// Key group 2 takes voices 8 and 9 only here, and every note is in it. Two notes of 60 ticks hold the two voices: one
// on the left, whose envelope falls from its start, and one on the right, whose envelope stays at 56. A silent note 31
// ticks later takes the voice whose envelope is lower. The level on the left falls by about 4 in each of the driver's
// ticks, and the count of those ticks up to the silent note differs between the passes. The silent note therefore ends
// the note on the left in the second pass of every three, and the note on the right in the other two. No three passes
// in a row hold the notes for the same lengths, and no pass settles.
//
// dse::Player's render anchors both: the side that still sounds 8 ticks after the silent note, and the passes in which
// the note of one tick sounds. The second pass repeats the third with every strike. The first repeats but for the note
// whose twin the driver stopped in the tick that started it. The strict test keeps the first pass as the loop, and the
// approximations count the strike.
void TestExcusedStrikeWhereNoPassSettles()
{
    using ntdlib::dse::SplitView;

    TestFiles test;
    ntdlib::dse::Instruments& instruments = *test.bank.instruments;
    instruments.key_groups.at(2)[4] = 8;
    instruments.key_groups.at(2)[5] = 9;
    for (std::array<uint8_t, 0x10>& lfo : instruments.programs.at(2)->lfos)
    {
        lfo = {};
    }
    const auto set_split = [&instruments](std::size_t program, std::size_t index, uint8_t sustain, uint8_t sustain_time)
    {
        std::span<uint8_t> split = instruments.programs.at(program)->splits.at(index);
        split[SplitView::kKeyGroup] = 2;
        split[SplitView::kWave] = 3;
        split[SplitView::kAttackBegin] = 0;
        split[SplitView::kAttackTime] = 0;
        split[SplitView::kDecayTime] = sustain < 0x7F ? 0x20 : 0;
        split[SplitView::kHoldTime] = 0;
        split[SplitView::kSustainLevel] = sustain;
        split[SplitView::kSustainTime] = sustain_time;
        split[SplitView::kReleaseTime] = 0x10;
    };
    set_split(0, 0, 0x7F, 0x38);
    set_split(1, 0, 0x7F, 0x7F);
    set_split(2, 0, 56, 0x7F);
    set_split(2, 1, 0x7F, 0x7F);

    constexpr int kPass = 105;
    constexpr int kTaker = 31;
    constexpr int kStrike = 76;
    constexpr int kPasses = 7;
    struct Part
    {
        uint8_t program = 0;
        uint8_t volume = 0x7F;
        uint8_t pan = 0x40;
        uint8_t octave = 4;
        uint8_t tick = 0;
        uint8_t length = 60;
    };
    const auto track_of = [](uint8_t number, const Part& part)
    {
        return files::Join({{number, number, 0, 0},
                            {0xA9, 0x7F, 0xAA, 0x00, 0xAC, part.program, 0xE0, part.volume, 0xE8, part.pan},
                            {0xA0, part.octave, 0x99},
                            part.tick != 0 ? Bytes{0x92, part.tick} : Bytes{},
                            files::Note(0x7F, part.octave == 5 ? 9 : 0, 0, part.length, 1),
                            {0x92, static_cast<uint8_t>(kPass - part.tick), 0x98}});
    };
    const ntdlib::dse::Song song = ntdlib::dse::Song::Parse(
        files::SongFile({files::Join({{0, 0, 0, 0, 0xA4, 225, 0x98}}), track_of(1, {.program = 0, .pan = 0x00}),
                         track_of(2, {.program = 2, .pan = 0x7F}),
                         track_of(3, {.program = 1, .volume = 0, .octave = 3, .tick = kTaker, .length = 6}),
                         track_of(4, {.program = 2, .octave = 5, .tick = kStrike, .length = 1})}));
    SequenceFiles files = test.Song();
    files.song = &song;
    constexpr int kTicks = 450;

    const std::vector<std::vector<ntdlib::ntr::SoundOutput>> renders = TickRenders(files, kTicks);
    const auto [silent, driver_ticks, c] = RenderAndConvert(files, kTicks);
    const Performance& p = c.performance;

    std::vector<int> played;
    std::string sides;
    for (int pass = 0; pass < kPasses; pass++)
    {
        if (PlaysStrike(silent, driver_ticks, pass * kPass + kStrike))
        {
            played.push_back(pass);
        }

        const auto after =
            static_cast<std::size_t>(driver_ticks.at(static_cast<std::size_t>(pass * kPass + kTaker + 8)));
        const std::vector<ntdlib::ntr::SoundOutput>& out = renders.at(after);
        sides +=
            std::ranges::any_of(out, [](const ntdlib::ntr::SoundOutput& s) { return s.left != 0x200; }) ? 'L' : '-';
        sides +=
            std::ranges::any_of(out, [](const ntdlib::ntr::SoundOutput& s) { return s.right != 0x200; }) ? 'R' : '-';
    }

    Check(sides == "L--RL-L--RL-L-", "dse::Player: the side of the held note that still sounds in each pass: " + sides);
    Check(played == std::vector<int>{0, 3, 6}, "dse::Player: the note of one tick sounds in one pass of three");
    Check(p.loop && p.loop->start == 0 && p.loop->end == kPass, "the loop marks the first pass");
    Check(NoteOnsBefore(p, 4, kPass) == std::vector<uint32_t>{kStrike}, "the loop contains the note of one tick");
    Check(ExcusedStrikes(p) == 1, "the approximations count the note: " + std::to_string(ExcusedStrikes(p)));
    CheckFiles(c, "the excused strike where no pass settles");
}

// A doubled note at the loop's start. Track 1 plays a note at each pass's start, and the same key at the pass's end,
// the tick in which the next pass starts. The driver releases the first of the two notes before it sets its voice up
// (TestDoubledNote). dse::Player's render anchors it: the song renders, sample for sample, as the song without the note
// at the pass's end. The second note starts in every pass, and the first pass repeats with every strike. The first pass
// stays the loop.
void TestDoubledNoteAtTheLoop()
{
    const TestFiles test;
    constexpr int kPass = 48;
    const auto song_of = [](bool doubled)
    {
        return ntdlib::dse::Song::Parse(
            files::SongFile({files::Join({{0, 0, 0, 0, 0xA4, 125, 0x98}}),
                             files::Join({{1, 1, 0, 0},
                                          {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40, 0x99},
                                          files::Note(0x7F, 4, 0, 12, 1),
                                          {0x92, kPass},
                                          doubled ? files::Note(0x50, 4, 0, 12, 1) : Bytes{},
                                          {0x98}})}));
    };
    const ntdlib::dse::Song doubled = song_of(true);
    const ntdlib::dse::Song single = song_of(false);
    SequenceFiles files = test.Song();
    files.song = &doubled;
    SequenceFiles single_files = test.Song();
    single_files.song = &single;

    const Conversion c = ConvertSequence(files, "song", {}, kProgram);
    const Performance& p = c.performance;

    Check(TickRenders(files, 300) == TickRenders(single_files, 300),
          "dse::Player: the song plays as the song without the note at the pass's end");
    const std::vector<std::pair<int, int>> keys = UnstartedKeys(p);
    Check(std::ranges::find(keys, std::pair(52, 0x50)) != keys.end(), "the note at the pass's end never starts");
    Check(p.loop && p.loop->start == 0 && p.loop->end == kPass, "the loop marks the first pass");
    Check(ExcusedStrikes(p) == 0, "the test of the loop left out no strike");
    CheckFiles(c, "the doubled note at the loop");
}

// A note that gets no voice in the first pass only. Key groups 1 and 2 take voice 8 only here, and key group 1's
// priority is above key group 2's. Track 2 holds the voice on the left from tick 0 to tick 40. Track 1 loops from tick
// 10 on a note on the right, at tick 14 of the first pass. At 125 beats a minute and 48 ticks a beat, a tick of the
// sequence is a tick of the driver, and the passes don't differ in their driver's ticks. dse::Player's render anchors
// the note: the right side is silent in the first pass and sounds in the next two. The passes differ in a full note,
// and the second pass repeats with every strike. It's the loop, with no strike left out.
void TestStrikeWithoutAVoice()
{
    using ntdlib::dse::SplitView;

    TestFiles test;
    ntdlib::dse::Instruments& instruments = *test.bank.instruments;
    for (const std::size_t group : {std::size_t{1}, std::size_t{2}})
    {
        instruments.key_groups.at(group)[4] = 8;
        instruments.key_groups.at(group)[5] = 8;
    }
    std::span<uint8_t> split = instruments.programs.at(1)->splits.at(0);
    split[SplitView::kWave] = 3;
    split[SplitView::kPan] = 0x40;
    constexpr int kLead = 10;
    constexpr int kPass = 48;
    const Bytes select = {0xA9, 0x7F, 0xAA, 0x00, 0xE0, 0x7F};
    const ntdlib::dse::Song song =
        ntdlib::dse::Song::Parse(files::SongFile({files::Join({{0, 0, 0, 0, 0xA4, 125, 0x98}}),
                                                  files::Join({{1, 1, 0, 0},
                                                               select,
                                                               {0xAC, 0x02, 0xE8, 0x7F, 0x92, kLead, 0x99, 0x92, 4},
                                                               files::Note(0x7F, 0, 0, 12, 1),
                                                               {0x92, kPass - 4, 0x98}}),
                                                  files::Join({{2, 2, 0, 0},
                                                               select,
                                                               {0xAC, 0x01, 0xE8, 0x00, 0xA0, 0x03},
                                                               files::Note(0x7F, 0, 0, 40, 1),
                                                               {0x92, kLead, 0x99, 0x92, kPass, 0x98}})}));
    SequenceFiles files = test.Song();
    files.song = &song;
    constexpr int kTicks = 200;

    const std::vector<std::vector<ntdlib::ntr::SoundOutput>> renders = TickRenders(files, kTicks);
    const std::vector<int> driver_ticks = DriverTicksOfTrack(files, kTicks);
    const Performance p = Perform(files);

    const auto sounds_right = [&](int pass)
    {
        const int first = driver_ticks.at(static_cast<std::size_t>(kLead + pass * kPass));
        const int end = driver_ticks.at(static_cast<std::size_t>(kLead + (pass + 1) * kPass));
        const auto ticks = std::ranges::subrange(renders.begin() + first, renders.begin() + end);
        return std::ranges::any_of(ticks | std::views::join,
                                   [](const ntdlib::ntr::SoundOutput& s) { return s.right != 0x200; });
    };
    Check(!sounds_right(0) && sounds_right(1) && sounds_right(2),
          "dse::Player: the note is silent in the first pass only");
    Check(UnstartedKeys(p) == std::vector<std::pair<int, int>>{{48, 0x7F}} && p.unstarted[0].tick == kLead + 4,
          "the note gets no voice in the first pass");
    Check(p.loop && p.loop->start == kLead + kPass && p.loop->end == kLead + 2 * kPass,
          "the loop marks the second pass");
    Check(ExcusedStrikes(p) == 0, "the test of the loop left out no strike");
}

// A note whose voice another note takes in the driver's tick that starts it, in the first pass only. Key groups 1 and 2
// take voices 8 and 9 only here, and key group 1's priority is above key group 2's. At 160 beats a minute and 48 ticks
// a beat, the driver runs one or two of the sequence's ticks in each of its ticks, and a pass of 52 ticks takes 40.6 of
// the driver's. From tick 10, each pass starts with a note of key group 2 on the right (track 1) and one of key group 1
// on the left (track 2), in one tick. Track 3 holds a voice on the left up to tick 12, in the first pass only. The note
// on the right then gets the other voice, and track 2's note takes it before the driver sets it up. In the later
// passes, both notes play in full. dse::Player's render anchors it: the right side is silent in the first pass and
// sounds in the next six.
//
// The second pass repeats with every strike. It's the loop, with no strike left out: the first pass is missing a full
// note.
//
// With kTwice, track 1 strikes the note twice in one tick. The second note releases the first in the driver's tick that
// starts both, in every pass, and the voice of the second is taken in the first pass. The right side sounds in the same
// passes as with one note, and the loop stays the second pass, with no strike left out.
//
// With kDrifting, no pass repeats with every strike. Track 4 holds a voice on the left for a part of each pass. Four
// times there, a note of key group 2 on the right (track 5) gets the other voice, and a note of key group 1 on the left
// (track 6) takes it one tick later. Where the driver runs both ticks in one of its ticks, the note on the right never
// plays. That differs between the passes (TestExcusedPass). The excuse then takes the first pass, and the
// approximations count the full note with the notes that start in only one of the first two passes.
//
// With kRefused, track 7 strikes one key twice in one tick of each pass of the same song: a note of key group 2 while
// notes of key group 1 sound on both voices, then a note of key group 0 on the left. Key group 0 takes voices 0 to 7
// here. dse::Player's render anchors both notes: the song renders, sample for sample, as the song without the first
// note, and the song without the second note renders otherwise. The first note gets no voice, and the second is the
// strike in every pass. The excuse takes the same pass and leaves out the same strikes.
enum class TakenStrike
{
    kOnce,
    kTwice,
    kDrifting,
    kRefused,
};

void TestTakenStrike(TakenStrike kind)
{
    using ntdlib::dse::SplitView;

    const bool drifting = kind == TakenStrike::kDrifting || kind == TakenStrike::kRefused;
    TestFiles test;
    ntdlib::dse::Instruments& instruments = *test.bank.instruments;
    instruments.key_groups.at(0)[5] = 7;
    const auto set_program = [&instruments](std::size_t program, uint8_t key_group)
    {
        instruments.key_groups.at(key_group)[4] = 8;
        instruments.key_groups.at(key_group)[5] = 9;
        for (std::array<uint8_t, 0x10>& lfo : instruments.programs.at(program)->lfos)
        {
            lfo = {};
        }
        for (auto& split : instruments.programs.at(program)->splits)
        {
            split[SplitView::kKeyGroup] = key_group;
            split[SplitView::kWave] = 3;
            split[SplitView::kPan] = 0x40;
            split[SplitView::kAttackBegin] = 0;
            split[SplitView::kAttackTime] = 0;
            split[SplitView::kDecayTime] = 0;
            split[SplitView::kHoldTime] = 0;
            split[SplitView::kSustainLevel] = 0x7F;
            split[SplitView::kSustainTime] = 0x7F;
            split[SplitView::kReleaseTime] = 0;
        }
    };
    set_program(1, 1);
    set_program(2, 2);

    constexpr int kLead = 10;
    constexpr int kPass = 52;
    constexpr int kPasses = 7;
    constexpr int kFirstDrifting = 12;
    constexpr int kGap = 10;
    constexpr int kDrifting = 4;
    constexpr int kPair = kFirstDrifting + 3;
    const auto select = [](uint8_t number, uint8_t program, uint8_t pan)
    {
        return files::Join(
            {{number, number, 0, 0}, {0xA9, 0x7F, 0xAA, 0x00, 0xAC, program, 0xE0, 0x7F, 0xE8, pan, 0xA0, 0x03}});
    };
    const auto striking = [&select](uint8_t number, uint8_t program, uint8_t pan, bool twice)
    {
        const Bytes note = files::Note(0x7F, 0, 0, 6, 1);
        return files::Join(
            {select(number, program, pan), {0x92, kLead, 0x99}, note, twice ? note : Bytes{}, {0x92, kPass, 0x98}});
    };
    const auto drifting_track = [&select](uint8_t number, uint8_t program, uint8_t pan, uint8_t key, uint8_t first)
    {
        const Bytes note = files::Note(0x7F, key, 0, 4, 1);
        Bytes track = files::Join({select(number, program, pan), {0x92, kLead, 0x99, 0x92, first}});
        for (int n = 0; n < kDrifting; n++)
        {
            const int wait = n < kDrifting - 1 ? kGap : kPass - first - n * kGap;
            track = files::Join({track, note, {0x92, static_cast<uint8_t>(wait)}});
        }
        track.push_back(0x98);
        return track;
    };
    std::vector<Bytes> tracks = {
        files::Join({{0, 0, 0, 0, 0xA4, 160, 0x98}}), striking(1, 2, 0x7F, kind == TakenStrike::kTwice),
        striking(2, 1, 0x00, false),
        files::Join(
            {select(3, 1, 0x00), files::Note(0x7F, 4, 0, kLead + 2, 1), {0x92, kLead, 0x99, 0x92, kPass, 0x98}})};
    if (drifting)
    {
        tracks.push_back(files::Join({select(4, 1, 0x00),
                                      {0x92, kLead, 0x99, 0x92, kFirstDrifting - 2},
                                      files::Note(0x7F, 4, 0, kDrifting * kGap, 1),
                                      {0x92, kPass - kFirstDrifting + 2, 0x98}}));
        tracks.push_back(drifting_track(5, 2, 0x7F, 7, kFirstDrifting));
        tracks.push_back(drifting_track(6, 1, 0x00, 9, kFirstDrifting + 1));
    }
    const std::vector<Bytes> common = tracks;
    const auto with_pair = [&select, &common](bool first, bool second)
    {
        const Bytes note = files::Note(0x7F, 2, 0, 2, 1);
        std::vector<Bytes> all = common;
        all.push_back(files::Join({select(7, 2, 0x00),
                                   {0x92, kLead, 0x99, 0x92, kPair, 0xAC, 0x02},
                                   first ? note : Bytes{},
                                   {0xAC, 0x00},
                                   second ? note : Bytes{},
                                   {0x92, kPass - kPair, 0x98}}));
        return ntdlib::dse::Song::Parse(files::SongFile(all));
    };
    const ntdlib::dse::Song song =
        kind == TakenStrike::kRefused ? with_pair(true, true) : ntdlib::dse::Song::Parse(files::SongFile(common));
    SequenceFiles files = test.Song();
    files.song = &song;
    constexpr int kTicks = 350;

    const std::vector<std::vector<ntdlib::ntr::SoundOutput>> renders = TickRenders(files, kTicks);
    std::vector<bool> right_silent;
    for (const std::vector<ntdlib::ntr::SoundOutput>& out : renders)
    {
        right_silent.push_back(
            std::ranges::all_of(out, [](const ntdlib::ntr::SoundOutput& s) { return s.right == 0x200; }));
    }
    const std::vector<int> driver_ticks = DriverTicksOfTrack(files, kTicks);
    const Conversion c = ConvertSequence(files, "song", {}, kProgram);
    const Performance& p = c.performance;

    if (kind == TakenStrike::kRefused)
    {
        const ntdlib::dse::Song without_first = with_pair(false, true);
        const ntdlib::dse::Song without_second = with_pair(true, false);
        SequenceFiles other = test.Song();
        other.song = &without_first;
        Check(TickRenders(other, kTicks) == renders, "dse::Player: the song plays as the song without the first note");
        other.song = &without_second;
        Check(TickRenders(other, kTicks) != renders, "dse::Player: the second note of the key sounds");
        const auto refused = [](const UnstartedNote& note)
        {
            return note.track == 7 && note.tick == kLead + kPair;
        };
        Check(std::ranges::count_if(p.unstarted, refused) == 1, "the first note of the key gets no voice");
        Check(NoteOnsBefore(p, 7, kLead + kPass) == std::vector<uint32_t>{kLead + kPair},
              "the loop contains the second note of the key");
    }

    std::vector<int> full;
    std::array<std::vector<int>, kPasses> drifted;
    for (int pass = 0; pass < kPasses; pass++)
    {
        const int start = kLead + pass * kPass;
        const auto sounding = [&](int tick)
        {
            return !right_silent.at(static_cast<std::size_t>(driver_ticks.at(static_cast<std::size_t>(tick))));
        };
        if (sounding(start + 4))
        {
            full.push_back(pass);
        }
        for (int n = 0; drifting && n < kDrifting; n++)
        {
            const int strike = kFirstDrifting + n * kGap;
            if (PlaysStrike(right_silent, driver_ticks, start + strike))
            {
                drifted.at(static_cast<std::size_t>(pass)).push_back(strike);
            }
        }
    }

    Check(full == std::vector<int>{1, 2, 3, 4, 5, 6}, "dse::Player: the full note is silent in the first pass only");
    if (drifting)
    {
        std::vector<int> once;
        std::ranges::set_symmetric_difference(drifted[0], drifted[1], std::back_inserter(once));
        Check(!once.empty() && drifted[1] != drifted[2] && drifted[2] != drifted[3],
              "dse::Player: the notes that another note cuts differ from pass to pass");
        Check(p.loop && p.loop->start == kLead && p.loop->end == kLead + kPass, "the loop marks the first pass");
        Check(ExcusedStrikes(p) == 1 + once.size(),
              "the approximations count the full note and the others: " + std::to_string(ExcusedStrikes(p)) + ", " +
                  std::to_string(once.size()) + " of them others");
    }
    else
    {
        Check(p.loop && p.loop->start == kLead + kPass && p.loop->end == kLead + 2 * kPass,
              "the loop marks the second pass");
        Check(ExcusedStrikes(p) == 0, "the test of the loop left out no strike");
    }
    CheckFiles(c, "the taken strike");
}

// The level in dB against the note's at which the line of a volume LFO counts a silent half of a square
// (PlayedSwingOf): 40 dB below the note.
constexpr double kSilentHalfDb = -40.0;

// A track of a sound effect: key 48 of program 0 at `velocity`, held for 192 ticks.
Bytes HeldNoteTrack(uint8_t velocity)
{
    return files::Join({{1, 0, 0, 0},
                        {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                        files::Note(velocity, 0, 0, 0xC0, 1),
                        {0x92, 0xC0, 0x98}});
}

// What dse::Player plays of a volume LFO: the shift and the swing in dB of the straight line that fits the level of
// each tick against `reference`, the direction in which the level first moves, the lowest and the highest change, and
// the mean power of the changes in dB.
struct PlayedSwing
{
    double shift = 0.0;
    double swing = 0.0;
    double first_move = 0.0;
    double lowest = 0.0;
    double highest = 0.0;
    double power_mean = 0.0;
};

// The swing of `levels` against `reference` from tick `from`. A triangle spends as long at each value of its swing.
// The changes in order, against values spread evenly from -1 to 1, therefore give the straight line that fits them
// best, by least squares with each change weighted by its power where `by_power`, with its peak at most at `cap`. A
// listener and the windows of a measure follow the power. A `square` spends half of each cycle at each end, and the
// line runs through its two levels (SquareLevels). A tick in which the square jumps contains some of each level, and
// the middles of the halves leave such ticks out. A silent half counts at kSilentHalfDb. A line in dB can't reach
// silence, and the conversion's lines stop there. The first move is the sum of the changes over the first
// `first_ticks` ticks that sound. The mean power takes every tick from `from`.
PlayedSwing PlayedSwingOf(const std::vector<double>& levels, const std::vector<double>& reference, std::size_t from,
                          std::size_t first_ticks, bool square, double cap, bool by_power = true)
{
    PlayedSwing played;
    const auto sounds = std::ranges::find_if(reference, [](double level) { return level > -200.0; });
    const auto start = static_cast<std::size_t>(sounds - reference.begin());
    for (std::size_t t = start; t < std::min(levels.size(), start + first_ticks); t++)
    {
        played.first_move += levels[t] - reference[t];
    }

    std::vector<double> changes;
    for (std::size_t t = from; t < levels.size(); t++)
    {
        changes.push_back(levels[t] - reference[t]);
    }
    played.power_mean = ntdlib::testing::PowerMeanDb(changes);
    std::ranges::sort(changes);
    played.lowest = changes.front();
    played.highest = changes.back();

    if (square)
    {
        const auto [quietest, high] = ntdlib::testing::SquareLevels(changes, 1.0);
        const double low = std::max(quietest, kSilentHalfDb);
        played.shift = (low + high) / 2.0;
        played.swing = (high - low) / 2.0;
        return played;
    }

    const auto count = static_cast<double>(changes.size());
    const auto w_of = [count](std::size_t i)
    {
        return (2.0 * static_cast<double>(i) + 1.0) / count - 1.0;
    };
    const auto power_of = [&changes, by_power](std::size_t i)
    {
        return by_power ? std::pow(10.0, changes[i] / 10.0) : 1.0;
    };
    double sum_p = 0.0;
    double sum_pw = 0.0;
    double sum_pww = 0.0;
    double sum_pd = 0.0;
    double sum_pdw = 0.0;
    for (std::size_t i = 0; i < changes.size(); i++)
    {
        const double p = power_of(i);
        const double w = w_of(i);
        sum_p += p;
        sum_pw += p * w;
        sum_pww += p * w * w;
        sum_pd += p * changes[i];
        sum_pdw += p * changes[i] * w;
    }
    const double determinant = sum_p * sum_pww - sum_pw * sum_pw;
    played.shift = (sum_pd * sum_pww - sum_pdw * sum_pw) / determinant;
    played.swing = (sum_p * sum_pdw - sum_pw * sum_pd) / determinant;

    // A line whose peak passes `cap` runs through it at the peak's end, and its slope fits the rest.
    if (played.shift + std::abs(played.swing) > cap)
    {
        const double peak = played.swing > 0.0 ? 1.0 : -1.0;
        double sum_dw = 0.0;
        double sum_ww = 0.0;
        for (std::size_t i = 0; i < changes.size(); i++)
        {
            sum_dw += power_of(i) * (changes[i] - cap) * (w_of(i) - peak);
            sum_ww += power_of(i) * (w_of(i) - peak) * (w_of(i) - peak);
        }
        played.swing = sum_dw / sum_ww;
        played.shift = cap - peak * played.swing;
    }
    return played;
}

// The driver adds a volume LFO to the note's level and holds the sum from 0 to 127 before it squares it (0x02074194).
// Program 0's split plays at 110 of 127. An LFO of waveform 2 swings over 1,024 / 16 = 64 steps of the level, from 0 to
// the side of its amplitude, in phases of 100 ms. With an amplitude of 1,024, the level rises first, from 110 up to
// 174, and the driver holds it at 127. With -1,024, it falls first, from 110 down to 46. Waveform 1 is a square that
// jumps between the amplitude above and below 0: with 1,024, the level jumps from 110 up to 174, held at 127, and down
// to 46. In the fourth case the split plays at 127, and the square of -1,024 jumps between 63 and 191, held at 127:
// only the hold makes the shift. In the fifth case the split plays at 80, and an amplitude of 2,048 raises the level
// from 80 up to 208, held at 127 for most of each cycle. In the last case the split plays at 60, and the square of
// 1,024 jumps between 124 and -4, held at 0. Its low half is silent. Each note sounds at velocity 127 for 192 ticks.
//
// dse::Player's render anchors the swing: the level of each tick against the same note without the LFO, over the six
// cycles from tick 60, where the envelope sustains (PlayedSwingOf). The render's peaks are the levels that the driver
// holds: 127 or 124 at the top, and 46, 63, 80 or silence at the bottom. The line in dB that fits the render best,
// weighted by the power, can peak above the held level of 127. Its peak is then held there, and its slope fits the
// rest: 0.9 dB of swing in place of about 1.9 in the fifth case. A square's line runs through its two levels, a silent
// one at kSilentHalfDb: +12.6 and -40 dB in the last case. A fit weighted by the power would give the silent half no
// weight, and the line would lose its swing. The mean of the line and half its swing are the shift of the zone's level
// and the depth of its LFO, in the SoundFont and in the SFZ file. The sign of the depth is the direction in which the
// render first moves: the LFOs of both formats start by rising. The approximations list the waveform. SoundFont plays
// it as a triangle. For a target that plays no volume LFO (PerformOptions::volume_lfos_as_mean_power), the SoundFont's
// zone plays at the render's mean power, without an LFO, and the approximations list the LFO at its mean level instead.
void TestVolumeLfoSwing()
{
    const Bytes track = HeldNoteTrack(0x7F);
    const ntdlib::dse::SoundEffects effects = EffectOf(track);
    const std::string triangle = "LFO waveform other than a triangle (a triangle in SoundFont)";
    const std::string mean_level = "volume LFO (played at its mean level)";

    struct Case
    {
        uint8_t waveform;
        int32_t amplitude;
        uint8_t volume; // the split's
        double highest; // the levels that the driver holds at the LFO's peaks
        double lowest;
    };
    for (const Case& lfo_case :
         {Case{2, 1024, 0x6E, 127, 110}, Case{2, -1024, 0x6E, 110, 46}, Case{1, 1024, 0x6E, 127, 46},
          Case{1, -1024, 0x7F, 127, 63}, Case{2, 2048, 0x50, 127, 80}, Case{1, 1024, 60, 124, 0}})
    {
        const auto& [waveform, amplitude, volume, highest, lowest] = lfo_case;
        TestFiles plain;
        plain.bank.instruments->programs.at(0)->splits.at(0)[ntdlib::dse::SplitView::kVolume] = volume;
        const std::vector<double> reference = TickLevels(plain, effects, 180);
        const Conversion plain_conversion = ConvertEffect(plain, track);
        const std::pair<int, int> reference_zone = ntdlib::testing::AttenuationAndVolumeLfo(plain_conversion.sf2);
        const double reference_volume = RegionOpcode(plain_conversion.sfz, " volume=");
        Check(reference_zone.second == 0 && RegionOpcode(plain_conversion.sfz, " lfo1_volume=") == 0.0,
              "a program without a volume LFO");

        TestFiles test = plain;
        std::array<uint8_t, 0x10>& lfo = test.bank.instruments->programs.at(0)->lfos.at(0);
        lfo = {0x00, 1, 2, waveform};
        xsflib::StoreLe32(&lfo[4], static_cast<uint32_t>(amplitude));
        xsflib::StoreLe16(&lfo[8], 100);
        const PlayedSwing played = PlayedSwingOf(TickLevels(test, effects, 180), reference, 60, 5, waveform == 1,
                                                 40.0 * std::log10(127.0 / volume));
        const double direction = played.first_move > 0.0 ? 1.0 : -1.0;
        const std::string name = "the volume LFO of waveform " + std::to_string(waveform) + " and amplitude " +
                                 std::to_string(amplitude) + " at " + std::to_string(volume);
        Check(amplitude > 0 ? played.first_move > 0.5 : played.first_move < -0.5,
              name + ": dse::Player's level first moves with the amplitude");
        const bool low_matches =
            lowest == 0.0 ? played.lowest < -60.0 : std::abs(played.lowest - 40.0 * std::log10(lowest / volume)) < 0.5;
        Check(std::abs(played.highest - 40.0 * std::log10(highest / volume)) < 0.5 && low_matches,
              name + ": dse::Player's peaks: " + std::to_string(played.highest) + " and " +
                  std::to_string(played.lowest) + " dB");

        // Players apply 0.4 of the attenuation generator (seqlib::sf2::ToZoneAttenuation).
        const Conversion c = ConvertEffect(test, track);
        const std::pair<int, int> zone = ntdlib::testing::AttenuationAndVolumeLfo(c.sf2);
        const double sf2_shift = 0.4 * (reference_zone.first - zone.first) / 10.0;
        const double sf2_swing = zone.second / 10.0;
        Check(std::abs(played.shift - sf2_shift) < 0.3 && std::abs(direction * played.swing - sf2_swing) < 0.3,
              name + ": the SoundFont's level and swing are dse::Player's: " + std::to_string(sf2_shift) + " and " +
                  std::to_string(sf2_swing) + " dB, against " + std::to_string(played.shift) + " and " +
                  std::to_string(direction * played.swing));
        Check(c.performance.approximations.contains(triangle) && !c.performance.approximations.contains(mean_level),
              name + ": the SoundFont plays the LFO as a triangle");

        const double sfz_shift = RegionOpcode(c.sfz, " volume=") - reference_volume;
        const double sfz_swing = RegionOpcode(c.sfz, " lfo1_volume=");
        Check(std::abs(played.shift - sfz_shift) < 0.3 && std::abs(direction * played.swing - sfz_swing) < 0.3,
              name + ": the SFZ file's level and swing are dse::Player's");

        SequenceFiles effect = test.Song();
        effect.song = nullptr;
        effect.effects = &effects;
        const Conversion mean = ConvertSequence(effect, "fx_000", {.volume_lfos_as_mean_power = true}, kProgram);
        const std::pair<int, int> mean_zone = ntdlib::testing::AttenuationAndVolumeLfo(mean.sf2);
        const double mean_shift = 0.4 * (reference_zone.first - mean_zone.first) / 10.0;
        Check(std::abs(played.power_mean - mean_shift) < 0.3 && mean_zone.second == 0,
              name + ": without volume LFOs, the SoundFont's level is dse::Player's mean power: " +
                  std::to_string(mean_shift) + " dB, against " + std::to_string(played.power_mean));
        Check(
            mean.performance.approximations.contains(mean_level) && !mean.performance.approximations.contains(triangle),
            name + ": without volume LFOs, the approximations list the LFO at its mean level");
    }
}

// What the velocity modulators of the first zone of `sf2` that plays at `velocity` add to generator `destination`, as
// players read them (section 8.2.1, seqlib::sf2::SourceValueAt). A modulator with an amount source adds the product
// of the two sources. A concave modulator onto the attenuation without an amount source replaces the default one
// (seqlib::sf2::kVelocityToAttenuation), and adds its amount less the default amount.
double VelocityModulation(const std::vector<uint8_t>& sf2, uint16_t destination, int velocity)
{
    const auto value = [velocity](uint16_t source)
    {
        return source == seqlib::sf2::kNoController ? 1.0 : seqlib::sf2::SourceValueAt(source, velocity);
    };

    const seqlib::sf2::Records records = seqlib::sf2::Read(sf2);
    const std::optional<std::size_t> zone = ntdlib::testing::ZoneAtVelocity(records, velocity);
    double sum = 0.0;
    for (const seqlib::sf2::Modulator& m : zone ? records.ZoneModulators(*zone) : std::vector<seqlib::sf2::Modulator>{})
    {
        if (m.dest == destination)
        {
            const seqlib::sf2::Modulator& standard = seqlib::sf2::kVelocityToAttenuation;
            const bool default_one =
                m.dest == standard.dest && m.source == standard.source && m.amount_source == standard.amount_source;
            sum += (m.amount - (default_one ? standard.amount : 0)) * value(m.source) * value(m.amount_source);
        }
    }

    return sum;
}

// The gain of the first region of `sfz` at `velocity` against velocity 127, in dB, as sfizz plays its amp_velcurve_N:
// straight lines in amplitude between the points, from 0 at velocity 0 to 1 at 127. Without points, the gain is the
// square of the velocity's share.
double SfzVelocityGainDb(const seqlib::sfz::Instruments& sfz, int velocity)
{
    std::map<int, double> points = {{0, 0.0}, {127, 1.0}};
    for (int v = 1; v < 127; v++)
    {
        const std::string opcode = " amp_velcurve_" + std::to_string(v) + "=";
        if (const double value = RegionOpcode(sfz, opcode); value != 0.0)
        {
            points[v] = value;
        }
    }
    if (points.size() == 2)
    {
        return 40.0 * std::log10(velocity / 127.0);
    }

    const auto above = points.lower_bound(velocity);
    const auto below = std::prev(above);
    if (above->first == velocity)
    {
        return 20.0 * std::log10(above->second);
    }
    const double share = static_cast<double>(velocity - below->first) / (above->first - below->first);
    return 20.0 * std::log10(below->second + share * (above->second - below->second));
}

// The value at `velocity` of the curve of index `index` in `sfz`'s files, from its <curve> header (sfizz's curves join
// their points with straight lines), or 0 without one.
double SfzCurveValue(const seqlib::sfz::Instruments& sfz, int index, int velocity)
{
    const std::string header = "<curve> curve_index=" + std::to_string(index);
    for (const seqlib::sfz::File& file : sfz.files)
    {
        const std::size_t at = file.text.find(header);
        if (at == std::string::npos)
        {
            continue;
        }

        char name[8];
        std::snprintf(name, sizeof(name), "v%03d=", velocity);
        const std::size_t found = file.text.find(name, at);
        return found != std::string::npos ? std::stod(file.text.substr(found + 5)) : 0.0;
    }

    return 0.0;
}

// A volume LFO at velocities below 127. The driver's note level is the velocity times the split's volume over 127, and
// it adds the LFO to that level before it squares the sum (0x02074194). The shift and the swing in dB therefore change
// with the velocity. Program 0's split plays at 110. An LFO of waveform 2 with an amplitude of 1,024 raises the level
// by up to 64 steps, from 0. At velocity 127, it rises from 110 and the driver holds it at 127. At velocity 40, it
// rises from 34 to 98. The line that the power weights is then about 11.1 dB louder, with a swing of about 7.9 dB. At
// velocity 127 the two are 2.2 and 0.3 dB. An amplitude of -512 lowers the level by up to 32 steps. A triangle of
// waveform 3 swings around the level. The lowest steps of the hardware volume are coarse, and the cases keep the level
// above them.
//
// dse::Player's render anchors each velocity: the level of each tick against the same note without the LFO
// (PlayedSwingOf). The SoundFont's level and swing at the velocity are its generators with its velocity modulators,
// as players read them (VelocityModulation). The modulators fit the driver over every velocity, within 1 dB in these
// cases. The SFZ file's level and swing are its volume with amp_velcurve_N, and its lfo1_volume with the curve of
// lfo1_volume_oncc131. Without the modulators and the curves, both formats would play velocity 127's shift and swing at
// every velocity. For a target that plays no volume LFO, the SoundFont's zone at the velocity plays at the render's
// mean power, within kMeanPowerRangeDb. A zone can't play louder than its attenuation allows: the plain zone's
// attenuation is the most. A target whose regions have no velocity ranges, as a bank of the DS, takes one zone over
// every velocity, at the mean power that dse::Player's render gives at velocity 127.
void TestVolumeLfoByVelocity()
{
    struct Case
    {
        uint8_t waveform;
        int32_t amplitude;
        int velocity;
    };
    for (const Case& lfo_case : {Case{2, 1024, 96}, Case{2, 1024, 64}, Case{2, 1024, 40}, Case{2, -512, 112},
                                 Case{2, -512, 90}, Case{3, 1024, 100}, Case{3, 512, 72}})
    {
        const auto& [waveform, amplitude, velocity] = lfo_case;
        const Bytes track = HeldNoteTrack(static_cast<uint8_t>(velocity));
        const ntdlib::dse::SoundEffects effects = EffectOf(track);
        const TestFiles plain;
        const std::vector<double> reference = TickLevels(plain, effects, 180);
        const Conversion plain_conversion = ConvertEffect(plain, track);
        const std::pair<int, int> reference_zone = ntdlib::testing::AttenuationAndVolumeLfo(plain_conversion.sf2);
        const double reference_volume = RegionOpcode(plain_conversion.sfz, " volume=");

        TestFiles test = plain;
        std::array<uint8_t, 0x10>& lfo = test.bank.instruments->programs.at(0)->lfos.at(0);
        lfo = {0x00, 1, 2, waveform};
        xsflib::StoreLe32(&lfo[4], static_cast<uint32_t>(amplitude));
        xsflib::StoreLe16(&lfo[8], 100);
        const double level = velocity * 110.0 / 127.0;
        const PlayedSwing played =
            PlayedSwingOf(TickLevels(test, effects, 180), reference, 60, 5, false, 40.0 * std::log10(127.0 / level));
        const double direction = played.first_move > 0.0 ? 1.0 : -1.0;
        const std::string name = "the volume LFO of waveform " + std::to_string(waveform) + " and amplitude " +
                                 std::to_string(amplitude) + " at velocity " + std::to_string(velocity);

        // Players apply 0.4 of the attenuation generator, and the modulators in full.
        const Conversion c = ConvertEffect(test, track);
        const std::pair<int, int> zone = ntdlib::testing::AttenuationAndVolumeLfo(c.sf2);
        const double sf2_shift = 0.4 * (reference_zone.first - zone.first) / 10.0 -
                                 VelocityModulation(c.sf2, seqlib::sf2::kInitialAttenuation, velocity) / 10.0;
        const double sf2_swing =
            (zone.second + VelocityModulation(c.sf2, seqlib::sf2::kModLfoToVolume, velocity)) / 10.0;
        Check(std::abs(played.shift - sf2_shift) < 1.0 && std::abs(direction * played.swing - sf2_swing) < 1.0,
              name + ": the SoundFont's level and swing are dse::Player's: " + std::to_string(sf2_shift) + " and " +
                  std::to_string(sf2_swing) + " dB, against " + std::to_string(played.shift) + " and " +
                  std::to_string(direction * played.swing));

        const double sfz_shift = RegionOpcode(c.sfz, " volume=") - reference_volume +
                                 SfzVelocityGainDb(c.sfz, velocity) - 40.0 * std::log10(velocity / 127.0);
        const auto curve = static_cast<int>(RegionOpcode(c.sfz, " lfo1_volume_curvecc131="));
        const double sfz_swing = RegionOpcode(c.sfz, " lfo1_volume=") +
                                 RegionOpcode(c.sfz, " lfo1_volume_oncc131=") * SfzCurveValue(c.sfz, curve, velocity);
        Check(std::abs(played.shift - sfz_shift) < 0.5 && std::abs(direction * played.swing - sfz_swing) < 0.5,
              name + ": the SFZ file's level and swing are dse::Player's: " + std::to_string(sfz_shift) + " and " +
                  std::to_string(sfz_swing) + " dB");

        SequenceFiles effect = test.Song();
        effect.song = nullptr;
        effect.effects = &effects;
        const Conversion mean = ConvertSequence(effect, "fx_000", {.volume_lfos_as_mean_power = true}, kProgram);
        const double most = 0.4 * reference_zone.first / 10.0;
        const double mean_shift =
            0.4 * (reference_zone.first - ntdlib::testing::AttenuationAndVolumeLfo(mean.sf2, velocity).first) / 10.0;
        Check(std::abs(std::min(played.power_mean, most) - mean_shift) < kMeanPowerRangeDb + 0.3,
              name + ": without volume LFOs, the SoundFont's zone at the velocity plays at dse::Player's mean power: " +
                  std::to_string(mean_shift) + " dB, against " + std::to_string(played.power_mean));

        const Bytes full_track = HeldNoteTrack(0x7F);
        const ntdlib::dse::SoundEffects full_effects = EffectOf(full_track);
        const PlayedSwing played_full =
            PlayedSwingOf(TickLevels(test, full_effects, 180), TickLevels(plain, full_effects, 180), 60, 5, false,
                          40.0 * std::log10(127.0 / 110.0));
        const Conversion single = ConvertSequence(
            effect, "fx_000", {.volume_lfos_as_mean_power = true, .one_velocity_range = true}, kProgram);
        const int single_low = ntdlib::testing::AttenuationAndVolumeLfo(single.sf2, 1).first;
        const int single_at = ntdlib::testing::AttenuationAndVolumeLfo(single.sf2, velocity).first;
        const int single_high = ntdlib::testing::AttenuationAndVolumeLfo(single.sf2, 127).first;
        const double single_shift = 0.4 * (reference_zone.first - single_high) / 10.0;
        Check(single_low == single_at && single_at == single_high &&
                  std::abs(std::min(played_full.power_mean, most) - single_shift) < 0.3,
              name + ": with one velocity range, one zone plays dse::Player's mean power at velocity 127: " +
                  std::to_string(single_shift) + " dB, against " + std::to_string(played_full.power_mean));
    }
}

// The mean power in dB of a line in dB with `shift` and `swing` over values spread evenly from -1 to 1: the level of
// a triangle LFO of that line, as a measure's windows follow it.
double LinePowerDb(double shift, double swing)
{
    constexpr int kPoints = 256;
    double power = 0.0;
    for (int i = 0; i < kPoints; i++)
    {
        const double w = (2.0 * i + 1.0) / kPoints - 1.0;
        power += std::pow(10.0, (shift + swing * w) / 10.0);
    }

    return 10.0 * std::log10(power / kPoints);
}

// A wide triangle. Program 0's split plays at 50 and sustains at 127. A triangle of waveform 3 with an amplitude of
// 1,280 swings the level by 2 * 1,280 / 64 = 40 steps around it, from 10 to 90: 0.8 of the note's level. The driver
// squares the level, and its power swings from -28 dB to +10.2 dB. The quiet half of the swing spans far more dB than
// the loud half, and a listener and a measure's windows follow the power. dse::Player's render anchors the swing
// (PlayedSwingOf). A line fitted in mean dB to the render passes the render's peak by more than 2.5 dB and its mean
// power by more than 1 dB. The line weighted by the power stays within 1 dB of the peak and 0.3 dB of the mean power.
// The SoundFont's and the SFZ file's lines are the weighted line's: their peaks and mean powers are the render's.
void TestWideVolumeLfo()
{
    const Bytes track = HeldNoteTrack(0x7F);
    const ntdlib::dse::SoundEffects effects = EffectOf(track);
    TestFiles plain;
    std::span<uint8_t> split = plain.bank.instruments->programs.at(0)->splits.at(0);
    split[ntdlib::dse::SplitView::kVolume] = 50;
    split[ntdlib::dse::SplitView::kSustainLevel] = 0x7F;
    const std::vector<double> reference = TickLevels(plain, effects, 180);
    const Conversion plain_conversion = ConvertEffect(plain, track);
    const int reference_attenuation = ntdlib::testing::AttenuationAndVolumeLfo(plain_conversion.sf2).first;
    const double reference_volume = RegionOpcode(plain_conversion.sfz, " volume=");

    TestFiles test = plain;
    std::array<uint8_t, 0x10>& lfo = test.bank.instruments->programs.at(0)->lfos.at(0);
    lfo = {0x00, 1, 2, 3};
    xsflib::StoreLe32(&lfo[4], 1280);
    xsflib::StoreLe16(&lfo[8], 100);
    const std::vector<double> levels = TickLevels(test, effects, 180);
    const double cap = 40.0 * std::log10(127.0 / 50.0);
    const PlayedSwing played = PlayedSwingOf(levels, reference, 60, 5, false, cap);
    const PlayedSwing mean_db = PlayedSwingOf(levels, reference, 60, 5, false, cap, false);
    const auto peak_of = [](double shift, double swing)
    {
        return shift + std::abs(swing);
    };
    Check(peak_of(mean_db.shift, mean_db.swing) - played.highest > 2.5 &&
              LinePowerDb(mean_db.shift, mean_db.swing) - played.power_mean > 1.0,
          "dse::Player: a line in mean dB passes the render's peak and mean power: " +
              std::to_string(peak_of(mean_db.shift, mean_db.swing)) + " and " +
              std::to_string(LinePowerDb(mean_db.shift, mean_db.swing)) + " dB, against " +
              std::to_string(played.highest) + " and " + std::to_string(played.power_mean));
    Check(std::abs(peak_of(played.shift, played.swing) - played.highest) < 1.0 &&
              std::abs(LinePowerDb(played.shift, played.swing) - played.power_mean) < 0.3,
          "dse::Player: the line weighted by the power keeps the render's peak and mean power: " +
              std::to_string(peak_of(played.shift, played.swing)) + " and " +
              std::to_string(LinePowerDb(played.shift, played.swing)) + " dB");

    // Players apply 0.4 of the attenuation generator.
    const Conversion c = ConvertEffect(test, track);
    const std::pair<int, int> zone = ntdlib::testing::AttenuationAndVolumeLfo(c.sf2);
    const double sf2_shift = 0.4 * (reference_attenuation - zone.first) / 10.0;
    const double sf2_swing = zone.second / 10.0;
    Check(std::abs(peak_of(sf2_shift, sf2_swing) - played.highest) < 1.0 &&
              std::abs(LinePowerDb(sf2_shift, sf2_swing) - played.power_mean) < 0.3,
          "the SoundFont's line keeps the render's peak and mean power: " +
              std::to_string(peak_of(sf2_shift, sf2_swing)) + " and " +
              std::to_string(LinePowerDb(sf2_shift, sf2_swing)) + " dB, against " + std::to_string(played.highest) +
              " and " + std::to_string(played.power_mean));

    const double sfz_shift = RegionOpcode(c.sfz, " volume=") - reference_volume;
    const double sfz_swing = RegionOpcode(c.sfz, " lfo1_volume=");
    Check(
        std::abs(peak_of(sfz_shift, sfz_swing) - played.highest) < 1.0 &&
            std::abs(LinePowerDb(sfz_shift, sfz_swing) - played.power_mean) < 0.3,
        "the SFZ file's line keeps the render's peak and mean power: " + std::to_string(peak_of(sfz_shift, sfz_swing)) +
            " and " + std::to_string(LinePowerDb(sfz_shift, sfz_swing)) + " dB");
}

// The test's files with program 2's LFOs replaced by `lfo` alone, and its PSG split panned to `pan`.
TestFiles PsgWithLfo(const files::Lfo& lfo, uint8_t pan)
{
    TestFiles test;
    ntdlib::dse::Program& program = *test.bank.instruments->programs.at(2);
    for (std::array<uint8_t, 0x10>& slot : program.lfos)
    {
        slot = {};
    }
    std::array<uint8_t, 0x10>& slot = program.lfos.at(0);
    slot = {0x00, lfo.type, lfo.output, lfo.waveform};
    xsflib::StoreLe32(&slot[4], static_cast<uint32_t>(lfo.amplitude));
    xsflib::StoreLe16(&slot[8], lfo.phase);
    xsflib::StoreLe16(&slot[10], lfo.delay);
    xsflib::StoreLe16(&slot[12], lfo.envelope);
    program.splits.at(0)[ntdlib::dse::SplitView::kPan] = pan;

    return test;
}

// dse::Player's render of a sound effect, its samples from tick `from` up to tick `to`.
std::vector<ntdlib::ntr::SoundOutput> RenderedSamples(const TestFiles& test, const ntdlib::dse::SoundEffects& effects,
                                                      int from, int to)
{
    SequenceFiles effect = test.Song();
    effect.song = nullptr;
    effect.effects = &effects;
    const std::vector<std::vector<ntdlib::ntr::SoundOutput>> ticks = TickRenders(effect, to);
    std::vector<ntdlib::ntr::SoundOutput> samples;
    for (int t = from; t < to; t++)
    {
        samples.insert(samples.end(), ticks[static_cast<std::size_t>(t)].begin(),
                       ticks[static_cast<std::size_t>(t)].end());
    }

    return samples;
}

// The cycles a sample of a square wave in `samples`: its rising crossings of the bias on the left side, from the first
// to the last.
double CyclesPerSample(const std::vector<ntdlib::ntr::SoundOutput>& samples)
{
    std::vector<std::size_t> rises;
    for (std::size_t i = 1; i < samples.size(); i++)
    {
        if (samples[i - 1].left < 0x200 && samples[i].left >= 0x200)
        {
            rises.push_back(i);
        }
    }

    return rises.size() > 1 ? static_cast<double>(rises.size() - 1) / static_cast<double>(rises.back() - rises.front())
                            : 0.0;
}

// The right side's share of the amplitude of `samples`, about the bias.
double RightShare(std::span<const ntdlib::ntr::SoundOutput> samples)
{
    double left = 0.0;
    double right = 0.0;
    for (const ntdlib::ntr::SoundOutput& s : samples)
    {
        left += std::abs(s.left - 0x200);
        right += std::abs(s.right - 0x200);
    }

    return left + right > 0.0 ? right / (left + right) : 0.5;
}

// The pitch of the zone of the first region in cents, against key 0 (the root key, the coarse and the fine tuning).
double Sf2ZoneCents(const std::vector<uint8_t>& sf2)
{
    const seqlib::sf2::Records records = seqlib::sf2::Read(sf2);
    const std::map<uint16_t, uint16_t> gens = records.ZoneGens(*ntdlib::testing::ZoneAtVelocity(records, 127));
    const auto gen = [&](uint16_t op)
    {
        const auto found = gens.find(op);
        return found != gens.end() ? static_cast<int16_t>(found->second) : 0;
    };

    return 100.0 * (gen(seqlib::sf2::kCoarseTune) - gen(seqlib::sf2::kOverridingRootKey)) + gen(seqlib::sf2::kFineTune);
}

// The same for the region of the SFZ files that plays `key`.
double SfzRegionCents(const seqlib::sfz::Instruments& sfz, int key)
{
    return 100.0 * (RegionOpcode(sfz, " transpose=", key) - RegionOpcode(sfz, " pitch_keycenter=", key)) +
           RegionOpcode(sfz, " tune=", key);
}

// The pan generator of the zone of the first region.
int Sf2ZonePan(const std::vector<uint8_t>& sf2)
{
    const seqlib::sf2::Records records = seqlib::sf2::Read(sf2);
    const std::map<uint16_t, uint16_t> gens = records.ZoneGens(*ntdlib::testing::ZoneAtVelocity(records, 127));
    const auto found = gens.find(seqlib::sf2::kPan);
    return found != gens.end() ? static_cast<int16_t>(found->second) : 0;
}

// A pitch LFO and a pan LFO that swing from 0 to one side. The voice update adds an LFO's output to the voice's pitch
// and pan (0x02074194). Most waveforms swing from 0 to one side, and the sound moves to that side on average.
// SoundFont's vibrato swings around the zone's tuning, and SoundFont holds no pan LFO. The zone's tuning and pan
// therefore take the middle of the swing. Program 2 plays the PSG's square wave. An LFO of waveform 2 with an amplitude
// of 64 raises the pitch by up to 4 * 64 / 256 semitones, 100 cents, from 0: 50 cents on average. One with an amplitude
// of 512 moves the pan by up to 4 * 512 / 64 = 32 steps: 16 steps on average, from 64 to 80.
//
// dse::Player's render anchors both. The pitch is the rate of the square's rising crossings over 12 whole cycles of the
// LFO, against the same note without the LFO. The pan is the right side's share of each tick's amplitude, matched to
// the renders of notes panned 0 to 127 without the LFO, and averaged over 12 cycles. The SoundFont's zone and the SFZ
// region take the render's mean pitch within 2 cents, and its mean pan within a step. An LFO with a delay of 200 ms
// plays the note at its pitch until then. The SFZ file's LFO takes the middle in lfo1_offset, and its region keeps
// the note's tuning. The SoundFont holds the middle from the note's start, and the approximations list the time
// before the delay ends.
void TestLfoCentres()
{
    const Bytes track = files::Join({{1, 0, 0, 0},
                                     {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x02, 0xE0, 0x7F, 0xE8, 0x40},
                                     files::Note(0x7F, 0, 0, 0xF0, 1),
                                     {0x92, 0xF0, 0x98}});
    const ntdlib::dse::SoundEffects effects = EffectOf(track);
    constexpr int kFrom = 40; // the LFO's cycle lasts 10 ticks
    constexpr int kTo = 160;

    // The pitch.
    const TestFiles plain = PsgWithLfo({}, 0x40);
    const TestFiles pitch = PsgWithLfo({.type = 1, .output = 1, .waveform = 2, .amplitude = 64, .phase = 50}, 0x40);
    const double plain_rate = CyclesPerSample(RenderedSamples(plain, effects, kFrom, kTo));
    const double played_cents =
        1200.0 * std::log2(CyclesPerSample(RenderedSamples(pitch, effects, kFrom, kTo)) / plain_rate);
    const Conversion plain_conversion = ConvertEffect(plain, track);
    const Conversion pitch_conversion = ConvertEffect(pitch, track);
    const int key = EventsOf(plain_conversion.performance, 0, EventKind::kNoteOn).at(0).key;
    Check(std::abs(played_cents - 50.0) < 2.0,
          "dse::Player plays the pitch LFO 50 cents sharp on average: " + std::to_string(played_cents));
    Check(std::abs(Sf2ZoneCents(pitch_conversion.sf2) - Sf2ZoneCents(plain_conversion.sf2) - played_cents) < 2.0,
          "the SoundFont zone takes the middle of the pitch LFO");
    Check(std::abs(SfzRegionCents(pitch_conversion.sfz, key) - SfzRegionCents(plain_conversion.sfz, key) -
                   played_cents) < 2.0,
          "the SFZ region takes the middle of the pitch LFO");

    // The pan.
    std::vector<double> shares;
    for (int pan = 0; pan < 128; pan++)
    {
        shares.push_back(
            RightShare(RenderedSamples(PsgWithLfo({}, static_cast<uint8_t>(pan)), effects, kFrom, kFrom + 1)));
    }
    const TestFiles panned = PsgWithLfo({.type = 1, .output = 3, .waveform = 2, .amplitude = 512, .phase = 50}, 0x40);
    const std::vector<ntdlib::ntr::SoundOutput> samples = RenderedSamples(panned, effects, kFrom, kTo);
    const std::size_t per_tick = samples.size() / (kTo - kFrom);
    double sum = 0.0;
    for (std::size_t at = 0; at + per_tick <= samples.size(); at += per_tick)
    {
        const double share = RightShare(std::span(samples).subspan(at, per_tick));
        const auto nearest =
            std::ranges::min_element(shares, {}, [share](double s) { return std::abs(s - share); }) - shares.begin();
        sum += static_cast<double>(nearest);
    }
    const double played_pan = sum / (kTo - kFrom);
    Check(std::abs(played_pan - 80.0) < 1.0,
          "dse::Player plays the pan LFO 16 steps right on average: " + std::to_string(played_pan));
    const Conversion pan_conversion = ConvertEffect(panned, track);
    const auto low = static_cast<uint8_t>(std::floor(played_pan - 0.5));
    const auto high = static_cast<uint8_t>(std::ceil(played_pan + 0.5));
    const int sf2_pan = Sf2ZonePan(pan_conversion.sf2);
    Check(sf2_pan >= Sf2ZonePan(ConvertEffect(PsgWithLfo({}, low), track).sf2) &&
              sf2_pan <= Sf2ZonePan(ConvertEffect(PsgWithLfo({}, high), track).sf2),
          "the SoundFont zone takes the middle of the pan LFO");
    const double sfz_pan = RegionOpcode(pan_conversion.sfz, " pan=", key);
    Check(sfz_pan >= RegionOpcode(ConvertEffect(PsgWithLfo({}, low), track).sfz, " pan=", key) &&
              sfz_pan <= RegionOpcode(ConvertEffect(PsgWithLfo({}, high), track).sfz, " pan=", key),
          "the SFZ region takes the middle of the pan LFO");

    // A pitch LFO after a delay of 200 ms: 20 ticks.
    const TestFiles delayed =
        PsgWithLfo({.type = 1, .output = 1, .waveform = 2, .amplitude = 64, .phase = 50, .delay = 200}, 0x40);
    const double before = 1200.0 * std::log2(CyclesPerSample(RenderedSamples(delayed, effects, 4, 18)) /
                                             CyclesPerSample(RenderedSamples(plain, effects, 4, 18)));
    const double after =
        1200.0 * std::log2(CyclesPerSample(RenderedSamples(delayed, effects, kFrom, kTo)) / plain_rate);
    const Conversion delayed_conversion = ConvertEffect(delayed, track);
    const double sfz_region = SfzRegionCents(delayed_conversion.sfz, key) - SfzRegionCents(plain_conversion.sfz, key);
    const double sfz_offset = RegionOpcode(delayed_conversion.sfz, " lfo1_pitch=", key) *
                              RegionOpcode(delayed_conversion.sfz, " lfo1_offset=", key);
    Check(std::abs(before) < 2.0 && std::abs(after - 50.0) < 2.0,
          "dse::Player plays the delayed LFO at the note's pitch, then 50 cents sharp on average: " +
              std::to_string(before) + " and " + std::to_string(after));
    Check(std::abs(sfz_region - before) < 2.0 && std::abs(sfz_region + sfz_offset - after) < 2.0,
          "the SFZ file plays the middle of the delayed LFO in lfo1_offset");
    Check(std::abs(Sf2ZoneCents(delayed_conversion.sf2) - Sf2ZoneCents(plain_conversion.sf2) - after) < 2.0 &&
              delayed_conversion.performance.approximations.contains(
                  "middle of a pitch or pan LFO before its delay or fade ends (from the note start)"),
          "the SoundFont plays the middle of the delayed LFO from the note start, and the approximations list it");
}

// The longest run of the driver's ticks of `levels` (TickLevels) from tick `first` in which dse::Player's render sounds
// and its amplitude against `full`, a power of TickLevels, differs from the fit's by more than kEnvelopeDepartureDb.
// `fit` gives the fit's amplitude in each tick from `first`. Returns the run's first tick from `first` and its length.
template <typename Fit>
std::pair<std::size_t, std::size_t> LongestDepartingRun(const std::vector<double>& levels, std::size_t first,
                                                        double full, const Fit& fit)
{
    std::pair<std::size_t, std::size_t> longest;
    std::size_t run = 0;
    for (std::size_t k = 0; first + k < levels.size(); k++)
    {
        const double db = levels[first + k];
        const double fitted = fit(k);
        const bool departs =
            db > -200.0 && fitted > 0.0 &&
            std::abs(20.0 * std::log10(fitted) - (db - 10.0 * std::log10(full))) > kEnvelopeDepartureDb;
        run = departs ? run + 1 : 0;
        if (run > longest.second)
        {
            longest = {k + 1 - run, run};
        }
    }

    return longest;
}

// The ticks of kEnvelopeDepartureMs at the tick of 10 ms: the fewest whose time reaches it.
const auto kDepartureTicks = static_cast<std::size_t>(std::ceil(kEnvelopeDepartureMs / kTickMs));

// The stages of a volume envelope that the SoundFont and SFZ envelopes can't follow. A stage counts where the fit
// departs from the driver's levels by more than 3 dB for 200 ms in a row while the voice sounds. dse::Player's render
// anchors each case, against the SoundFont's envelope that the conversion writes.
//
// Program 0's split takes an attack from level 0. The driver's level rises linearly, and the voice's amplitude is its
// square. The SoundFont's ramp rises linearly in amplitude. An attack of 0x3C takes 43 ticks: from the first tick that
// sounds, the render plays more than 3 dB under the ramp for 25 ticks, and the conversion lists the attack. An attack
// of 0x35 takes 26 ticks and departs for 15, and the conversion lists nothing. Program 0's envelope as the bank holds
// it rises in a tick, decays in 3 and releases in 8, and the conversion lists none of it.
//
// A fade of the sustain over 313 ticks: the level falls from full to 0. The SoundFont's decay falls linearly in dB. The
// render departs from it for more than 200 ms, starting past the end of a note of 24 ticks. Only the note of 360 ticks
// lists the decay. A release of 313 ticks that starts while the fade departs, once the decay is listed, departs from
// the SoundFont's release from its first tick. The release is listed too.
void TestEnvelopeDepartures()
{
    const auto track_of = [](uint32_t length)
    {
        return files::Join({{1, 0, 0, 0},
                            {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                            files::Note(0x7F, 0, 0, length, 2),
                            {0x92, 0xB4, 0x92, 0xB4, 0x92, 0x30, 0x98}});
    };
    const Bytes track = track_of(360);
    const ntdlib::dse::SoundEffects effects = EffectOf(track);
    const std::string attack = "volume envelope's attack (a rise linear in amplitude in SoundFont and SFZ)";
    const std::string decay = "volume envelope's decay (a fall linear in dB in SoundFont and SFZ)";
    const std::string release = "volume envelope's release (a fall linear in dB in SoundFont and SFZ)";
    const auto lists_nothing = [&](const Performance& p)
    {
        return !p.approximations.contains(attack) && !p.approximations.contains(decay) &&
               !p.approximations.contains(release);
    };

    // The bank's envelope sounds from the first tick: the render starts there.
    const TestFiles bank;
    const std::vector<double> bank_levels = TickLevels(bank, effects, 40);
    const auto lead = static_cast<std::size_t>(
        std::ranges::find_if(bank_levels, [](double db) { return db > -200.0; }) - bank_levels.begin());
    Check(lead < 4 && lists_nothing(ConvertEffect(bank, track).performance), "the bank's envelope lists no stage");

    TestFiles test;
    auto& split = test.bank.instruments->programs.at(0)->splits.at(0);
    split[0x28] = 0;
    split[0x2A] = 0;
    split[0x2B] = 0x7F;
    split[0x2E] = 0;
    ntdlib::dse::EnvelopeValues values = {.multiplier = 1,
                                          .attack_begin = 0,
                                          .attack_time = 0,
                                          .decay_time = 0,
                                          .sustain_level = 0x7F,
                                          .hold_time = 0,
                                          .sustain_time = 0x7F,
                                          .release_time = 0};
    Check(ntdlib::dse::EnvelopeTicks(1, 0x3C, kTenMs) == 43 && ntdlib::dse::EnvelopeTicks(1, 0x35, kTenMs) == 26,
          "attacks of 0x3C and 0x35 take 43 and 26 ticks");

    // The render's longest run that departs from the ramp, against its power after the attack, ticks 60 to 79.
    const auto attack_run = [&](uint8_t time)
    {
        split[0x29] = time;
        values.attack_time = time;
        const std::vector<double> levels = TickLevels(test, effects, 100);
        double full = 0.0;
        for (std::size_t k = lead + 60; k < lead + 80; k++)
        {
            full += std::pow(10.0, levels[k] / 10.0) / 20.0;
        }
        const double ramp_ms = std::pow(2.0, ConvertEnvelope(values, kTenMs).attack / 1200.0) * 1000.0;
        const auto ramp = [ramp_ms](std::size_t k)
        {
            return std::min(1.0, (static_cast<double>(k) + 0.5) * kTickMs / ramp_ms);
        };
        return LongestDepartingRun(levels, lead, full, ramp).second;
    };
    const std::size_t slow_run = attack_run(0x3C);
    const Performance slow = ConvertEffect(test, track).performance;
    const std::size_t quick_run = attack_run(0x35);
    const Performance quick = ConvertEffect(test, track).performance;
    Check(slow_run >= kDepartureTicks + 3 && quick_run + 3 <= kDepartureTicks,
          "dse::Player: the attacks of 0x3C and 0x35 depart from the ramp by more than 3 dB for " +
              std::to_string(slow_run) + " and " + std::to_string(quick_run) + " ticks");
    Check(slow.approximations.contains(attack) && slow.approximations.at(attack) == 1 &&
              !slow.approximations.contains(decay) && !slow.approximations.contains(release),
          "the attack of 250 ms off the ramp is listed alone");
    Check(lists_nothing(quick), "the attack of 150 ms off the ramp isn't listed");

    // The fade: no attack, and the level falls from full to 0 over the sustain's time of 0x60.
    split[0x29] = 0;
    split[0x2D] = 0x60;
    values.attack_time = 0;
    values.sustain_time = 0x60;
    const Sf2Envelope sf2 = ConvertEnvelope(values, kTenMs);
    const double fall_start_ms = (std::pow(2.0, sf2.attack / 1200.0) + std::pow(2.0, sf2.hold / 1200.0)) * 1000.0;
    const double decay_ms = std::pow(2.0, sf2.decay / 1200.0) * 1000.0;
    const auto decay_fit = [&](std::size_t k)
    {
        const double ms = (static_cast<double>(k) + 0.5) * kTickMs - fall_start_ms;
        const double db = ms > 0.0 ? std::max(-seqlib::sf2::kEnvelopeFallDb * ms / decay_ms, -sf2.sustain / 10.0) : 0.0;
        return std::pow(10.0, db / 20.0);
    };
    const std::vector<double> fade_levels = TickLevels(test, effects, 400);
    const double fade_full = std::pow(10.0, fade_levels[lead] / 10.0);
    const auto [fade_tick, fade_ticks] = LongestDepartingRun(fade_levels, lead, fade_full, decay_fit);
    const Performance long_note = ConvertEffect(test, track).performance;
    const Performance short_note = ConvertEffect(test, track_of(24)).performance;
    const int short_ticks = DriverTickOf(short_note, 24, 0.0);
    Check(fade_ticks >= kDepartureTicks && std::cmp_greater(fade_tick, short_ticks),
          "dse::Player: the fade departs from the SoundFont's decay by more than 3 dB for " +
              std::to_string(fade_ticks) + " ticks from tick " + std::to_string(fade_tick) +
              ", after the short note's " + std::to_string(short_ticks));
    Check(long_note.approximations.contains(decay) && long_note.approximations.at(decay) == 1 &&
              !long_note.approximations.contains(attack) && lists_nothing(short_note),
          "only the long note lists the fade, as the decay");

    // A release of 0x60 that starts in the fade's departure, once the decay is listed. The render departs from the
    // SoundFont's release from the release's first tick for more than 200 ms.
    split[0x2E] = 0x60;
    values.release_time = 0x60;
    const double release_ms = std::pow(2.0, ConvertEnvelope(values, kTenMs).release / 1200.0) * 1000.0;
    const auto length = static_cast<uint32_t>(
        std::ceil(static_cast<double>(fade_tick + kDepartureTicks + 5) * 24.0 / static_cast<double>(short_ticks)));
    const Performance released_note = ConvertEffect(test, track_of(length)).performance;
    const auto release_tick = static_cast<std::size_t>(DriverTickOf(released_note, length, 0.0));
    const std::vector<double> released_levels = TickLevels(test, EffectOf(track_of(length)), 700);
    const auto release_fit = [&](std::size_t k)
    {
        const double ms = (static_cast<double>(k) + 0.5) * kTickMs;
        return decay_fit(release_tick) * std::pow(10.0, -seqlib::sf2::kEnvelopeFallDb * ms / release_ms / 20.0);
    };
    const auto [release_run_tick, release_run] =
        LongestDepartingRun(released_levels, lead + release_tick, fade_full, release_fit);
    Check(release_tick >= fade_tick + kDepartureTicks && release_tick < fade_tick + fade_ticks &&
              release_run_tick == 0 && release_run >= kDepartureTicks,
          "dse::Player: the release at tick " + std::to_string(release_tick) + " departs from the SoundFont's for " +
              std::to_string(release_run) + " ticks from tick " + std::to_string(release_run_tick) +
              " of the release, within the fade's departure from tick " + std::to_string(fade_tick));
    Check(released_note.approximations.contains(decay) && released_note.approximations.at(decay) == 1 &&
              released_note.approximations.contains(release) && released_note.approximations.at(release) == 1,
          "the decay and the release that goes on from it are each listed once");
}

// The releases of program 0's split, from full level, of a note of 24 ticks. The SoundFont's release falls linearly in
// dB, and the driver's release falls linearly in level. dse::Player's render anchors each case against the note's level
// before its release.
//
// A release of 0x60 takes 313 ticks, and the render departs from the SoundFont's by more than 3 dB for more than 200 ms
// while it still sounds. The conversion lists the release once. A release of 0x40 takes 56 ticks and departs for under
// 150 ms. The conversion doesn't list it.
//
// The render of the release of 0x60 falls silent about 30 ticks before the release ends, while the SoundFont's still
// sounds. Alone, the part stops there, and the tail isn't listed. Under a quiet note of another key that the part
// holds, the SoundFont's release plays within 6 dB of the other note for more than 200 ms before the release ends, and
// the approximations list it once as ringing on. Under a loud note, it falls more than 6 dB under the other note at
// once, and the tail isn't listed.
void TestEnvelopeReleases()
{
    const auto track_of = [](uint8_t other)
    {
        return files::Join({{1, 0, 0, 0},
                            {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                            files::Note(0x7F, 0, 0, 24, 1),
                            other != 0 ? files::Note(other, 7, 0, 300, 2) : Bytes{},
                            {0x92, 0xB4, 0x92, 0xB4, 0x92, 0x30, 0x98}});
    };
    const Bytes alone = track_of(0);
    const ntdlib::dse::SoundEffects effects = EffectOf(alone);
    const std::string release = "volume envelope's release (a fall linear in dB in SoundFont and SFZ)";
    const std::string tail =
        "note silent at the end of its envelope on a part that sounds (rings on in SoundFont and SFZ)";

    TestFiles test;
    auto& split = test.bank.instruments->programs.at(0)->splits.at(0);
    split[0x28] = 0;
    split[0x29] = 0;
    split[0x2A] = 0;
    split[0x2B] = 0x7F;
    split[0x2D] = 0x7F;
    ntdlib::dse::EnvelopeValues values = {.multiplier = 1,
                                          .attack_begin = 0,
                                          .attack_time = 0,
                                          .decay_time = 0,
                                          .sustain_level = 0x7F,
                                          .hold_time = 0,
                                          .sustain_time = 0x7F,
                                          .release_time = 0x60};
    Check(ntdlib::dse::EnvelopeTicks(1, 0x60, kTenMs) == 313 && ntdlib::dse::EnvelopeTicks(1, 0x40, kTenMs) == 56,
          "releases of 0x60 and 0x40 take 313 and 56 ticks");

    // The render's ticks from the release's start, the driver's tick of the note's end, and its mean power before.
    struct Released
    {
        std::vector<double> levels;
        std::size_t start = 0;
        double full = 0.0;
        double release_ms = 0.0;
    };
    const auto released = [&](uint8_t time)
    {
        split[0x2E] = time;
        values.release_time = time;
        Released r;
        r.levels = TickLevels(test, effects, 500);
        const auto lead = static_cast<std::size_t>(
            std::ranges::find_if(r.levels, [](double db) { return db > -200.0; }) - r.levels.begin());
        for (std::size_t k = lead; k < lead + 20; k++)
        {
            r.full += std::pow(10.0, r.levels[k] / 10.0) / 20.0;
        }
        r.start = lead + static_cast<std::size_t>(DriverTickOf(ConvertEffect(test, alone).performance, 24, 0.0));
        r.release_ms = std::pow(2.0, ConvertEnvelope(values, kTenMs).release / 1200.0) * 1000.0;
        return r;
    };
    const auto release_fit = [](const Released& r)
    {
        return [&r](std::size_t k)
        {
            const double ms = (static_cast<double>(k) + 0.5) * kTickMs;
            return std::pow(10.0, -seqlib::sf2::kEnvelopeFallDb * ms / r.release_ms / 20.0);
        };
    };

    const Released quick = released(0x40);
    const std::size_t quick_run = LongestDepartingRun(quick.levels, quick.start, quick.full, release_fit(quick)).second;
    const Performance quick_alone = ConvertEffect(test, alone).performance;
    const Released slow = released(0x60);
    const std::size_t slow_run = LongestDepartingRun(slow.levels, slow.start, slow.full, release_fit(slow)).second;
    const Performance slow_alone = ConvertEffect(test, alone).performance;
    Check(slow_run >= kDepartureTicks && quick_run + 5 <= kDepartureTicks,
          "dse::Player: the releases of 0x60 and 0x40 depart from the SoundFont's by more than 3 dB for " +
              std::to_string(slow_run) + " and " + std::to_string(quick_run) + " ticks");
    Check(!quick_alone.approximations.contains(release) && !quick_alone.approximations.contains(tail),
          "the release of 0x40 isn't listed");
    Check(slow_alone.approximations.contains(release) && slow_alone.approximations.at(release) == 1 &&
              !slow_alone.approximations.contains(tail) && !EventsOf(slow_alone, 0, EventKind::kSoundOff).empty(),
          "alone, the release of 0x60 is listed once, and its part stops");

    // Under another note: the ticks from the first that the release of 0x60 leaves silent to the release's end in which
    // the SoundFont's release plays within 6 dB of the other note. The render under the other note gives that note's
    // level there.
    const auto silent =
        static_cast<std::size_t>(std::find_if(slow.levels.begin() + static_cast<std::ptrdiff_t>(slow.start),
                                              slow.levels.end(), [](double db) { return db <= -200.0; }) -
                                 slow.levels.begin());
    const std::size_t end = slow.start + 313;
    const auto within = [&](uint8_t other)
    {
        const ntdlib::dse::SoundEffects under_effects = EffectOf(track_of(other));
        const std::vector<double> under = TickLevels(test, under_effects, 500);
        std::size_t ticks = 0;
        for (std::size_t k = silent; k < end; k++)
        {
            const double fitted_db =
                10.0 * std::log10(slow.full) + 20.0 * std::log10(release_fit(slow)(k - slow.start));
            if (fitted_db + 6.0 < under[k])
            {
                break;
            }
            ticks++;
        }
        return ticks;
    };
    const std::size_t quiet_ticks = within(0x18);
    const std::size_t loud_ticks = within(0x60);
    const Performance quiet_under = ConvertEffect(test, track_of(0x18)).performance;
    const Performance loud_under = ConvertEffect(test, track_of(0x60)).performance;
    Check(silent < end && quiet_ticks >= kDepartureTicks + 3 && loud_ticks == 0,
          "dse::Player: the release of 0x60 falls silent at tick " + std::to_string(silent) + " of " +
              std::to_string(end) + ", and the SoundFont's plays within 6 dB of the quiet note for " +
              std::to_string(quiet_ticks) + " ticks and of the loud note for " + std::to_string(loud_ticks));
    Check(quiet_under.approximations.contains(tail) && quiet_under.approximations.at(tail) == 1,
          "under a quiet note, the release of 0x60 is listed once as ringing on");
    Check(loud_under.approximations.contains(release) && !loud_under.approximations.contains(tail),
          "under a loud note, the release of 0x60 isn't listed as ringing on");
}

} // namespace

int main()
{
    TestPresetZones();
    TestWaves();
    TestEnvelopes();
    TestSlowTickEnvelopes();
    TestLfoTicks();
    TestPerform();
    TestSlowTick();
    TestHeldVoices();
    TestHeldSound();
    TestConvert();
    TestCuts();
    TestPhaseOfDoubledVoices();
    TestDoubledNote();
    TestOneTickNotes();
    TestTakenVoice();
    TestTakerThatNeverStarts();
    TestTwoTakersInOneTick();
    TestKeyGroupNotesOfOneTick();
    TestKeyGroupOverflow();
    TestNoteAtTrackEnd();
    TestSilentVoices();
    TestCutUnderASilentNote();
    TestReleaseSoundsAgain();
    TestEndBesideARelease();
    TestStopByAnotherTrack();
    TestNotesOfTwoLevels();
    TestLoopOverAMute();
    TestPassEndsAtLoopEnd();
    TestExcusedPass();
    TestExcusedStrikeOfASettledPass();
    TestExcusedStrikeWhereNoPassSettles();
    TestDoubledNoteAtTheLoop();
    TestStrikeWithoutAVoice();
    TestTakenStrike(TakenStrike::kOnce);
    TestTakenStrike(TakenStrike::kTwice);
    TestTakenStrike(TakenStrike::kDrifting);
    TestTakenStrike(TakenStrike::kRefused);
    TestVolumeLfoSwing();
    TestVolumeLfoByVelocity();
    TestWideVolumeLfo();
    TestLfoCentres();
    TestEnvelopeDepartures();
    TestEnvelopeReleases();

    return xsflib::testing::Summary("DSE conversion");
}
