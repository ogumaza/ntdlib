// SPDX-License-Identifier: MIT

// The checks of a summed pan over every pair of pans, for the conversions of the drivers that add a region's pan to its
// track's pan (linear_pan.h, SummedPanZone), what each note-on of a performance plays, whether two conversions give
// the same files, and the checks of strikes whose key changes at the end of their tick.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <type_traits>
#include <utility>
#include <vector>

#include "seqlib/midi/performance.h"
#include "seqlib/sf2/units.h"
#include "xsflib/testing/check.h"

#include "ntdlib/sequence_export/linear_pan.h"

namespace ntdlib::testing
{

// What CheckSummedPans found over every pair of pans.
struct SummedPans
{
    bool zones = true;   // zone and controllers together give the sum's position and gain
    bool centred = true; // on a track at the centre, a zone keeps its region's position and gain against the centre
    bool also = true;    // the caller's check of each pair
    double loudest = 0.0;
};

// Checks the zone of each region's pan r and track's pan q from 0 to 127. `balance_of(r, q)` gives the zone's
// ZoneBalance. `position_of(p)` and `gain_of(p)` give the console's position and gain of a pan p, and
// `controller_of(q)` the track's CC10. The position of the zone and the position of CC10 add up to the position of the
// sum clamp(r + q - 64, 0, 127), and the gain of the zone times the gain of the track gives the gain of the sum. On a
// track at the centre, the comparison is bit for bit. `also(r, q, balance)` is the caller's check of each pair.
template <typename BalanceOf, typename PositionOf, typename GainOf, typename ControllerOf, typename Also>
SummedPans CheckSummedPans(const BalanceOf& balance_of, const PositionOf& position_of, const GainOf& gain_of,
                           const ControllerOf& controller_of, const Also& also)
{
    SummedPans found;
    for (int r = 0; r < 128; r++)
    {
        for (int q = 0; q < 128; q++)
        {
            const int sum = std::clamp(r + q - 64, 0, 127);

            const ntdlib::sequence_export::ZoneBalance balance = balance_of(r, q);

            const double position = balance.position + seqlib::sf2::Cc10Position(controller_of(q));
            found.zones = found.zones && std::abs(position - position_of(sum)) < 1e-12 &&
                          std::abs(balance.gain * gain_of(q) - gain_of(sum)) < 1e-12;
            found.also = found.also && also(r, q, balance);
            found.loudest = std::max(found.loudest, balance.gain);
            if (q == 64)
            {
                found.centred =
                    found.centred && balance.position == position_of(r) && balance.gain == gain_of(r) / gain_of(64);
            }
        }
    }

    return found;
}

// The key of the preset that each note-on of `perf` plays, and the value of CC10 on its part there (-1 for none), by
// MIDI track in the order of the events. The preset is the one that the last preset event of the part selected.
template <typename Performance>
auto NoteStands(const Performance& perf)
{
    using Key = std::decay_t<decltype(perf.presets.front())>;
    using seqlib::midi::EventKind;
    std::vector<std::pair<Key, int>> stands;
    for (const std::vector<seqlib::midi::TrackEvent>& events : perf.tracks)
    {
        std::map<uint8_t, uint32_t> presets;
        std::map<uint8_t, int> pans;
        for (const seqlib::midi::TrackEvent& e : events)
        {
            if (e.kind == EventKind::kPreset)
            {
                presets[e.part] = e.preset;
            }
            else if (e.kind == EventKind::kPan)
            {
                pans[e.part] = e.value;
            }
            else if (e.kind == EventKind::kNoteOn)
            {
                stands.emplace_back(perf.presets.at(presets.at(e.part)), pans.contains(e.part) ? pans[e.part] : -1);
            }
        }
    }

    return stands;
}

// Whether the conversions `a` and `b` give the same MIDI file, SoundFont and SFZ files.
template <typename Conversion>
bool SameFiles(const Conversion& a, const Conversion& b)
{
    bool sfz = a.sfz.files.size() == b.sfz.files.size();
    for (std::size_t i = 0; sfz && i < a.sfz.files.size(); i++)
    {
        sfz = a.sfz.files[i].text == b.sfz.files[i].text;
    }

    return a.midi == b.midi && a.sf2 == b.sf2 && sfz;
}

// Whether the conversions `a` and `b` give the same presets, the same keys of each preset and the same files.
template <typename Conversion>
bool SamePresetsAndFiles(const Conversion& a, const Conversion& b)
{
    return a.performance.presets == b.performance.presets && a.performance.preset_keys == b.performance.preset_keys &&
           SameFiles(a, b);
}

// Checks the conversions of strikes whose key changes at the end of their tick against the same sequences with the pan
// before the note (SamePresetsAndFiles): `left_preset`, in which another note still plays the preset of the first key
// of a strike, and `loop`, a loop that plays a note with a pan after it in each pass.
template <typename Conversion>
void CheckAgainstPanFirst(const Conversion& left_preset, const Conversion& left_preset_pan_first,
                          const Conversion& loop, const Conversion& loop_pan_first)
{
    xsflib::testing::Check(SamePresetsAndFiles(left_preset, left_preset_pan_first),
                           "a left preset that another note plays: the presets, keys and files of the pan first");
    xsflib::testing::Check(loop.performance.loop.has_value() && SamePresetsAndFiles(loop, loop_pan_first),
                           "a loop of a note with a pan after it: the presets, keys and files of the pan first");
}

} // namespace ntdlib::testing
