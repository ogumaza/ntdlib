// SPDX-License-Identifier: MIT

// The beat and the bars of a module's MIDI file, for the conversions of the drivers that play modules: the choice
// between 4/4 and 12/8, the bars that the patterns give, and the time signatures.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "seqlib/midi/builder.h"
#include "seqlib/midi/performance.h"

namespace ntdlib::sequence_export::steps
{

// The most rows that a beat, or an eighth note in 12/8, can have.
constexpr uint32_t kMaxBeatRows = 64;

// A step of a module's playback that a conversion gives a MIDI tick: a tick of the player's, or a row.
struct ModuleStep
{
    bool row = false;       // a row starts on the step
    int order = 0;          // the row's order
    int pattern_row = 0;    // the row's number in its pattern
    uint32_t row_ticks = 0; // the MIDI ticks of the step's row
};

// A run of rows within one order. A new run starts when the order changes or playback returns to the same or an earlier
// row.
struct OrderRun
{
    size_t start = 0; // the step of its first row
    size_t steps = 0; // the steps to the next run, or to the end
    int order = 0;
    int first_row = 0; // its first row's number in the pattern: more than 0 after a break
};

// Returns the runs of rows that the module's orders play.
std::vector<OrderRun> OrderRuns(const std::vector<ModuleStep>& steps);

// MIDI ticks per quarter note and the choice of 4/4 or 12/8. In 12/8, the beat is a dotted quarter note.
struct Meter
{
    uint32_t quarter_ticks = 1;
    bool compound = false;
};

// Returns the ticks in a full bar of `meter`.
size_t BarTicks(const Meter& meter);

// Chooses a beat and meter from the row lengths and the pattern boundaries. In 4/4, a quarter note spans a power-of-two
// number of rows. In 12/8, each eighth note does. The target beat tempo is at least 105 BPM and below 210, with
// `row_ticks` MIDI ticks per row and `tick_seconds` seconds per MIDI tick. 12/8 wins when more of the runs' MIDI ticks,
// in `ticks`, fit whole bars of it than of 4/4. 48-row patterns at two rows per eighth note do. `ticks` contains the
// MIDI tick of each step, and of the end. The count leaves out the first run and the last. The first may be a lead-in,
// and the last may end early.
Meter ChooseMeter(const std::vector<uint32_t>& ticks, const std::vector<OrderRun>& runs, uint32_t row_ticks,
                  double tick_seconds);

// Returns bar start positions in MIDI ticks, with `bar` MIDI ticks in a full bar. Bars align to each pattern's first
// row, and any rows that a run skips count as long as its first row. A pattern that ends early has a short final bar.
// If a break or jump cuts the first order short, like a game's lead-in, its partial bar comes at the start instead, as
// a pickup, each time the first order plays.
std::vector<uint32_t> BarStarts(const std::vector<ModuleStep>& steps, const std::vector<uint32_t>& ticks,
                                const std::vector<OrderRun>& runs, size_t bar);

// Writes a time signature to `conductor` wherever the length of the bars that start at `bars` changes. Full bars use
// 4/4 or 12/8. A shorter bar counts the largest note value that divides it evenly, from quarter notes in 4/4 or eighth
// notes in 12/8 down to 128th notes. The last bar keeps the previous signature, even if the file ends partway through
// it.
void WriteBarSignatures(seqlib::midi::TrackBuilder& conductor, const std::vector<uint32_t>& bars, const Meter& meter);

// Writes the conductor track of a module's MIDI file: its name `title`, the description `about`, the bars' signatures
// and the tempo map of `timing`, the reverb times `reverb_times` (TrackBuilder::ReverbTimes), and the loop's markers
// and the end of `plan`, at the MIDI ticks of `ticks`. `Timing` has the fields `meter`, `bars` and `tempos`, and
// `Plan` the fields `loops`, `loop_start`, `loop_end` and `end`.
template <typename Timing, typename Plan>
void WriteModuleConductor(seqlib::midi::TrackBuilder& conductor, const std::string& title, const std::string& about,
                          const Timing& timing, const std::vector<uint32_t>& ticks, const Plan& plan,
                          std::span<const seqlib::midi::Performance::ReverbTime> reverb_times = {})
{
    conductor.Name(title);
    conductor.Meta(0, 0x01, about);
    WriteBarSignatures(conductor, timing.bars, timing.meter);
    for (const auto& [tick, micros] : timing.tempos)
    {
        conductor.Tempo(tick, micros);
    }

    std::optional<seqlib::midi::Performance::Loop> loop;
    if (plan.loops)
    {
        loop = seqlib::midi::Performance::Loop{ticks[plan.loop_start], ticks[plan.loop_end]};
    }

    conductor.ReverbTimes(reverb_times, loop);
    if (loop)
    {
        conductor.Meta(loop->start, 0x06, "loopStart");
        conductor.Meta(loop->end, 0x06, "loopEnd");
    }

    conductor.SetEnd(ticks[plan.end]);
}

} // namespace ntdlib::sequence_export::steps
