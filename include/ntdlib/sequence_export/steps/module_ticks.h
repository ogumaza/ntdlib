// SPDX-License-Identifier: MIT

// The stages of a module's conversion whose steps are the player's ticks: the run of a player a tick at a time, the
// MIDI file's timing, the check whether the loop's first pass plays as the later ones do, and the MIDI channels of the
// module's channels. A run comes from a model of the player or from the game's code. The caller says what a tick
// records.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <numeric>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "seqlib/midi/builder.h"

#include "ntdlib/sequence_export/linear_pan.h"
#include "ntdlib/sequence_export/steps/channel_writer.h"
#include "ntdlib/sequence_export/steps/module_bars.h"
#include "ntdlib/sequence_export/steps/module_loop.h"
#include "ntdlib/sequence_export/steps/module_midi.h"
#include "ntdlib/sequence_export/steps/module_notes.h"

namespace ntdlib::sequence_export::steps
{

// A run of a module a tick at a time, over the stretch that its plan covers. `Tick` is the caller's record of a tick.
// It has the fields `time`, from the first tick, and `length`, to the next tick, both in units of which `rate` make a
// second. It also has `row` (a row starts on the tick), `order`, `pattern_row` (the row's number in its pattern),
// `speed` (the ticks of its row, at least 1) and `voices`, each channel's record of MakeModuleNotes after the tick.
template <typename Tick>
struct TickRun
{
    std::vector<Tick> ticks; // up to and including the plan's end
    ModulePlan plan;
    int channels = 0;
    double rate = 0;
    bool truncated = false; // cut off without a loop or a stop
    std::vector<std::string> warnings;
};

// Ends `run` on what its walk found: the plan, the ticks up to the plan's end, and a warning where the module was cut
// off without a loop.
template <typename Tick>
void FinishTickRun(TickRun<Tick>& run, const ModuleWalk& walk)
{
    if (walk.cut_off)
    {
        run.warnings.push_back("found no loop within an hour, so the module is cut off there");
        run.truncated = true;
    }

    run.plan = walk.plan;
    run.ticks.resize(walk.ticks);
}

// The MIDI file's timing, from the most common speed. At that speed, and at power-of-two multiples or fractions of it,
// each tick of the player takes the same number of MIDI ticks. A module can then halve its speed for finer rows without
// a change of the MIDI tempo. At other speeds, each row gets the usual number of MIDI ticks, and the tempo changes to
// keep its length, within the limit of the resolution (MakeTickTiming).
struct TickTiming
{
    Meter meter;                                       // in MIDI ticks
    std::vector<uint32_t> ticks;                       // the MIDI tick of each of the module's ticks, and of the end
    std::vector<std::pair<uint32_t, uint32_t>> tempos; // MIDI tick and microseconds a quarter note
    std::vector<uint32_t> bars;                        // the MIDI ticks that start a bar
};

namespace detail
{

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
inline bool SameGrid(uint32_t speed, uint32_t main)
{
    const uint32_t high = std::max(speed, main), low = std::min(speed, main);
    return low > 0 && high % low == 0 && ((high / low) & (high / low - 1)) == 0;
}

} // namespace detail

// Returns the timing of the MIDI file of `run`. Each tick lasts its `length`.
template <typename Tick>
TickTiming MakeTickTiming(const TickRun<Tick>& run)
{
    using Length = decltype(Tick::length);

    // The rows at each speed, and the ticks of each length.
    TickTiming t;
    std::map<int, size_t> speeds;
    std::map<Length, size_t> lengths;
    for (const Tick& d : run.ticks)
    {
        lengths[d.length]++;
        if (d.row)
        {
            speeds[d.speed]++;
        }
    }

    const uint32_t main = uint32_t(std::max(detail::Commonest(speeds), 1));

    // Increase the MIDI resolution so rows at other speeds can be divided evenly into player ticks. The ticks per
    // quarter note must fit in 15 bits. If a speed would require a higher resolution, leave its player ticks on the
    // normal grid.
    uint32_t scale = 1;
    std::set<uint32_t> stretched;
    for (const auto& entry : speeds)
    {
        const uint32_t s = uint32_t(entry.first);
        const uint32_t need = std::lcm(scale, s / std::gcd(s, main));
        if (!detail::SameGrid(s, main) && 2 * kMaxBeatRows * main * need <= 32767)
        {
            scale = need;
            stretched.insert(s);
        }
    }

    // Each tick's MIDI tick.
    uint32_t at = 0;
    for (const Tick& d : run.ticks)
    {
        t.ticks.push_back(at);
        const uint32_t s = uint32_t(d.speed);
        at += stretched.count(s) ? main * scale / s : scale;
    }

    t.ticks.push_back(at);

    // The beat, from the commonest length of tick, and the bars. A row lasts its speed's count of ticks.
    std::vector<ModuleStep> steps;
    for (size_t i = 0; i < run.ticks.size(); i++)
    {
        const Tick& d = run.ticks[i];
        steps.push_back({d.row, d.order, d.pattern_row, (t.ticks[i + 1] - t.ticks[i]) * uint32_t(d.speed)});
    }

    const std::vector<OrderRun> runs = OrderRuns(steps);
    t.meter = ChooseMeter(t.ticks, runs, main * scale, double(detail::Commonest(lengths)) / run.rate / scale);
    t.bars = BarStarts(steps, t.ticks, runs, BarTicks(t.meter));

    // A tempo that gives each tick its length.
    uint32_t tempo = 0;
    for (size_t i = 0; i < run.ticks.size(); i++)
    {
        const uint32_t s = uint32_t(run.ticks[i].speed);
        const double stretch = stretched.count(s) ? double(s) / main : 1;
        const double seconds = double(run.ticks[i].length) / run.rate * t.meter.quarter_ticks / scale * stretch;
        const uint32_t micros = uint32_t(std::lround(seconds * 1e6));
        if (micros != tempo)
        {
            t.tempos.push_back({t.ticks[i], micros});
            tempo = micros;
        }
    }

    return t;
}

// Returns true if the notes of the module's second pass through its loop start as those of its first do: on the same
// channels and ticks from the pass's start, with the same program, key, bend and levels, and ticks of the same length
// (PassesAlike). `run` has to contain two passes of the loop, and `notes` each channel's notes in it.
template <typename Tick, typename Note>
bool TickPassesAlike(const TickRun<Tick>& run, const std::vector<std::vector<Note>>& notes)
{
    const ModulePlan& plan = run.plan;
    const auto time_of = [](size_t tick)
    {
        return uint64_t(tick);
    };
    const auto length_of = [&](size_t tick)
    {
        return run.ticks[tick].length;
    };

    return PassesAlike(plan.loop_start, plan.loop_end - plan.loop_start, notes, time_of, length_of);
}

namespace detail
{

// The steps of CC10 or CC11, and the semitones of bend, by which two notes' settings can differ on one MIDI channel.
constexpr int kSettingTolerance = 3;
constexpr double kBendTolerance = 0.05;

// What a track sets for a note at a tick: its key, its pan and expression, and its bend. A key of -1 means no note.
struct TickState
{
    int key = -1;
    int pan = 64;
    int expression = 0;
    double bend = 0;
};

// Returns the settings that the channel's notes set at each tick up to the module's end.
template <typename Tick, typename Note>
std::vector<TickState> TickStates(const TickRun<Tick>& run, const std::vector<Note>& notes)
{
    std::vector<TickState> states(run.plan.end);
    for (const Note& n : notes)
    {
        for (const ModuleSound& s : n.sounds)
        {
            TickState& state = states[s.step];
            state.key = n.key;
            seqlib::midi::LevelsToControllers(s.left, s.right, state.pan, state.expression);
            state.bend = s.bend;
        }
    }

    return states;
}

// Returns whether two notes at a tick require settings that one MIDI channel can't give both: another pan, expression
// or bend, or the same key, whose note off would end both.
inline bool Clashes(const TickState& a, const TickState& b)
{
    return a.key == b.key || std::abs(a.pan - b.pan) > kSettingTolerance ||
           std::abs(a.expression - b.expression) > kSettingTolerance || std::fabs(a.bend - b.bend) > kBendTolerance;
}

// Returns the time, in the run's units, in which two channels' notes sound at once with settings that clash.
template <typename Tick>
auto Clash(const TickRun<Tick>& run, const std::vector<TickState>& a, const std::vector<TickState>& b)
{
    decltype(Tick::time) total{};
    for (size_t i = 0; i < a.size(); i++)
    {
        if (a[i].key >= 0 && b[i].key >= 0 && Clashes(a[i], b[i]))
        {
            total += run.ticks[i + 1].time - run.ticks[i].time;
        }
    }

    return total;
}

// Returns the notes without the silence at their ends: the ticks from which both of a note's levels are 0. The game's
// output has nothing of the note then. On a shared MIDI channel, another track's expression would make the note sound
// again. A note whose levels stay 0 throughout goes.
template <typename Note>
std::vector<Note> WithoutFinalSilence(const std::vector<Note>& notes)
{
    std::vector<Note> kept;
    for (Note n : notes)
    {
        size_t end = n.sounds.size();
        while (end > 0 && n.sounds[end - 1].left == 0 && n.sounds[end - 1].right == 0)
        {
            end--;
        }
        if (end == 0)
        {
            continue;
        }

        if (end < n.sounds.size())
        {
            n.off = n.sounds[end].step;
            n.sounds.resize(end);
        }

        kept.push_back(std::move(n));
    }

    return kept;
}

// Returns each channel's MIDI channel, from the channels other than the drum channel. With up to 15 channels that play
// notes, each takes one. With more, channels share them. A MIDI channel's controllers and bend act on all its notes.
// Each channel starts in a group of its own. The two groups that clash least then merge until 15 are left. A tie goes
// to the lower channels. The groups take MIDI channels in the order of their lowest channels. `notes` contains the
// notes without their final silence.
template <typename Tick, typename Note>
std::vector<int> SharedMidiChannels(const TickRun<Tick>& run, const std::vector<std::vector<Note>>& notes)
{
    using Time = decltype(Tick::time);
    std::vector<size_t> playing;
    std::vector<std::vector<TickState>> states;
    for (size_t c = 0; c < notes.size(); c++)
    {
        if (!notes[c].empty())
        {
            playing.push_back(c);
            states.push_back(TickStates(run, notes[c]));
        }
    }

    const size_t count = playing.size();
    std::vector<std::vector<Time>> clash(count, std::vector<Time>(count));
    for (size_t a = 0; a < count; a++)
    {
        for (size_t b = a + 1; b < count; b++)
        {
            clash[a][b] = clash[b][a] = Clash(run, states[a], states[b]);
        }
    }

    std::vector<std::vector<size_t>> groups(count);
    for (size_t a = 0; a < count; a++)
    {
        groups[a] = {a};
    }
    while (groups.size() > kMelodicChannels)
    {
        size_t best_a = 0;
        size_t best_b = 1;
        bool found = false;
        Time least{};
        for (size_t a = 0; a < groups.size(); a++)
        {
            for (size_t b = a + 1; b < groups.size(); b++)
            {
                Time added{};
                for (size_t x : groups[a])
                {
                    for (size_t y : groups[b])
                    {
                        added += clash[x][y];
                    }
                }
                if (!found || added < least)
                {
                    best_a = a;
                    best_b = b;
                    least = added;
                    found = true;
                }
            }
        }

        groups[best_a].insert(groups[best_a].end(), groups[best_b].begin(), groups[best_b].end());
        groups.erase(groups.begin() + std::ptrdiff_t(best_b));
    }

    std::vector<int> midi(notes.size(), MelodicChannel(0));
    for (size_t g = 0; g < groups.size(); g++)
    {
        for (size_t x : groups[g])
        {
            midi[playing[x]] = MelodicChannel(int(g));
        }
    }

    return midi;
}

// Returns each channel's MIDI channel in a module where every channel that plays notes gets one. In a module with up to
// 15 channels, channel c takes the c-th. In a module with more, the 15 channels whose notes last longest take one each,
// in the channels' order.
template <typename Tick, typename Note>
std::vector<int> SeparateMidiChannels(const TickRun<Tick>& run, const std::vector<std::vector<Note>>& notes)
{
    using Time = decltype(Tick::time);
    std::vector<int> midi(notes.size());
    if (notes.size() <= kMelodicChannels)
    {
        for (size_t c = 0; c < notes.size(); c++)
        {
            midi[c] = MelodicChannel(int(c));
        }

        return midi;
    }

    std::vector<Time> length(notes.size());
    for (size_t c = 0; c < notes.size(); c++)
    {
        for (const Note& n : notes[c])
        {
            length[c] += run.ticks[n.off].time - run.ticks[n.on].time;
        }
    }

    std::vector<size_t> order(notes.size());
    std::iota(order.begin(), order.end(), size_t(0));
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return length[a] > length[b]; });

