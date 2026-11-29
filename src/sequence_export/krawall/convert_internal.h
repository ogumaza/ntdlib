// SPDX-License-Identifier: MIT

// Definitions that the parts of the Krawall conversion share (convert.cpp and convert_simulation.h): the names they
// use, and the simulation of a module, its notes and timing. Only those files include this header. The definitions
// therefore keep internal linkage.

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/midi/builder.h"

#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/player.h"
#include "ntdlib/krawall/walk.h"
#include "ntdlib/mapped_bytes.h"
#include "ntdlib/sequence_export/krawall/convert.h"
#include "ntdlib/sequence_export/krawall/soundfont.h"
#include "ntdlib/sequence_export/steps/channel_writer.h"
#include "ntdlib/sequence_export/steps/module_bars.h"
#include "ntdlib/sequence_export/steps/pass_comparison.h"

namespace ntdlib::sequence_export::krawall
{

using ntdlib::MappedBytes;
using ntdlib::krawall::Channel;
using ntdlib::krawall::kPlayerChannels;
using ntdlib::krawall::MixVoice;
using ntdlib::krawall::ModuleSong;
using ntdlib::krawall::Player;
using ntdlib::krawall::PlayerInfo;
using Plan = ntdlib::krawall::PiecePlan;
using ntdlib::sequence_export::steps::BarStarts;
using ntdlib::sequence_export::steps::BarTicks;
using ntdlib::sequence_export::steps::BendRangeFor;
using ntdlib::sequence_export::steps::ChannelWriter;
using ntdlib::sequence_export::steps::ChooseMeter;
using ntdlib::sequence_export::steps::kMelodicChannels;
using ntdlib::sequence_export::steps::kSmallBend;
using ntdlib::sequence_export::steps::LoopStart;
using ntdlib::sequence_export::steps::MelodicChannel;
using ntdlib::sequence_export::steps::Meter;
using ntdlib::sequence_export::steps::ModuleStep;
using ntdlib::sequence_export::steps::NumberedPreset;
using ntdlib::sequence_export::steps::OrderRun;
using ntdlib::sequence_export::steps::OrderRuns;
using ntdlib::sequence_export::steps::PassComparison;
using seqlib::midi::LevelsToControllers;
using MidiFile = seqlib::midi::FileBuilder;
using MidiTrack = seqlib::midi::TrackBuilder;

namespace
{

// A channel's mixer channel after a tick, and the channel's last entry.
struct Voice : MixVoice
{
    uint32_t entry = 0; // the address of the byte of flags of the channel's last entry in a row
};

// What the conversion keeps of a tick.
struct TickData
{
    uint64_t time = 0;     // the mixer's samples from the module's first tick
    uint32_t length = 0;   // the samples to the next tick
    bool row = false;      // a row starts on the tick
    int order = 0;         // the row's order
    int pattern_row = 0;   // the row's number in its pattern
    int speed = 0;         // the ticks of its row, at least 1
    uint32_t row_data = 0; // the row's first byte, and the address after the 0 that ends it
    uint32_t row_end = 0;
    std::array<Voice, kPlayerChannels> voices;
    std::array<std::pair<int8_t, int8_t>, kPlayerChannels> levels; // each channel's volume and pan
};

// The model's output for the stretch of a module that the plan covers.
struct Simulation
{
    std::vector<TickData> ticks; // up to and including the plan's end
    Plan plan;
    int channels = 0;
    double mix_rate = 0;
    bool truncated = false; // cut off without a loop or a stop
    std::vector<std::string> warnings;
};

// A tick of a note: how far its pitch is from the note's key, in semitones, and its levels.
struct Sound
{
    size_t tick = 0;
    double bend = 0;
    double left = 0;
    double right = 0;
};

// A note: a sample that a channel's mixer channel plays from the tick a note or an effect starts it until it stops,
// another starts, or the module ends.
struct Note
{
    size_t on = 0;
    size_t off = 0;
    int key = 0;
    int program = 0;
    uint32_t entry = 0;        // the address of the byte of flags of the entry that started it
    bool interpolated = false; // the mixer interpolates its sample's points
    std::vector<Sound> sounds;
};

// MIDI timing based on the most common speed. At that speed, and at power-of-two multiples or fractions of it, each
// player tick occupies the same number of MIDI ticks. This lets a module halve its speed for finer rows without
// changing the MIDI tempo. At other speeds, each row gets the usual number of MIDI ticks, and the tempo changes to
// preserve its playback duration, subject to the resolution limit below.
struct Timing
{
    Meter meter;                                       // in MIDI ticks
    std::vector<uint32_t> ticks;                       // the MIDI tick of each of the module's ticks, and of the end
    std::vector<std::pair<uint32_t, uint32_t>> tempos; // MIDI tick and microseconds a quarter note
    std::vector<uint32_t> bars;                        // the MIDI ticks that start a bar
};

} // namespace
} // namespace ntdlib::sequence_export::krawall
