// SPDX-License-Identifier: MIT

// The notes of a module's conversion: the notes that each channel plays in a model's run, the check whether the loop's
// first pass plays as the later ones do, and the runs that decide where the marked loop starts. The model reads the
// mixer's channels after each step of the run, a row or a tick of effects. The caller says what a step and a channel
// are.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "ntdlib/sequence_export/steps/pass_comparison.h"

namespace ntdlib::sequence_export::steps
{

// The cents by which a note's pitch can miss its key before its bend makes up the difference: more than the table of
// periods misses equal temperament by in the octaves that modules use.
constexpr double kModuleTuningCents = 3;

// The longest conversion of a module, in seconds.
constexpr uint64_t kModuleMaxSeconds = 60 * 60;

// A step of a note: how far its pitch is from the note's key, in semitones, and the levels of its sides.
struct ModuleSound
{
    size_t step = 0;
    double bend = 0;
    double left = 0;
    double right = 0;
};

// A note: a sample that a channel plays from the step that starts it until it stops, another starts or the module ends.
struct ModuleNote
{
    size_t on = 0; // in steps
    size_t off = 0;
    int key = 0;
    int program = 0;
    std::vector<ModuleSound> sounds;
};

// Returns the notes of one channel over `steps` steps. `voice_at(step)` returns a reference to the channel after the
// step: a record with the fields `playing`, `rate` (the rate in hertz at which it plays the sample's points), `left`
// and `right`. `started(voice, last)` returns true if `voice` starts a note where `last`, the channel after the step
// before, plays too. `start_note(voice, note)` sets the program of a note that starts and any field that `Note` adds,
// and returns the rate in hertz of the note's sample at the root key, `root_key`. `Note` derives from ModuleNote.
template <typename Note, typename VoiceAt, typename Started, typename StartNote>
std::vector<Note> MakeModuleNotes(size_t steps, int root_key, const VoiceAt& voice_at, const Started& started,
                                  const StartNote& start_note)
{
    std::vector<Note> notes;
    bool open = false;
    double start_rate = 0, tuning = 0;
    const size_t end = steps - 1;
    for (size_t i = 0; i <= end; i++)
    {
        const auto& v = voice_at(i);
        const auto* last = i > 0 ? &voice_at(i - 1) : nullptr;
        const bool starts = v.playing && (!last || !last->playing || started(v, *last));
        if (open && (!v.playing || starts || i == end))
        {
            notes.back().off = i;
            open = false;
        }

        if (i == end)
        {
            break;
        }

        // A note's key is the one nearest its pitch, and a pitch that misses it by more than the table of periods does
        // starts with a bend. A sample that starts at no pitch starts its note when it has one.
        if (v.playing && !open && v.rate > 0)
        {
            Note n;
            n.on = i;
            const double semitones = 12 * std::log2(v.rate / start_note(v, n));
            n.key = std::clamp(int(std::lround(root_key + semitones)), 0, 127);
            tuning = semitones - (n.key - root_key);
            if (std::fabs(tuning) * 100 < kModuleTuningCents)
            {
                tuning = 0;
            }

            start_rate = v.rate;
            notes.push_back(n);
            open = true;
        }

        // Each step of the note: its pitch, as a bend from its key, and its levels.
        if (open)
        {
            ModuleSound s;
            s.step = i;
            s.bend = notes.back().sounds.empty() ? tuning : notes.back().sounds.back().bend;
            if (v.rate > 0)
            {
                s.bend = tuning + 12 * std::log2(v.rate / start_rate);
            }

            s.left = v.left;
            s.right = v.right;
            notes.back().sounds.push_back(s);
        }
    }

    return notes;
}

// Returns true if the notes of a module's second pass through its loop start as those of its first do: on the same
// channels and at the same times from the pass's start, with the same program, key, bend and levels, in steps of the
// same length. The first pass starts at `start` and lasts `length`, in the units of `time_of(step)`, which gives the
// time of a step. `length_of(step)` gives the length of the step or of its row. `notes` contains the notes of each
// channel. A channel keeps settings, such as its pan, its volume or its slide, when the module comes back to its loop.
// The first pass can therefore play unlike the later ones.
template <typename Note, typename TimeOf, typename LengthOf>
bool PassesAlike(uint64_t start, uint64_t length, const std::vector<std::vector<Note>>& notes, const TimeOf& time_of,
                 const LengthOf& length_of)
{
    PassComparison passes(start, length);
    for (size_t c = 0; c < notes.size(); c++)
    {
        for (const Note& n : notes[c])
        {
            const ModuleSound& s = n.sounds.front();
            passes.Add(time_of(n.on), int(c), n.key,
                       {double(n.program), s.bend, s.left, s.right, double(length_of(n.on))});
        }
    }

    return passes.Alike();
}

// Returns the model's run of a module as a conversion takes it. `simulate(loops, start_pass)` returns a run with a
// `plan`. The first run plays `loops` passes of the loop from its first pass. If the module has a loop and
// `first_pass_repeats(run)` returns false for a run of two passes, the marked loop starts at the module's second pass
// instead: the module then plays its first pass before it.
template <typename Simulate, typename FirstPassRepeats>
auto SimulateModule(const Simulate& simulate, int loops, const FirstPassRepeats& first_pass_repeats)
{
    auto sim = simulate(loops, LoopStart::kFirstPass);
    if (sim.plan.loops && !first_pass_repeats(simulate(2, LoopStart::kFirstPass)))
    {
        sim = simulate(loops, LoopStart::kSecondPass);
    }

    return sim;
}

// Sets `notes` to the notes of each of `channels` channels: `make(channel)` for a channel whose bit in `track_mask` is
// set, and none for the others. Returns the count of tracks: the channels picked that play notes.
template <typename Note, typename Make>
int MakeChannelNotes(size_t channels, uint32_t track_mask, std::vector<std::vector<Note>>& notes, const Make& make)
{
    int tracks = 0;
    notes.assign(channels, {});
    for (size_t c = 0; c < channels; c++)
    {
        if ((track_mask >> c) & 1)
        {
            notes[c] = make(c);
            tracks += notes[c].empty() ? 0 : 1;
        }
    }

    return tracks;
}

} // namespace ntdlib::sequence_export::steps
