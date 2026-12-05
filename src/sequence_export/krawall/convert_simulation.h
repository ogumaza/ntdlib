// SPDX-License-Identifier: MIT

// The simulation of a Krawall module, its notes, and the MIDI file's timing. Only convert.cpp includes this header. Its
// definitions therefore keep internal linkage.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <numeric>
#include <set>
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
    sim.mix_rate = info.mix_rate;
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

    if (walk.cut_off)
    {
        sim.warnings.push_back("found no loop within an hour, so the module is cut off there");
        sim.truncated = true;
    }

    sim.plan = walk.plan;
    sim.ticks.resize(walk.ticks);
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
    const Plan& plan = sim.plan;
    InstrumentSet instruments;
    std::vector<std::vector<Note>> notes;
    for (int c = 0; c < sim.channels; c++)
    {
        notes.push_back(MakeNotes(image, info, sim, c, instruments));
    }

    const auto time_of = [](size_t tick)
    {
        return uint64_t(tick);
    };
    const auto length_of = [&](size_t tick)
    {
        return sim.ticks[tick].length;
    };

    return ntdlib::sequence_export::steps::PassesAlike(plan.loop_start, plan.loop_end - plan.loop_start, notes, time_of,
                                                       length_of);
}

// Returns the key with the largest count, the first of those that tie.
template <typename K>
K Commonest(const std::map<K, size_t>& counts)
{
    K best{};
    size_t most = 0;
    for (const auto& [key, count] : counts)
    {
        if (count > most)
        {
            best = key;
            most = count;
        }
    }

    return best;
}

// Returns whether one speed is a power-of-two multiple of the other. These speeds share a beat grid: rows divide or
// combine evenly.
bool SameGrid(uint32_t speed, uint32_t main)
{
    const uint32_t high = std::max(speed, main), low = std::min(speed, main);
    return low > 0 && high % low == 0 && ((high / low) & (high / low - 1)) == 0;
}

Timing MakeTiming(const Simulation& sim)
{
    // The rows at each speed, and the ticks of each length.
    Timing t;
    std::map<int, size_t> speeds;
    std::map<uint32_t, size_t> lengths;
    for (const TickData& d : sim.ticks)
    {
        lengths[d.length]++;
        if (d.row)
        {
            speeds[d.speed]++;
        }
    }

    const uint32_t main = uint32_t(std::max(Commonest(speeds), 1));

    // Increase the MIDI resolution so rows at other speeds can be divided evenly into player ticks. The ticks per
    // quarter note must fit in 15 bits. If a speed would require a higher resolution, leave its player ticks on the
    // normal grid.
    uint32_t scale = 1;
    std::set<uint32_t> stretched;
    for (const auto& entry : speeds)
    {
        const uint32_t s = uint32_t(entry.first);
        const uint32_t need = std::lcm(scale, s / std::gcd(s, main));
        if (!SameGrid(s, main) && 2 * kMaxBeatRows * main * need <= 32767)
        {
            scale = need;
            stretched.insert(s);
        }
    }

    // Each tick's MIDI tick.
    uint32_t at = 0;
    for (const TickData& d : sim.ticks)
    {
        t.ticks.push_back(at);
        const uint32_t s = uint32_t(d.speed);
        at += stretched.count(s) ? main * scale / s : scale;
    }

    t.ticks.push_back(at);

    // The beat, from the commonest length of tick, and the bars. A row lasts its speed's count of ticks.
    std::vector<ModuleStep> steps;
    for (size_t i = 0; i < sim.ticks.size(); i++)
    {
        const TickData& d = sim.ticks[i];
        steps.push_back({d.row, d.order, d.pattern_row, (t.ticks[i + 1] - t.ticks[i]) * uint32_t(d.speed)});
    }

    const std::vector<OrderRun> runs = OrderRuns(steps);
    t.meter = ChooseMeter(t.ticks, runs, main * scale, double(Commonest(lengths)) / sim.mix_rate / scale);
    t.bars = BarStarts(steps, t.ticks, runs, BarTicks(t.meter));

    // A tempo that gives each tick its length.
    uint32_t tempo = 0;
    for (size_t i = 0; i < sim.ticks.size(); i++)
    {
        const uint32_t s = uint32_t(sim.ticks[i].speed);
        const double stretch = stretched.count(s) ? double(s) / main : 1;
        const double seconds = double(sim.ticks[i].length) / sim.mix_rate * t.meter.quarter_ticks / scale * stretch;
        const uint32_t micros = uint32_t(std::lround(seconds * 1e6));
        if (micros != tempo)
        {
            t.tempos.push_back({t.ticks[i], micros});
            tempo = micros;
        }
    }

    return t;
}

} // namespace
} // namespace ntdlib::sequence_export::krawall
