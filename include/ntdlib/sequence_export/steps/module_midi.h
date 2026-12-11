// SPDX-License-Identifier: MIT

// The MIDI file of a module's conversion: the conductor track, then a track for each channel that plays notes.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "seqlib/midi/builder.h"
#include "seqlib/midi/performance.h"

#include "ntdlib/sequence_export/linear_pan.h"
#include "ntdlib/sequence_export/steps/channel_writer.h"
#include "ntdlib/sequence_export/steps/module_bars.h"
#include "ntdlib/sequence_export/steps/module_loop.h"
#include "ntdlib/sequence_export/steps/module_notes.h"

namespace ntdlib::sequence_export::steps
{

// The reverb of a module's MIDI file: the CC91 of each channel, by the channel's place in the notes, and the reverb
// times of the conductor track (seqlib's TrackBuilder::ReverbTimes). A channel past the list of sends sends 0.
struct ModuleReverb
{
    std::vector<int> sends;
    std::vector<seqlib::midi::Performance::ReverbTime> times;
};

// The MIDI file's bytes: a conductor track with the tempo map of `timing` and the loop of `plan`, then a track for each
// channel that plays notes, on the MIDI channel that `channels` gives it. `plan_ticks` gives the MIDI tick of each row
// or tick that the plan counts, and `step_ticks` that of each step that the notes count. `Timing` has the fields
// `meter`, `bars` and `tempos` (WriteModuleConductor), and `Note` derives from ModuleNote. Channels can share a MIDI
// channel. The bend range then covers the largest bend of the channels on it, and a note writes its settings again
// from the end of another channel's note. The levels follow `law`, and `levels`, unless it's null, takes their tally by
// the MIDI file's tracks. `reverb` gives the channels' reverb sends and the file's reverb times. Channels on one MIDI
// channel have to have the same send.
template <typename Timing, typename Note>
std::vector<uint8_t> ModuleMidiBytes(const std::string& title, const std::string& about, const ModulePlan& plan,
                                     const Timing& timing, const std::vector<uint32_t>& plan_ticks,
                                     const std::vector<uint32_t>& step_ticks,
                                     const std::vector<std::vector<Note>>& notes, const std::vector<int>& channels,
                                     const LevelLaw& law, TrackLevels* levels, const ModuleReverb& reverb = {})
{
    const uint32_t end = plan_ticks[plan.end];
    seqlib::midi::FileBuilder midi(uint16_t(timing.meter.quarter_ticks));
    WriteModuleConductor(midi.AddTrack(), title, about, timing, plan_ticks, plan, reverb.times);

    // The loop's start, from which each channel writes its settings again, unless the loop starts with the module.
    const uint32_t loop_start = plan.loops ? plan_ticks[plan.loop_start] : 0;

    std::size_t track = 0; // the MIDI file's last track
    for (size_t c = 0; c < notes.size(); c++)
    {
        const std::vector<Note>& list = notes[c];
        if (list.empty())
        {
            continue;
        }

        seqlib::midi::TrackBuilder& mt = midi.AddTrack();
        ++track;
        const int ch = channels[c];
        mt.Name("Channel " + std::to_string(c + 1));
        mt.SetEnd(end);

        // The pitch bend range covers the largest bend of the channels on the MIDI channel. The steps at which another
        // channel's note ends are those from which this channel's note sets its settings again.
        double widest = 0;
        bool shared = false;
        std::vector<char> other_ends(step_ticks.size(), 0);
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
                for (const ModuleSound& s : n.sounds)
                {
                    widest = std::max(widest, std::fabs(s.bend));
                }
            }
        }

        const int range = BendRangeFor(widest, kSmallBend);

        const int send = c < reverb.sends.size() ? reverb.sends[c] : 0;
        ChannelWriter writer(mt, ch, list[0].program, NumberedPreset(list[0].program), range, loop_start, shared, law,
                             send);
        for (const Note& n : list)
        {
            const uint32_t on = step_ticks[n.on];
            const uint32_t off = step_ticks[n.off];
            if (on >= off)
            {
                continue;
            }

            writer.SetProgram(on, n.program, NumberedPreset(n.program));

            // Each step's levels and bend.
            for (const ModuleSound& s : n.sounds)
            {
                const uint32_t at = step_ticks[s.step];
                if (other_ends[s.step])
                {
                    writer.SetSettingsAgain();
                }

                writer.SetLevels(at, s.left, s.right);
                writer.SetBend(at, s.bend);
            }

            writer.Note(on, off, n.key);
        }

        if (levels)
        {
            levels->Add(track, writer.Levels());
        }
    }

    return midi.Encode();
}

} // namespace ntdlib::sequence_export::steps
