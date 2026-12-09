// SPDX-License-Identifier: MIT

// The conversion of a song or a sound effect of DSE, Procyon Studio's sound driver for the DS, to MIDI, a SoundFont and
// SFZ files. The performer (performance.h) plays the sequence on the driver's model. Each preset of the performance is
// a program of a bank, with the channel's envelope and LFOs. It becomes a SoundFont instrument and preset, and a
// <master> of the SFZ files, with a zone for each of the program's splits (instruments.h).
//
// The driver works out a voice's timer from its pitch through a table of frequencies, and drops the fraction of the
// division (dse::VoiceTimer). A PCM voice's pitches therefore depart from equal semitones: up to 9 cents below pitch
// 84, up to 47 cents from 84 to 108 and up to 72 cents from 109 to 116. The table of key places sends pitches 117 to
// 127 to the first octave. Each split's keys split into runs that each take the tuning at which the timer plays them
// (TunedZones).
//
// A pitch LFO is SoundFont's vibrato LFO, and a volume LFO its modulation LFO. Both are triangles in SoundFont. A pan
// LFO, an LFO's fade and the other waveforms are only in the SFZ files. A pitch or pan LFO of a waveform that swings to
// one side has a middle off the zone's tuning or pan. The zones and regions add that middle to their tuning and pan
// (CentredZone). An SFZ region sets the middle of an LFO with a delay or a fade in the LFO's offset instead. The
// driver adds a volume LFO to the note's level before it squares the level. The LFO's shift and swing in dB therefore
// depend on the note's velocity. A zone sets them at 127, and velocity modulators onto its attenuation and its
// modulation LFO's depth give the rest (VolumeLfoVelocityOf). An SFZ region takes an amp_velcurve and a curve of the
// LFO's depth by velocity. For a target that plays no volume LFO, a split's velocities split into ranges that each
// play the LFO's mean power (MeanPowerRanges).

#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

#include "seqlib/midi/performance_writer.h"
#include "seqlib/sfz/track_file.h"

#include "ntdlib/dse/formats.h"
#include "ntdlib/sequence_export/conversion.h"
#include "ntdlib/sequence_export/convert.h"
#include "ntdlib/sequence_export/dse/instruments.h"
#include "ntdlib/sequence_export/dse/performance.h"
#include "ntdlib/sequence_export/linear_pan.h"

namespace ntdlib::sequence_export::dse
{

// The files of a converted sequence, its performance, and its statistics for the conversion's report.
struct Conversion : ntdlib::sequence_export::ConversionOf<Performance>
{
};

// Plays the song or the sound effect of `files` and builds its files. `name` is the sequence's name, and `program` the
// name that their comments give the program, such as "xyz2midi". With PerformOptions::linear_pans, the files are for a
// mixer that pans linearly by itself, and the conversion builds no SFZ files. Throws std::invalid_argument for files
// with neither, and dse::Hang when a track hangs the driver.
Conversion ConvertSequence(const SequenceFiles& files, const std::string& name, const PerformOptions& options,
                           const std::string& program);

// The same, with the names that the SFZ files give the waves of the banks of `sfz_bank_names` (SfzBankNames).
Conversion ConvertSequence(const SequenceFiles& files, const std::string& name, const PerformOptions& options,
                           const std::string& program, const std::map<uint16_t, std::string>& sfz_bank_names);

// The presets' names for both writers: the bank and the program, numbered when a program has several presets
// ("b1 p5 #2").
std::vector<std::string> PresetNames(const std::vector<PresetKey>& keys);

// `zone`'s part of the pan that the driver plays: the sum of its split's pan and its channel's pan (dse::VoicePan),
// against the part's pan that CC10 and CC11 contain (SummedPanZone), by the pan law of the zone's build (PanPositionOf,
// PanGainOf and PanControllerOf). With a part at the centre, the zone's position and gain are those of its split's pan
// against the pan at the centre.
ntdlib::sequence_export::ZoneBalance ZoneBalanceOf(const PresetZone& zone);

// The zone's level against full level, in amplitude: the square of its volume, and the gain of ZoneBalanceOf. On the
// DS, a zone whose sum is further off the centre than its part plays above full level. In the revolution build, a zone
// whose sum is nearer the centre than its part plays up to 0.7 dB above full level, and its SoundFont zone stops at
// full level (ZoneHeadroomDb).
double ZoneLevel(const PresetZone& zone);

// The most in dB that a zone of the SoundFont can play above its level: the cut that its attenuation contains before it
// reaches 0. Every zone takes the cut of a zone at full volume at the loudest pan of its build (PanCutOf): on the DS
// panned fully to one side. For a mixer that pans linearly (PerformOptions::linear_pans), the zone's level is the
// square of its volume, and it takes no cut.
double ZoneHeadroomDb(const PresetZone& zone, bool linear_pans);

// The sequence's SFZ files: one for each MIDI track, with the presets that it plays, and the WAV files of the samples,
// named after the waves (BankSet::SfzWaveName). The bend ranges come from `midi`, and the names from `title` and
// `preset_names`. `program` goes in each file's first comment. The approximations of the files go in `approximations`.
seqlib::sfz::Instruments BuildSfz(const Performance& perf, const seqlib::midi::MidiReport& midi, BankSet& banks,
                                  const std::string& title, const std::vector<std::string>& preset_names,
                                  const std::string& program, std::map<std::string, uint32_t>& approximations);

// Builds SoundFonts and SFZ files of the programs at `programs` of `bank`, in ascending order, each once. `main_bank`
// is the bank that holds the waves of a bank without samples, or null. Each program p that plays something becomes
// preset p % 128 in bank p / 128 of a SoundFont, and an SFZ file by itself (BuildBankSfz). It plays as a channel plays
// it when it selects the program, with the splits' envelopes as the driver steps them with a tick of
// `tick_microseconds` (dse::PlayerOptions), and the program's LFOs. A program that plays nothing gets no preset and no
// file, and a warning, in the order given. Every zone of the SoundFonts takes the cut of a zone at full volume panned
// fully to one side (PanCut), as a sequence's zones do. `name` names the bank in the files, and `program` is the name
// that goes in the SoundFonts' ISFT and comments and in the SFZ files. The zones and the LFOs follow the rules of
// `build`, the build of the game's driver (dse::BuildOf).
ntdlib::sequence_export::BankConversion ConvertBank(const ntdlib::dse::WaveBank& bank,
                                                    const ntdlib::dse::WaveBank* main_bank,
                                                    std::span<const uint32_t> programs, int tick_microseconds,
                                                    const std::string& name, const std::string& program,
                                                    ntdlib::dse::Build build = ntdlib::dse::Build::kLater);

// The SFZ file of each of `programs` of bank `id` of `banks`, each of which plays its program by itself as a channel
// plays it when it selects the program, and the WAV files of the samples, named after the waves (BankSet::WaveName).
// Program p's file is "<title>_<p>.sfz", with p padded to the digits of the last program. The envelopes take a tick of
// `tick_microseconds`. `title` names the bank. `program` goes in each file's first comment. The zones and the LFOs
// follow the rules of `build`. The approximations of the files go in `warnings`, with the program of each.
seqlib::sfz::Instruments BuildBankSfz(std::span<const uint32_t> programs, BankSet& banks, uint16_t id,
                                      int tick_microseconds, const std::string& title, const std::string& program,
                                      ntdlib::dse::Build build, std::vector<std::string>& warnings);

} // namespace ntdlib::sequence_export::dse
