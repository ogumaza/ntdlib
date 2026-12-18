// SPDX-License-Identifier: MIT

// Definitions that the parts of the Krawall conversion share (convert.cpp and convert_simulation.h): the names they
// use, and the ticks of a module, its notes and timing. Only those files include this header. The definitions
// therefore keep internal linkage.

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/midi/builder.h"
#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/player.h"
#include "ntdlib/krawall/walk.h"
#include "ntdlib/sequence_export/krawall/convert.h"
#include "ntdlib/sequence_export/krawall/soundfont.h"
#include "ntdlib/sequence_export/steps/channel_writer.h"
#include "ntdlib/sequence_export/steps/module_bars.h"
#include "ntdlib/sequence_export/steps/module_loop.h"
#include "ntdlib/sequence_export/steps/module_notes.h"
#include "ntdlib/sequence_export/steps/module_ticks.h"
#include "ntdlib/sequence_export/steps/pass_comparison.h"

namespace ntdlib::sequence_export::krawall
{

using ntdlib::krawall::Channel;
using ntdlib::krawall::kPlayerChannels;
using ntdlib::krawall::MixVoice;
using ntdlib::krawall::ModuleSong;
using ntdlib::krawall::Player;
using ntdlib::krawall::PlayerInfo;
using xsflib::MappedBytes;
using Plan = ntdlib::krawall::PiecePlan;
using ntdlib::sequence_export::steps::kModuleMaxSeconds;
using ntdlib::sequence_export::steps::LoopStart;
using ntdlib::sequence_export::steps::ModuleNote;
using ntdlib::sequence_export::steps::ModuleSound;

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

// The model's ticks for the stretch of a module that the plan covers.
using Simulation = ntdlib::sequence_export::steps::TickRun<TickData>;

// A note: a sample that a channel's mixer channel plays from the tick a note or an effect starts it until it stops,
// another starts, or the module ends. Its steps are the module's ticks.
struct Note : ModuleNote
{
    uint32_t entry = 0;        // the address of the byte of flags of the entry that started it
    bool interpolated = false; // the mixer interpolates its sample's points
};

using Timing = ntdlib::sequence_export::steps::TickTiming;

} // namespace
} // namespace ntdlib::sequence_export::krawall
