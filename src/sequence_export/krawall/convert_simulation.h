// SPDX-License-Identifier: MIT

// The simulation of a Krawall module and its notes. Only convert.cpp includes this header. Its definitions therefore
// keep internal linkage.

#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

#include "convert_internal.h"

namespace ntdlib::sequence_export::krawall
{
namespace
{

// Returns a channel's mixer channel after a tick, and the channel's last entry.
Voice VoiceOf(const Player& player, const Channel& ch)
{
    Voice v;
    v.entry = ch.entry;
    static_cast<MixVoice&>(v) = player.VoiceOf(ch);

    return v;
}

// Runs the model until a row revisits an earlier module position with the same speed, tempo and pattern-loop state, and
// the module has played the loop between them `loops` times in all (WalkPiece). From LoopStart::kSecondPass, the loop
// starts at the module's second pass through it. The module then plays the first pass before it. A song of a module
// that separates songs with +++ plays in song mode. Song mode loops back to the song's start at the song's end.
Simulation Simulate(const MakePlayer& make_player, const PlayerInfo& info, const ModuleSong& song, int loops,
                    LoopStart start_pass)
{
    Simulation sim;
    const std::unique_ptr<Player> made = make_player(song);
    Player& player = *made;
    sim.channels = player.Module().channels;
    sim.rate = info.mix_rate;
    if (!player.Valid())
    {
        sim.warnings = player.Warnings();
        return sim;
    }

    uint64_t first = 0;
    const auto record = [&](uint64_t time, size_t /*tick*/)
    {
        if (sim.ticks.empty())
        {
            first = time;
        }

        TickData d;
        d.time = time - first;
        d.length = player.TickSamples();
        d.row = player.TickInRow() == 0;
        d.order = player.RowOrder();
        d.pattern_row = player.RowNumber();
        d.speed = std::max(player.Speed(), 1);
        d.row_data = player.RowData();
        d.row_end = player.RowEnd();
        for (int c = 0; c < sim.channels; c++)
        {
            const Channel& channel = player.Channels()[size_t(c)];
            d.voices[size_t(c)] = VoiceOf(player, channel);
            d.levels[size_t(c)] = {channel.volume, channel.panning};
        }

        sim.ticks.push_back(d);
    };

    // The walk finds the loop, plays its passes and cuts off a module that neither stops nor loops.
    const ntdlib::krawall::WalkOptions walk_options = {
        .loops = loops,
        .second_pass = start_pass == LoopStart::kSecondPass,
        .most_samples = uint64_t(double(kModuleMaxSeconds) * info.mix_rate),
    };
    const ntdlib::krawall::PieceWalk walk = ntdlib::krawall::WalkPiece(player, walk_options, record);
    if (sim.ticks.empty())
    {
        sim.warnings = player.Warnings();
        return sim;
    }

    ntdlib::sequence_export::steps::FinishTickRun(sim, walk);
    sim.warnings.insert(sim.warnings.end(), player.Warnings().begin(), player.Warnings().end());

    return sim;
}

// Returns the notes of channel `c`, adding their instruments to `instruments`.
std::vector<Note> MakeNotes(xsflib::MappedBytes image, const PlayerInfo& info, const Simulation& sim, int c,
                            InstrumentSet& instruments)
{
    // A note starts where the mixer channel plays another sample or its sample moves.
    const auto voice_at = [&](size_t i) -> const Voice&
    {
        return sim.ticks[i].voices[size_t(c)];
    };
    const auto started = [](const Voice& v, const Voice& last)
    {
        return v.handle != last.handle || v.moves != last.moves;
    };
    const auto start_note = [&](const Voice& v, Note& n)
    {
        n.entry = v.entry;
        n.interpolated = v.interpolated;
        n.program = instruments.Program(v.sample, v.sample_index, v.offset);
        return double(SampleRate(image, info, v.sample));
    };

    return ntdlib::sequence_export::steps::MakeModuleNotes<Note>(sim.plan.end + 1, kRootKey, voice_at, started,
                                                                 start_note);
}

// Returns true if the notes of the module's second pass through its loop start as those of its first do: on the same
// channels and ticks from the pass's start, with the same sample, start point, key, bend and levels, and ticks of the
// same length. The module's channels keep their pan and volume when it comes back to its loop. The first pass can
// therefore play unlike the later ones. `sim` has to contain two passes of the loop.
bool FirstPassRepeats(xsflib::MappedBytes image, const PlayerInfo& info, const Simulation& sim)
{
    InstrumentSet instruments;
    std::vector<std::vector<Note>> notes;
    for (int c = 0; c < sim.channels; c++)
    {
        notes.push_back(MakeNotes(image, info, sim, c, instruments));
    }

    return ntdlib::sequence_export::steps::TickPassesAlike(sim, notes);
}

} // namespace
} // namespace ntdlib::sequence_export::krawall
