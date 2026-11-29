// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/krawall/convert.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

#include "convert_internal.h"
#include "convert_simulation.h"
#include "converted_notes.h"
#include "ntdlib/krawall/module.h"
#include "ntdlib/mapped_bytes.h"
#include "ntdlib/sequence_export/steps/module_bars.h"

namespace ntdlib::sequence_export::krawall
{
namespace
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
std::vector<TickState> TickStates(const Simulation& sim, const std::vector<Note>& notes)
{
    std::vector<TickState> states(sim.plan.end);
    for (const Note& n : notes)
    {
        for (const Sound& s : n.sounds)
        {
            TickState& state = states[s.tick];
            state.key = n.key;
            LevelsToControllers(s.left, s.right, state.pan, state.expression);
            state.bend = s.bend;
        }
    }

    return states;
}

// Returns whether two notes at a tick require settings that one MIDI channel can't give both: another pan, expression
// or bend, or the same key, whose note off would end both.
bool Clashes(const TickState& a, const TickState& b)
{
    return a.key == b.key || std::abs(a.pan - b.pan) > kSettingTolerance ||
           std::abs(a.expression - b.expression) > kSettingTolerance || std::fabs(a.bend - b.bend) > kBendTolerance;
}

// Returns the mixer's samples in which two channels' notes sound at once with settings that clash.
uint64_t Clash(const Simulation& sim, const std::vector<TickState>& a, const std::vector<TickState>& b)
{
    uint64_t total = 0;
    for (size_t i = 0; i < a.size(); i++)
    {
        if (a[i].key >= 0 && b[i].key >= 0 && Clashes(a[i], b[i]))
        {
            total += sim.ticks[i + 1].time - sim.ticks[i].time;
        }
    }

    return total;
}

// Returns the notes without the silence at their ends: the ticks from which the mixer contains both of a note's levels
// at
// 0. The game's output has nothing of the note then. On a shared MIDI channel, another track's expression would make
// the note sound again. A note whose levels stay 0 throughout goes.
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
            n.off = n.sounds[end].tick;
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
std::vector<int> SharedMidiChannels(const Simulation& sim, const std::vector<std::vector<Note>>& notes)
{
    std::vector<size_t> playing;
    std::vector<std::vector<TickState>> states;
    for (size_t c = 0; c < notes.size(); c++)
    {
        if (!notes[c].empty())
        {
            playing.push_back(c);
            states.push_back(TickStates(sim, notes[c]));
        }
    }

    const size_t count = playing.size();
    std::vector<std::vector<uint64_t>> clash(count, std::vector<uint64_t>(count));
    for (size_t a = 0; a < count; a++)
    {
        for (size_t b = a + 1; b < count; b++)
        {
            clash[a][b] = clash[b][a] = Clash(sim, states[a], states[b]);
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
        uint64_t least = UINT64_MAX;
        for (size_t a = 0; a < groups.size(); a++)
        {
            for (size_t b = a + 1; b < groups.size(); b++)
            {
                uint64_t added = 0;
                for (size_t x : groups[a])
                {
                    for (size_t y : groups[b])
                    {
                        added += clash[x][y];
                    }
                }
                if (added < least)
                {
                    best_a = a;
                    best_b = b;
                    least = added;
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
std::vector<int> SeparateMidiChannels(const Simulation& sim, const std::vector<std::vector<Note>>& notes)
{
    std::vector<int> midi(notes.size());
    if (notes.size() <= kMelodicChannels)
    {
        for (size_t c = 0; c < notes.size(); c++)
        {
            midi[c] = MelodicChannel(int(c));
        }

        return midi;
    }

    std::vector<uint64_t> length(notes.size());
    for (size_t c = 0; c < notes.size(); c++)
    {
        for (const Note& n : notes[c])
        {
            length[c] += sim.ticks[n.off].time - sim.ticks[n.on].time;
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

// The MIDI file's bytes: a conductor track with the tempo map, then a track for each channel that plays notes, on the
// MIDI channel that `channels` gives it. The levels follow `law`, and `levels` takes their tally by the MIDI file's
// tracks.
std::vector<uint8_t> MidiBytes(const std::string& title, const std::string& about, const Simulation& sim,
                               const Timing& timing, const std::vector<std::vector<Note>>& notes,
                               const std::vector<int>& channels, const LevelLaw& law, TrackLevels& levels)
{
    const Plan& plan = sim.plan;
    const uint32_t end = timing.ticks[plan.end];
    MidiFile midi(uint16_t(timing.meter.quarter_ticks));
    ntdlib::sequence_export::steps::WriteModuleConductor(midi.AddTrack(), title, about, timing, timing.ticks, plan);

    // The loop's start, from which each channel writes its settings again, unless the loop starts with the module.
    const uint32_t loop_start = plan.loops ? timing.ticks[plan.loop_start] : 0;

    std::size_t track = 0; // the MIDI file's last track
    for (size_t c = 0; c < notes.size(); c++)
    {
        const std::vector<Note>& list = notes[c];
        if (list.empty())
        {
            continue;
        }

        MidiTrack& mt = midi.AddTrack();
        ++track;
        const int ch = channels[c];
        mt.Name("Channel " + std::to_string(c + 1));
        mt.SetEnd(end);

        // The pitch bend range covers the largest bend of the channels on the MIDI channel. The ticks at which another
        // channel's note ends are those from which this channel's note sets its settings again.
        double widest = 0;
        bool shared = false;
        std::vector<char> other_ends(plan.end + 1, 0);
        for (size_t other = 0; other < notes.size(); other++)
        {
            if (channels[other] != ch || notes[other].empty())
            {
                continue;
            }

            shared = shared || other != c;
            for (const Note& n : notes[other])
            {
                other_ends[n.off] = other_ends[n.off] || other != c;
                for (const Sound& s : n.sounds)
                {
                    widest = std::max(widest, std::fabs(s.bend));
                }
            }
        }

        const int range = BendRangeFor(widest, kSmallBend);

        ChannelWriter writer(mt, ch, list[0].program, NumberedPreset(list[0].program), range, loop_start, shared, law);
        for (const Note& n : list)
        {
            const uint32_t on = timing.ticks[n.on];
            const uint32_t off = timing.ticks[n.off];
            if (on >= off)
            {
                continue;
            }

            writer.SetProgram(on, n.program, NumberedPreset(n.program));

            // Each tick's levels and bend.
            for (const Sound& s : n.sounds)
            {
                const uint32_t at = timing.ticks[s.tick];
                if (other_ends[s.tick])
                {
                    writer.SetSettingsAgain();
                }

                writer.SetLevels(at, s.left, s.right);
                writer.SetBend(at, s.bend);
            }

            writer.Note(on, off, n.key);
        }

        levels.Add(track, writer.Levels());
    }

    return midi.Encode();
}

// Plays a module as the conversion does: the model's ticks, the notes of each channel that the track mask picks, with
// their instruments in `instruments`, and each channel's MIDI channel. Returns false where the model played no tick.
// The report takes the warnings and the count of tracks.
bool PlayModule(const MakePlayer& make_player, MappedBytes image, const PlayerInfo& info, const ModuleSong& entry,
                const ConvertOptions& settings, InstrumentSet& instruments, Simulation& sim,
                std::vector<std::vector<Note>>& notes, std::vector<int>& midi, ConvertedPiece& report)
{
    // The marked loop starts at the module's second pass if its first plays unlike it as when the channels come back
    // to the loop with the pan or volume that its end left them.
    sim = Simulate(make_player, info, entry, settings.loops, LoopStart::kFirstPass);
    if (sim.plan.loops && !FirstPassRepeats(image, info, Simulate(make_player, info, entry, 2, LoopStart::kFirstPass)))
    {
        sim = Simulate(make_player, info, entry, settings.loops, LoopStart::kSecondPass);
    }

    report.warnings = sim.warnings;
    if (sim.ticks.empty())
    {
        return false;
    }

    // The notes of each channel chosen.
    notes.assign(size_t(sim.channels), {});
    for (int c = 0; c < sim.channels; c++)
    {
        if ((settings.track_mask >> c) & 1)
        {
            notes[size_t(c)] = MakeNotes(image, info, sim, c, instruments);
            report.tracks += notes[size_t(c)].empty() ? 0 : 1;
        }
    }

    // With more than 15 channels that play notes, channels share MIDI channels.
    const auto playing =
        size_t(std::count_if(notes.begin(), notes.end(), [](const auto& list) { return !list.empty(); }));
    if (playing <= kMelodicChannels)
    {
        midi = SeparateMidiChannels(sim, notes);
    }
    else
    {
        report.tracks = 0;
        for (std::vector<Note>& list : notes)
        {
            list = WithoutFinalSilence(list);
            report.tracks += list.empty() ? 0 : 1;
        }

        midi = SharedMidiChannels(sim, notes);
        std::vector<std::vector<TickState>> states;
        for (const std::vector<Note>& list : notes)
        {
            states.push_back(TickStates(sim, list));
        }

        for (size_t a = 0; a < notes.size(); a++)
        {
            for (size_t b = a + 1; b < notes.size(); b++)
            {
                const uint64_t clash = midi[a] == midi[b] ? Clash(sim, states[a], states[b]) : 0;
                if (clash > 0)
                {
                    char text[128];
                    std::snprintf(text, sizeof text,
                                  "channels %zu and %zu share a MIDI channel, and their notes clash for %.1f s", a + 1,
                                  b + 1, double(clash) / sim.mix_rate);
                    report.warnings.push_back(text);
                }
            }
        }
    }

    return true;
}

} // namespace

ConvertedPiece ConvertPiece(const MakePlayer& make_player, MappedBytes image, const PlayerInfo& info,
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
    const Timing timing = MakeTiming(sim);
    const double rate = sim.mix_rate;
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
        report.midi = MidiBytes(text->title, text->description, sim, timing, notes, midi, options.levels, levels);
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

ConvertedModule ConvertedNotes(const MakePlayer& make_player, MappedBytes image, const PlayerInfo& info,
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

    const Timing timing = MakeTiming(sim);
    const Plan& plan = sim.plan;
    out.valid = true;
    out.truncated = sim.truncated;
    out.ticks_per_quarter = uint32_t(timing.meter.quarter_ticks);
    out.end = timing.ticks[plan.end];
    out.seconds = double(sim.ticks[plan.end].time) / sim.mix_rate;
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