    std::vector<size_t> first(order.begin(), order.begin() + kMelodicChannels);
    std::sort(first.begin(), first.end());
    for (size_t k = 0; k < first.size(); k++)
    {
        midi[first[k]] = MelodicChannel(int(k));
    }

    return midi;
}

} // namespace detail

// Sets `notes` to the notes of each channel of `run` whose bit in `track_mask` is set, from `make(channel)`, and `midi`
// to each channel's MIDI channel. With up to 15 channels that play notes, each gets one. With more, the notes lose
// their final silence, and the channels whose notes clash least share MIDI channels. `warnings` then gets a line for
// each two channels on one MIDI channel whose notes clash. Returns the count of tracks: the channels picked that play
// notes.
template <typename Tick, typename Note, typename Make>
int MakeTickNotes(const TickRun<Tick>& run, uint32_t track_mask, const Make& make,
                  std::vector<std::vector<Note>>& notes, std::vector<int>& midi, std::vector<std::string>& warnings)
{
    int tracks = MakeChannelNotes(size_t(run.channels), track_mask, notes, make);
    const auto playing =
        size_t(std::count_if(notes.begin(), notes.end(), [](const auto& list) { return !list.empty(); }));
    if (playing <= kMelodicChannels)
    {
        midi = detail::SeparateMidiChannels(run, notes);
        return tracks;
    }

    tracks = 0;
    for (std::vector<Note>& list : notes)
    {
        list = detail::WithoutFinalSilence(list);
        tracks += list.empty() ? 0 : 1;
    }

    midi = detail::SharedMidiChannels(run, notes);
    std::vector<std::vector<detail::TickState>> states;
    for (const std::vector<Note>& list : notes)
    {
        states.push_back(detail::TickStates(run, list));
    }

    for (size_t a = 0; a < notes.size(); a++)
    {
        for (size_t b = a + 1; b < notes.size(); b++)
        {
            const auto clash = midi[a] == midi[b] ? detail::Clash(run, states[a], states[b]) : decltype(Tick::time){};
            if (clash > 0)
            {
                char text[128];
                std::snprintf(text, sizeof text,
                              "channels %zu and %zu share a MIDI channel, and their notes clash for %.1f s", a + 1,
                              b + 1, double(clash) / run.rate);
                warnings.push_back(text);
            }
        }
    }

    return tracks;
}

// The MIDI file's bytes of `run` with `timing` (ModuleMidiBytes): a conductor track with the tempo map, then a track
// for each channel that plays notes, on the MIDI channel that `channels` gives it. A step of the notes is a tick. The
// levels follow `law`, and `levels` takes their tally by the MIDI file's tracks.
template <typename Tick, typename Note>
std::vector<uint8_t> TickMidiBytes(const std::string& title, const std::string& about, const TickRun<Tick>& run,
                                   const TickTiming& timing, const std::vector<std::vector<Note>>& notes,
                                   const std::vector<int>& channels, const LevelLaw& law, TrackLevels& levels)
{
    return ModuleMidiBytes(title, about, run.plan, timing, timing.ticks, timing.ticks, notes, channels, law, &levels);
}

} // namespace ntdlib::sequence_export::steps
