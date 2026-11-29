// SPDX-License-Identifier: MIT

// The steps that the performances of several drivers' conversions share: the stretch that runs a command, and a
// track's preset and note events.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "ntdlib/sequence_export/performance.h"

namespace ntdlib::sequence_export::steps
{

// The stretch of `stretches` that runs the command at `offset` by `tick`: the last that began by then and contains it,
// or 0 when none does.
inline uint32_t StretchOf(const std::vector<ntdlib::sequence_export::Stretch>& stretches, uint32_t offset,
                          uint32_t tick)
{
    for (size_t i = stretches.size(); i-- > 0;)
    {
        const ntdlib::sequence_export::Stretch& s = stretches[i];
        if (s.tick <= tick && s.first <= offset && offset <= s.last)
        {
            return uint32_t(i);
        }
    }

    return 0;
}

// Adds a change to preset `preset` at `tick` to a track's `events`, unless the track's preset, `current`, is that one
// already. Sets `current`.
inline void AddPresetEvent(std::vector<ntdlib::sequence_export::TrackEvent>& events, std::optional<uint32_t>& current,
                           uint32_t tick, uint32_t preset)
{
    if (current == preset)
    {
        return;
    }

    current = preset;
    ntdlib::sequence_export::TrackEvent event;
    event.tick = tick;
    event.kind = ntdlib::sequence_export::EventKind::kPreset;
    event.preset = preset;
    events.push_back(event);
}

// Adds a note's start, `on`, to a track's `events`, and its end at `off_tick`: a copy of `on` with a velocity of 0.
inline void AddNoteEvents(std::vector<ntdlib::sequence_export::TrackEvent>& events,
                          const ntdlib::sequence_export::TrackEvent& on, uint32_t off_tick)
{
    events.push_back(on);

    ntdlib::sequence_export::TrackEvent off = on;
    off.tick = off_tick;
    off.kind = ntdlib::sequence_export::EventKind::kNoteOff;
    off.value = 0;
    events.push_back(off);
}

// Puts each track's events of `tracks` in the order of their ticks. Events in one tick keep their order.
template <typename Tracks>
void SortTrackEvents(Tracks& tracks)
{
    for (std::vector<ntdlib::sequence_export::TrackEvent>& events : tracks)
    {
        std::stable_sort(events.begin(), events.end(),
                         [](const ntdlib::sequence_export::TrackEvent& a, const ntdlib::sequence_export::TrackEvent& b)
                         { return a.tick < b.tick; });
    }
}

} // namespace ntdlib::sequence_export::steps
