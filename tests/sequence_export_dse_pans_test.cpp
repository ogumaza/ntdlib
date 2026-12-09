// SPDX-License-Identifier: MIT

// Tests of the pans of the DSE conversion (ntdlib/sequence_export/dse): a change of pan in the oldest build, the files
// for a mixer that pans linearly (PerformOptions::linear_pans), and the sum of a split's pan and a channel's pan in the
// presets' keys and the zones.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/sf2/reader.h"
#include "seqlib/sf2/soundfont.h"
#include "seqlib/sf2/writer.h"
#include "xsflib/testing/check.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/dse/tables.h"
#include "ntdlib/sequence_export/conversion.h"
#include "ntdlib/sequence_export/dse/convert.h"
#include "ntdlib/sequence_export/dse/instruments.h"
#include "ntdlib/sequence_export/dse/performance.h"
#include "ntdlib/sequence_export/dse/sequence_input.h"
#include "ntdlib/sequence_export/linear_pan.h"
#include "ntdlib/testing/dse_song_files.h"
#include "sequence_export_dse_cases.h"
#include "summed_pan_checks.h"

namespace
{

using namespace sequence_export_dse_cases;

// The oldest build's writer never pans a sounding voice again (0x020C4DDC in Luminous Arc's ARM9 binary). Track 1 plays
// a note for 48 ticks at pan 0x40, then after 12 ticks sets pan 0x10 and plays a note for 12 ticks. In the oldest
// build, the second note takes a second part at the new pan, and the first part keeps its pan. The later build pans
// both notes on one part.
void TestOldestPan()
{
    const TestFiles test;
    const ntdlib::dse::Song song = ntdlib::dse::Song::Parse(
        files::SongFile({files::Join({{0, 0, 0, 0, 0xA4, 0x78, 0x98}}),
                         files::Join({{1, 1, 0, 0},
                                      {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                                      files::Note(0x7F, 0, 0, 48, 1),
                                      {0x92, 0x0C, 0xE8, 0x10},
                                      files::Note(0x7F, 4, 0, 12, 1),
                                      {0x92, 0x30, 0x98}})}));
    SequenceFiles files = test.Song();
    files.song = &song;
    const Performance oldest = Perform(files, {.build = ntdlib::dse::Build::kOldest});
    const Performance later = Perform(files);

    const auto values = [](const Performance& p, EventKind kind, uint8_t part)
    {
        std::set<uint8_t> found;
        for (const TrackEvent& e : EventsOf(p, 1, kind))
        {
            if (e.part == part)
            {
                found.insert(e.value);
            }
        }
        return found;
    };

    const auto note_parts = [](const Performance& p)
    {
        std::set<uint8_t> parts;
        for (const TrackEvent& e : EventsOf(p, 1, EventKind::kNoteOn))
        {
            parts.insert(e.part);
        }
        return parts;
    };

    const std::set<uint8_t> first = values(oldest, EventKind::kPan, 0);
    const std::set<uint8_t> second = values(oldest, EventKind::kPan, 1);
    Check(note_parts(oldest) == std::set<uint8_t>{0, 1} && first.size() == 1 && second.size() == 1 && first != second,
          "the oldest build: the second note on a second part, and the first part keeps its pan");
    Check(note_parts(later) == std::set<uint8_t>{0} && values(later, EventKind::kPan, 0).size() == 2,
          "the later build pans both notes on one part");
}

// A sound effect for a mixer that pans linearly (PerformOptions::linear_pans). The track sets the channel pan to `pan`.
// It plays key 48 of program 0, whose split is at the centre, then key 48 of program 1, whose splits have pans of 0x20
// and 0x60. The DSE driver gives a voice the sum of the split pan and the channel pan, less 0x40 (dse::Driver, from the
// game's code). The sound unit of the DS plays a pan of p at (128 - p) / 128 on the left and p / 128 on the right.
// NITRO-Composer sums the pans of a track and a region in the same way. A file for such a mixer therefore keeps both
// pans as they are, and no level of a pan. CC10 contains the channel pan. The pan generator of a zone contains the
// position that CC10 gives the split pan by RP-036 (500 (p - 64) / 63). CC11 and the attenuations of the zones contain
// no gain of a pan and no cut.
Conversion ConvertPannedEffect(const TestFiles& test, uint8_t pan, bool linear_pans)
{
    const Bytes track = files::Join({{1, 0, 0, 0},
                                     {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, pan},
                                     files::Note(0x7F, 0, 0, 0x18, 1),
                                     {0x92, 0x18, 0xAC, 0x01},
                                     files::Note(0x7F, 0, 0, 0x18, 1),
                                     {0x92, 0x18, 0x98}});

    return ConvertEffect(test, track, {.linear_pans = linear_pans});
}

void TestLinearPans()
{
    const TestFiles test;
    const Conversion side = ConvertPannedEffect(test, 0x20, true);
    const Conversion centre = ConvertPannedEffect(test, 0x40, true);
    const Conversion sin_cos_side = ConvertPannedEffect(test, 0x20, false);
    const Conversion sin_cos_centre = ConvertPannedEffect(test, 0x40, false);

    // The MIDI file: CC10 contains the channel pan, and CC11 doesn't follow it. With the sin/cos law, CC11 at the
    // centre takes the level of the centre against the level of a side.
    const auto values = [](const Conversion& c, EventKind kind)
    {
        std::set<uint8_t> found;
        for (const TrackEvent& e : EventsOf(c.performance, 0, kind))
        {
            found.insert(e.value);
        }
        return found;
    };
    Check(values(side, EventKind::kPan) == std::set<uint8_t>{0x20} &&
              values(centre, EventKind::kPan) == std::set<uint8_t>{0x40},
          "linear pans: CC10 holds the channel's pan");
    Check(values(sin_cos_side, EventKind::kPan) == std::set<uint8_t>{ntdlib::sequence_export::PanController(0x20)},
          "by default, CC10 holds the pan's position for the sin/cos law");
    Check(!values(side, EventKind::kExpression).empty() &&
              values(side, EventKind::kExpression) == values(centre, EventKind::kExpression),
          "linear pans: CC11 takes no level of the channel's pan");
    Check(values(sin_cos_centre, EventKind::kExpression) != values(centre, EventKind::kExpression),
          "by default, CC11 takes the level of the channel's pan");

    // The SoundFont: each zone at its split's pan and at the square of its volume, without a cut. With the sin/cos law,
    // a zone at the centre takes the cut.
    const auto attenuation = [&test](uint16_t program, std::size_t split, double cut)
    {
        const std::vector<PresetZone> zones = PresetZones(test.bank, {.bank = files::kBankId, .program = program});
        const double volume = zones.size() > split ? zones[split].volume / 127.0 : 1.0;
        return static_cast<int>(std::lround(2.5 * (cut - 200.0 * std::log10(volume * volume))));
    };
    const auto all_at = [](const std::vector<std::pair<int, int>>& zones, std::pair<int, int> expected)
    {
        return !zones.empty() && std::ranges::all_of(zones, [&](const auto& z) { return z == expected; });
    };
    Check(all_at(PansAndAttenuations(side.sf2, "w32512_0"), {0, attenuation(0, 0, 0.0)}),
          "linear pans: the centre's zone at its volume");
    Check(all_at(PansAndAttenuations(side.sf2, "w32512_1"), {-254, attenuation(1, 0, 0.0)}),
          "linear pans: pan 0x20 at -254, at its volume");
    Check(all_at(PansAndAttenuations(side.sf2, "w32512_2"), {254, attenuation(1, 1, 0.0)}),
          "linear pans: pan 0x60 at 254, at its volume");
    Check(all_at(PansAndAttenuations(sin_cos_centre.sf2, "w32512_0"),
                 {0, attenuation(0, 0, ntdlib::sequence_export::PanCut())}),
          "by default, the centre's zone takes the cut");

    Check(side.sfz.files.empty() && !sin_cos_side.sfz.files.empty(), "linear pans: no SFZ files");
    CheckFiles(sin_cos_side, "the effect with the sin/cos law");
}

// The driver's pan of a voice (0x02074194 and 0x80150B00): the split's pan and the channel's pan, less 0x40, plus the
// pan LFO's output over 64, held from 0 to 127. The shift of the LFO's output rounds towards minus infinity.
void TestVoicePan()
{
    using ntdlib::dse::VoicePan;

    Check(VoicePan(0x40, 0x40, 0) == 0x40 && VoicePan(0x20, 0x20, 0) == 0 && VoicePan(0x60, 0x20, 0) == 0x40 &&
              VoicePan(0x7F, 0x7F, 0) == 0x7F && VoicePan(0, 0, 0) == 0,
          "the sum of the split's and the channel's pans, held from 0 to 127");
    Check(VoicePan(0x40, 0x40, 10 * 64) == 0x4A && VoicePan(0x40, 0x40, -65) == 0x3E && VoicePan(0x60, 0x90, 0) == 0x7F,
          "the pan LFO's output over 64, and a channel's pan beyond 127");
}

// The summed pan, by the pan law of each build: the sound unit's linear pan on the DS, and SSD's table of mix levels in
// the revolution build. The driver plays a voice at S = clamp(w + c - 64, 0, 127) for a split's pan w and a channel's
// pan c (dse::VoicePan). CC10 places the part at (PanControllerOf(c) - 64) / 64, and CC11 gives it PanGainOf(c). The
// position of a zone plus the position of CC10 gives PanPositionOf(S), and the gain of the zone times the gain of CC11
// gives PanGainOf(S), for every pair of pans. On the DS, the gain never passes the gain of a side against the centre
// that PanCut leaves room for. In the revolution build, it passes full level by 0.70 dB at most. On a part at the
// centre, a zone keeps the position and the gain of its split's pan against the centre, bit for bit.
void TestSummedPans()
{
    for (const ntdlib::dse::Build build : {ntdlib::dse::Build::kLater, ntdlib::dse::Build::kRevolution})
    {
        const auto balance_of = [build](int w, int c)
        {
            return ZoneBalanceOf(
                PresetZone{.pan = static_cast<uint8_t>(w), .build = build, .channel_pan = static_cast<uint8_t>(c)});
        };
        const auto position_of = [build](int pan)
        {
            return PanPositionOf(build, pan);
        };
        const auto gain_of = [build](int pan)
        {
            return PanGainOf(build, pan);
        };
        const auto controller_of = [build](int c)
        {
            return PanControllerOf(build, c);
        };
        const auto also = [build](int w, int c, const ntdlib::sequence_export::ZoneBalance& balance)
        {
            return ZoneLevel(PresetZone{.volume = 127,
                                        .pan = static_cast<uint8_t>(w),
                                        .build = build,
                                        .channel_pan = static_cast<uint8_t>(c)}) == balance.gain;
        };

        const ntdlib::testing::SummedPans found =
            ntdlib::testing::CheckSummedPans(balance_of, position_of, gain_of, controller_of, also);

        const std::string name = build == ntdlib::dse::Build::kRevolution ? "the revolution build: " : "the DS: ";
        Check(found.zones,
              name + "zone and controllers together give the sum's position and gain for every pair of pans");
        Check(found.centred, name + "on a part at the centre, a zone keeps its split's position and gain");
        Check(found.also, name + "a zone's level at volume 127 is its gain");
        if (build == ntdlib::dse::Build::kRevolution)
        {
            Check(20.0 * std::log10(found.loudest) > 0.69 && 20.0 * std::log10(found.loudest) < 0.71,
                  name + "a zone's gain passes full level by 0.70 dB at most");
        }
        else
        {
            Check(found.loudest <= std::pow(10.0, ntdlib::sequence_export::PanCut() / 200.0) + 1e-12,
                  name + "no zone's gain passes the gain of a side against the centre");
        }
    }
}

// A sound effect whose track sets the channel's pan to `pan`, plays key 48 of program 0, whose split is at the
// centre, then key 48 of program 1, whose splits have pans of 0x20 and 0x60.
Bytes PannedEffectTrack(uint8_t pan)
{
    return files::Join({{1, 0, 0, 0},
                        {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, pan},
                        files::Note(0x7F, 0, 0, 0x18, 1),
                        {0x92, 0x18, 0xAC, 0x01},
                        files::Note(0x7F, 0, 0, 0x18, 1),
                        {0x92, 0x18, 0x98}});
}

// A sound effect that plays key 48 of `program` for 48 ticks at the channel's pan 0x60, and sets the pan to 0x10 12
// ticks into the note.
Bytes MovedPanTrack(uint8_t program)
{
    return files::Join({{1, 0, 0, 0},
                        {0xA9, 0x7F, 0xAA, 0x00, 0xAC, program, 0xE0, 0x7F, 0xE8, 0x60},
                        files::Note(0x7F, 0, 0, 0x30, 1),
                        {0x92, 0x0C, 0xE8, 0x10, 0x92, 0x24, 0x98}});
}

// The program and the pan of the part in each preset of `performance`.
using Pans = std::vector<std::pair<uint16_t, uint8_t>>;

Pans PresetPans(const Performance& performance)
{
    Pans found;
    for (const PresetKey& key : performance.presets)
    {
        found.emplace_back(key.program, key.channel_pan);
    }

    return found;
}

// The channel's pan in the presets' keys. A program with a split off the centre takes the pan of the note's part at
// the note's start. A program whose splits are all at the centre keeps 64, and so does every note of files for a mixer
// that pans linearly. A wider pan step rounds the key's pan, ties away from the centre. A change of the channel's pan
// while a split off the centre plays is an approximation: the note's zones keep the sum at its start. The oldest
// build's voices keep their pan.
void TestChannelPanKeys()
{
    const TestFiles test;
    const ntdlib::dse::SoundEffects panned = EffectOf(PannedEffectTrack(0x20));
    const ntdlib::dse::SoundEffects odd = EffectOf(PannedEffectTrack(0x21));
    const ntdlib::dse::SoundEffects moved = EffectOf(MovedPanTrack(1));
    const ntdlib::dse::SoundEffects centred_moved = EffectOf(MovedPanTrack(0));
    const auto effect = [&test](const ntdlib::dse::SoundEffects& effects)
    {
        SequenceFiles files = test.Song();
        files.song = nullptr;
        files.effects = &effects;
        return files;
    };

    const Performance p = Perform(effect(panned));
    const Performance linear = Perform(effect(panned), {.linear_pans = true});
    const Performance stepped = Perform(effect(odd), {.pan_step = 2});
    const Performance unstepped = Perform(effect(odd));
    const Performance moving = Perform(effect(moved));
    const Performance centred_moving = Perform(effect(centred_moved));
    const Performance oldest_moving = Perform(effect(moved), {.build = ntdlib::dse::Build::kOldest});

    Check(PresetPans(p) == Pans{{0, 64}, {1, 0x20}} && p.approximations.empty(),
          "program 1 takes the channel's pan, and program 0 keeps the centre");
    Check(PresetPans(linear) == Pans{{0, 64}, {1, 64}}, "linear pans: every key keeps the centre");
    Check(PresetPans(stepped) == Pans{{0, 64}, {1, 0x20}} &&
              stepped.approximations.contains("channel pan at a note's start in steps of 2 (the SoundFont's limits)"),
          "a pan step of 2: 0x21, 31 left of the centre, takes 0x20, away from the centre, an approximation");
    Check(PresetPans(unstepped) == Pans{{0, 64}, {1, 0x21}} && unstepped.approximations.empty(),
          "a pan step of 1: 0x21 stays");
    const std::string kMoved =
        "channel pan changed during a note of a split off the centre (its zones keep the note-on pan)";
    Check(moving.approximations.size() == 1 && moving.approximations.contains(kMoved) &&
              centred_moving.approximations.empty(),
          "a change of the channel's pan during a note: an approximation only for a split off the centre");
    Check(!oldest_moving.approximations.contains(kMoved), "the oldest build: the voice keeps its pan");
}

// The zones of program 1 on a channel at 0x20. The splits at 0x20 and 0x60 play at the sums 0 and 0x40. CC10 at
// PanController(0x20), 26, places the part at -38/64. Each zone contains PanPosition(S) less that position, and the
// gain PanGain(S) / PanGain(0x20) in its attenuation with the cut of a side. The SFZ regions contain the same pans.
void TestSummedPanZones()
{
    const TestFiles test;

    const Conversion c = ConvertEffect(test, PannedEffectTrack(0x20));

    CheckFiles(c, "summed pans");
    const double controller = (ntdlib::sequence_export::PanController(0x20) - 64) / 64.0;
    const auto expected = [&](std::size_t split, int sum)
    {
        const std::vector<PresetZone> zones = PresetZones(test.bank, {.bank = files::kBankId, .program = 1});
        const double volume = zones.at(split).volume / 127.0;
        const double gain = ntdlib::sequence_export::PanGain(sum) / ntdlib::sequence_export::PanGain(0x20);
        const double attenuation = ntdlib::sequence_export::PanCut() - 200.0 * std::log10(volume * volume * gain);
        return std::pair{
            static_cast<int>(std::lround(500.0 * (ntdlib::sequence_export::PanPosition(sum) - controller))),
            static_cast<int>(std::lround(2.5 * attenuation))};
    };
    const auto all_at = [](const std::vector<std::pair<int, int>>& zones, std::pair<int, int> at)
    {
        return !zones.empty() && std::ranges::all_of(zones, [&](const auto& z) { return z == at; });
    };
    Check(expected(0, 0).first == -203 && expected(1, 0x40).first == 297, "the zones' positions: -203 and 297");
    Check(all_at(PansAndAttenuations(c.sf2, "w32512_1"), expected(0, 0)) &&
              all_at(PansAndAttenuations(c.sf2, "w32512_2"), expected(1, 0x40)),
          "each zone contains the position of the sum less the position of CC10, and the gain of the sum against the "
          "gain of CC11");
    Check(c.warnings.empty() && c.performance.approximations.empty(), "no warnings and no approximations");

    std::string text;
    for (const auto& file : c.sfz.files)
    {
        text += file.text;
    }
    Check(text.find(" pan=-40.6") != std::string::npos && text.find(" pan=59.4") != std::string::npos,
          "the SFZ regions at the positions of the sums less the position of CC10");
}

// A split at 0 under a channel at 0x60 (MovedPanTrack's strike) plays at the sum 0x20. Its zone sits PanPosition(0x20)
// less the position of CC10, about -1.18, beyond full left: -500 in the pan generator, and the rest in a modulator
// without a source.
void TestZoneBeyondFullLeft()
{
    const Bytes prgi = files::Table(128, {{1, files::Program(1, 0x7F, {}, {{.wave = 1, .pan = 0x00}})}}, 0);
    const Bytes kgrp = {0, 0, 0xFF, 8, 0, 0xFF, 0, 0};
    const ntdlib::dse::WaveBank bank = ntdlib::dse::WaveBank::Parse(
        files::BankWithoutSamples(files::kBankId, 4, 1, files::Table(4, files::MainWaves(), 0xAA), prgi, kgrp));
    const ntdlib::dse::WaveBank main_bank = ntdlib::dse::WaveBank::Parse(files::MainBankFile());
    const ntdlib::dse::SoundEffects effects = EffectOf(MovedPanTrack(1));
    const SequenceFiles effect = {.effects = &effects, .banks = {&bank}, .main_bank = &main_bank};
    const double controller = (ntdlib::sequence_export::PanController(0x60) - 64) / 64.0;
    const auto position =
        static_cast<int>(std::lround(500.0 * (ntdlib::sequence_export::PanPosition(0x20) - controller)));

    const Conversion c = ConvertSequence(effect, "fx_000", {}, kProgram);

    CheckFiles(c, "a zone beyond full left");
    const seqlib::sf2::Records records = seqlib::sf2::Read(c.sf2);
    std::vector<std::pair<int, int>> pans;
    for (std::size_t z = 0; z + 1 < records.Count("ibag", 4); z++)
    {
        const std::map<uint16_t, uint16_t> generators = records.ZoneGens(z);
        const auto generator = generators.find(seqlib::sf2::kPan);
        if (!generators.contains(seqlib::sf2::kSampleId) || generator == generators.end())
        {
            continue;
        }

        int rest = 0;
        for (const seqlib::sf2::Modulator& m : records.ZoneModulators(z))
        {
            if (m.source == 0 && m.dest == seqlib::sf2::kPan)
            {
                rest += m.amount;
            }
        }
        pans.emplace_back(static_cast<int16_t>(generator->second), rest);
    }
    Check(position == -592 && pans == std::vector<std::pair<int, int>>{{-500, -92}},
          "the zone: -500 in the generator and -92 in a modulator without a source");
    Check(c.warnings.empty(), "no warnings");
}

// The events before the notes of a track that plays program 1: the song bank (0xA9, 0xAA), the program (0xAC), the
// volume (0xE0) and pan 0x40 (0xE8).
const Bytes kProgramOneSetup = {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x01, 0xE0, 0x7F, 0xE8, 0x40};

// A pan event after a note, in the tick of the note. The driver runs the ticks of the sequence, then sets the pan of
// each voice from the pan of its channel. The note sounds at the pan that its tick leaves, and the preset key of the
// note contains that pan. Where no other preset is first used in the tick, the files are those of the pan before the
// note. The conversion removes the preset of the first key of the note once no note plays it. A pan event in a later
// tick moves the pan under the note (the approximation of TestChannelPanKeys). The voices of the oldest build keep the
// pan of their event.
void TestPanAfterANoteInItsTick()
{
    const Bytes kNoteThenPan =
        files::Join({{1, 0, 0, 0}, kProgramOneSetup, files::Note(0x7F, 0, 0, 0x18, 1), {0xE8, 0x60, 0x92, 0x18, 0x98}});
    const Bytes kPanThenNote = files::Join(
        {{1, 0, 0, 0}, kProgramOneSetup, {0xE8, 0x60}, files::Note(0x7F, 0, 0, 0x18, 1), {0x92, 0x18, 0x98}});
    const Bytes kLaterPan = files::Join(
        {{1, 0, 0, 0}, kProgramOneSetup, files::Note(0x7F, 0, 0, 0x18, 1), {0x92, 0x01, 0xE8, 0x60, 0x92, 0x17, 0x98}});
    // Keys 48 and 50 in one tick, with pan 0x20 between them and 0x60 after them.
    const Bytes kTwoNotes = files::Join({{1, 0, 0, 0},
                                         kProgramOneSetup,
                                         files::Note(0x7F, 0, 0, 0x18, 1),
                                         {0xE8, 0x20},
                                         files::Note(0x7F, 2, 0),
                                         {0xE8, 0x60, 0x92, 0x18, 0x98}});
    const Bytes kPanThenTwoNotes = files::Join({{1, 0, 0, 0},
                                                kProgramOneSetup,
                                                {0xE8, 0x60},
                                                files::Note(0x7F, 0, 0, 0x18, 1),
                                                files::Note(0x7F, 2, 0),
                                                {0x92, 0x18, 0x98}});
    // A second track on channel 1 that plays key 48 of program 0, whose split is at the centre, in the same tick.
    const Bytes kCentredTrack = files::Join({{2, 1, 0, 0},
                                             {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                                             files::Note(0x7F, 0, 0, 0x18, 1),
                                             {0x92, 0x18, 0x98}});
    const TestFiles test;
    const auto convert = [&test](const std::vector<Bytes>& tracks, const PerformOptions& options = {})
    {
        const ntdlib::dse::SoundEffects effects =
            ntdlib::dse::SoundEffects::Parse(files::EffectsFile({files::Effect{.tracks = tracks}}, 5));
        SequenceFiles effect = test.Song();
        effect.song = nullptr;
        effect.effects = &effects;
        return ConvertSequence(effect, "fx_000", options, kProgram);
    };
    // The program and the pan of the part in the preset of each note-on, with its CC10.
    const auto stands = [](const Performance& performance)
    {
        std::vector<std::pair<std::pair<uint16_t, uint8_t>, int>> found;
        for (const auto& [key, cc10] : ntdlib::testing::NoteStands(performance))
        {
            found.push_back({{key.program, key.channel_pan}, cc10});
        }
        return found;
    };
    const uint8_t kLeft = ntdlib::dse::tables::kPanCurve[0x40];
    const uint8_t kRight = ntdlib::dse::tables::kPanCurve[0x60];
    const int kRightController = PanControllerOf(ntdlib::dse::Build::kLater, kRight);
    const std::string kMoved =
        "channel pan changed during a note of a split off the centre (its zones keep the note-on pan)";

    const Conversion note_then_pan = convert({kNoteThenPan});
    const Conversion pan_then_note = convert({kPanThenNote});
    const Conversion later_pan = convert({kLaterPan});
    const Conversion two_notes = convert({kTwoNotes});
    const Conversion pan_then_two_notes = convert({kPanThenTwoNotes});
    const Conversion second_track = convert({kNoteThenPan, kCentredTrack});
    const Conversion oldest = convert({kNoteThenPan}, {.build = ntdlib::dse::Build::kOldest});

    const Performance& p = note_then_pan.performance;
    CheckFiles(note_then_pan, "note, pan");
    Check(PresetPans(p) == Pans{{1, kRight}} && p.approximations.empty(),
          "note, pan: one preset, of the channel's pan 0x60, and no approximation");
    Check(stands(p) == std::vector<std::pair<std::pair<uint16_t, uint8_t>, int>>{{{1, kRight}, kRightController}},
          "note, pan: CC10 of 0x60 before the note-on");
    Check(PresetPans(pan_then_note.performance) == Pans{{1, kRight}} &&
              ntdlib::testing::SameFiles(note_then_pan, pan_then_note),
          "note, pan: the files of pan, note");
    Check(PresetPans(later_pan.performance) == Pans{{1, kLeft}} &&
              later_pan.performance.approximations == std::map<std::string, uint32_t>{{kMoved, 1}},
          "note, a wait of a tick, pan: the key of the first pan, and a moved pan");
    Check(PresetPans(two_notes.performance) == Pans{{1, kRight}} && two_notes.performance.approximations.empty() &&
              ntdlib::testing::SameFiles(two_notes, pan_then_two_notes),
          "two notes of a tick with pans between and after them: the files of the pan before both");
    Check(PresetPans(second_track.performance) == Pans{{0, 64}, {1, kRight}} &&
              stands(second_track.performance) ==
                  std::vector<std::pair<std::pair<uint16_t, uint8_t>, int>>{
                      {{1, kRight}, kRightController}, {{0, 64}, PanControllerOf(ntdlib::dse::Build::kLater, kLeft)}} &&
              second_track.performance.approximations.empty(),
          "a preset of a second track in the tick: the preset of the first key is removed, and the presets above it "
          "move down");
    Check(PresetPans(oldest.performance) == Pans{{1, kLeft}}, "the oldest build: the key of the event's pan");
}

// Strikes whose key changes at the end of their tick, against the same sequences with the pan before the note: the
// same presets, keys of the presets and files. Key 48 plays at pan 0x60, and key 50 takes pan 0x20 after it in its
// tick. Key 48 ends in that tick, but its preset event keeps the preset that key 50 leaves: the preset stays, with key
// 48 alone. In a looping song, each pass plays key 48 with pan 0x60 after it. The first pass starts from pan 0x40 of
// the setup, and each later pass from pan 0x40 at the end of the pass before.
void TestSettledStrikesAgainstPanFirst()
{
    const Bytes kLeftPresetPlayed = files::Join({{1, 0, 0, 0},
                                                 kProgramOneSetup,
                                                 {0xE8, 0x60},
                                                 files::Note(0x7F, 0, 0, 0x0C, 1),
                                                 {0x92, 0x0C},
                                                 files::Note(0x7F, 2, 0),
                                                 {0xE8, 0x20, 0x92, 0x0C, 0x98}});
    const Bytes kLeftPresetPanFirst = files::Join({{1, 0, 0, 0},
                                                   kProgramOneSetup,
                                                   {0xE8, 0x60},
                                                   files::Note(0x7F, 0, 0, 0x0C, 1),
                                                   {0x92, 0x0C, 0xE8, 0x20},
                                                   files::Note(0x7F, 2, 0),
                                                   {0x92, 0x0C, 0x98}});
    // A track that loops from its loop point (0x99) at its end, beside a conductor at tempo 0x78 that loops too.
    const Bytes kConductor = {0, 0, 0, 0, 0xA4, 0x78, 0x99, 0x92, 0x18, 0x98};
    const Bytes kLoop = files::Join({{1, 1, 0, 0},
                                     kProgramOneSetup,
                                     {0x99},
                                     files::Note(0x7F, 0, 0, 0x18, 1),
                                     {0xE8, 0x60, 0x92, 0x0C, 0xE8, 0x40, 0x92, 0x0C, 0x98}});
    const Bytes kLoopPanFirst = files::Join({{1, 1, 0, 0},
                                             kProgramOneSetup,
                                             {0x99, 0xE8, 0x60},
                                             files::Note(0x7F, 0, 0, 0x18, 1),
                                             {0x92, 0x0C, 0xE8, 0x40, 0x92, 0x0C, 0x98}});
    const TestFiles test;
    const auto convert_song = [&test, &kConductor](const Bytes& track)
    {
        return ConvertSong(test, ntdlib::dse::Song::Parse(files::SongFile({kConductor, track})));
    };

    const Conversion left_preset = ConvertEffect(test, kLeftPresetPlayed);
    const Conversion left_preset_pan_first = ConvertEffect(test, kLeftPresetPanFirst);
    const Conversion loop = convert_song(kLoop);
    const Conversion loop_pan_first = convert_song(kLoopPanFirst);

    Check(PresetPans(left_preset.performance) ==
                  Pans{{1, ntdlib::dse::tables::kPanCurve[0x60]}, {1, ntdlib::dse::tables::kPanCurve[0x20]}} &&
              left_preset.performance.preset_keys == std::vector<std::set<uint8_t>>{{48}, {50}},
          "a left preset that another note plays: the preset stays, with the key of that note alone");
    ntdlib::testing::CheckAgainstPanFirst(left_preset, left_preset_pan_first, loop, loop_pan_first);
}

// The step of the pans in the presets' keys at which a SoundFont fits (SettlePanStep). An attempt here builds a
// SoundFont of 65,536 zones, one past the format's limit, at the steps below 8, and an empty one from 8 on. The step
// then doubles from 1 to 8, with a warning. A performance in which no key takes a pan off the centre keeps its step,
// and so does one at the widest step.
void TestSettlePanStep()
{
    seqlib::sf2::SoundFont sf;
    std::vector<int> steps;
    std::vector<std::string> warnings;
    bool pans = true;
    const auto attempt = [&](int step)
    {
        steps.push_back(step);
        warnings.clear();
        sf = {};
        if (step < 8)
        {
            sf.instruments.push_back({.zones = std::vector<seqlib::sf2::Zone>(seqlib::sf2::kMaxZoneRecords + 1)});
        }
        return pans;
    };

    const int settled = ntdlib::sequence_export::SettlePanStep(1, sf, attempt, warnings);
    const std::vector<int> doubled = steps;
    const std::vector<std::string> doubled_warnings = warnings;
    steps.clear();
    pans = false;
    const int kept = ntdlib::sequence_export::SettlePanStep(1, sf, attempt, warnings);
    const std::vector<int> unpanned = steps;
    steps.clear();
    pans = true;
    const int widest =
        ntdlib::sequence_export::SettlePanStep(ntdlib::sequence_export::kWidestPanStep, sf, attempt, warnings);

    Check(settled == 8 && doubled == std::vector<int>{1, 2, 4, 8} &&
              doubled_warnings == std::vector<std::string>{"a preset for each pan doesn't fit in a SoundFont. The "
                                                           "presets use the pans rounded to steps of 8"},
          "the step doubles until the SoundFont fits, with a warning");
    Check(kept == 1 && unpanned == std::vector<int>{1}, "no key off the centre: one attempt");
    Check(widest == ntdlib::sequence_export::kWidestPanStep && steps.size() == 1 && warnings.empty(),
          "the widest step: one attempt, and no warning");
}

} // namespace

int main()
{
    TestOldestPan();
    TestLinearPans();
    TestVoicePan();
    TestSummedPans();
    TestChannelPanKeys();
    TestSummedPanZones();
    TestZoneBeyondFullLeft();
    TestPanAfterANoteInItsTick();
    TestSettledStrikesAgainstPanFirst();
    TestSettlePanStep();

    return xsflib::testing::Summary("DSE conversion: pans");
}
