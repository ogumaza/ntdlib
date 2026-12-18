// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/krawall/convert.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/mapped_bytes.h"

#include "convert_internal.h"
#include "convert_simulation.h"
#include "converted_notes.h"
#include "ntdlib/krawall/module.h"
#include "ntdlib/sequence_export/steps/module_notes.h"
#include "ntdlib/sequence_export/steps/module_ticks.h"

namespace ntdlib::sequence_export::krawall
{
namespace
{

// Plays a module as the conversion does: the model's ticks, the notes of each channel that the track mask picks, with
// their instruments in `instruments`, and each channel's MIDI channel. Returns false where the model played no tick.
// The report takes the warnings and the count of tracks.
bool PlayModule(const MakePlayer& make_player, xsflib::MappedBytes image, const PlayerInfo& info,
                const ModuleSong& entry, const ConvertOptions& settings, InstrumentSet& instruments, Simulation& sim,
                std::vector<std::vector<Note>>& notes, std::vector<int>& midi, ConvertedPiece& report)
{
    // The marked loop starts at the module's second pass if its first plays unlike it as when the channels come back
    // to the loop with the pan or volume that its end left them.
    const auto simulate = [&](int loops, LoopStart start_pass)
    {
        return Simulate(make_player, info, entry, loops, start_pass);
    };
    const auto first_pass_repeats = [&](const Simulation& two)
    {
        return FirstPassRepeats(image, info, two);
    };
    sim = ntdlib::sequence_export::steps::SimulateModule(simulate, settings.loops, first_pass_repeats);

    report.warnings = sim.warnings;
    if (sim.ticks.empty())
    {
        return false;
    }

    // The notes of each channel chosen, and their MIDI channels. With more than 15 channels that play notes, channels
    // share MIDI channels.
    const auto make = [&](size_t c)
    {
        return MakeNotes(image, info, sim, int(c), instruments);
    };
    report.tracks +=
        ntdlib::sequence_export::steps::MakeTickNotes(sim, settings.track_mask, make, notes, midi, report.warnings);

    return true;
}

} // namespace

ConvertedPiece ConvertPiece(const MakePlayer& make_player, xsflib::MappedBytes image, const PlayerInfo& info,
                            const ModuleSong& piece, const ConvertOptions& options, InstrumentSet& instruments,
                            const PieceText* text)
{
    ConvertedPiece report;
    Simulation sim;
    std::vector<std::vector<Note>> notes;
    std::vector<int> midi;
    if (!PlayModule(make_player, image, info, piece, options, instruments, sim, notes, midi, report))
    {
        return report;
    }

    report.played = true;
    const Timing timing = ntdlib::sequence_export::steps::MakeTickTiming(sim);
    const double rate = sim.rate;
    report.seconds = double(sim.ticks[sim.plan.end].time) / rate;
    if (sim.plan.loops)
    {
        report.loop_start = double(sim.ticks[sim.plan.loop_start].time) / rate;
        report.loop_end = double(sim.ticks[sim.plan.loop_end].time) / rate;
    }

    report.bpm = 60e6 / timing.tempos.front().second;

    report.silent = report.tracks == 0;
    if (!report.silent && text)
    {
        TrackLevels levels;
        report.midi = ntdlib::sequence_export::steps::TickMidiBytes(text->title, text->description, sim, timing, notes,
                                                                    midi, options.levels, levels);
        if (levels.full > 0)
        {
            report.warnings.push_back(FullLevelsWarning(levels.full));
        }

        if (options.levels.linear)
        {
            report.track_levels = std::move(levels.highest);
        }
    }

    return report;
}

ConvertedModule ConvertedNotes(const MakePlayer& make_player, xsflib::MappedBytes image, const PlayerInfo& info,
                               const ModuleSong& piece, const ConvertOptions& options)
{
    ConvertedModule out;
    ConvertedPiece report;
    InstrumentSet instruments;
    Simulation sim;
    std::vector<std::vector<Note>> notes;
    std::vector<int> midi;
    const bool played = PlayModule(make_player, image, info, piece, options, instruments, sim, notes, midi, report);
    out.warnings = report.warnings;
    if (!played)
    {
        return out;
    }

    const Timing timing = ntdlib::sequence_export::steps::MakeTickTiming(sim);
    const Plan& plan = sim.plan;
    out.valid = true;
    out.truncated = sim.truncated;
    out.ticks_per_quarter = uint32_t(timing.meter.quarter_ticks);
    out.end = timing.ticks[plan.end];
    out.seconds = double(sim.ticks[plan.end].time) / sim.rate;
    if (plan.loops)
    {
        out.loops = true;
        out.loop_start = timing.ticks[plan.loop_start];
        out.loop_end = timing.ticks[plan.loop_end];
    }

    for (const auto& [tick, micros] : timing.tempos)
    {
        out.tempos.emplace_back(tick, micros);
    }

    // The rows and the channels' levels up to the end.
    for (size_t i = 0; i < plan.end; i++)
    {
        const TickData& d = sim.ticks[i];
        if (d.row)
        {
            out.rows.push_back({timing.ticks[i], d.row_data, d.row_end, d.order, d.pattern_row});
        }

        for (int c = 0; c < sim.channels; c++)
        {
            const auto [volume, pan] = d.levels[size_t(c)];
            if (i == 0 || d.levels[size_t(c)] != sim.ticks[i - 1].levels[size_t(c)])
            {
                out.levels.push_back({c, timing.ticks[i], volume, pan});
            }
        }
    }

    // The notes that the MIDI file writes.
    for (size_t c = 0; c < notes.size(); c++)
    {
        for (const Note& n : notes[c])
        {
            const uint32_t on = timing.ticks[n.on];
            const uint32_t off = timing.ticks[n.off];
            if (on < off)
            {
                out.notes.push_back({int(c), n.entry, on, off, n.key, n.program, n.interpolated});
            }
        }
    }

    return out;
}

} // namespace ntdlib::sequence_export::krawall
