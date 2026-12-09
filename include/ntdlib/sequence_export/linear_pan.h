// SPDX-License-Identifier: MIT

// The pan of a mixer that pans linearly, as the DS's sound unit does, in the terms of SoundFont's and SFZ's players.
//
// At a pan of p, from 0 to 127 with 64 at the centre, the left side plays at (128 - p) / 128 and the right at p / 128.
// A pan of 127 plays the right side at 128/128. SoundFont and SFZ players pan by the sin/cos law. PanPosition gives
// the pan, from -1 for full left to 1 for full right, at which that law gives the two sides the mixer's balance.
// PanGain gives the mixer's level of both sides together, against that law's level. Off the sides, the mixer plays
// quieter: at the centre, 0.707 times as loud. PanController gives CC10's value for the pan's position.
// SidesPanPosition, SidesPanGain and SidesPanController give the same for any level of each side, such as the levels
// that a table of a console's pans gives.
//
// A console that adds a region's pan to its track's pan plays a note at the position and the level of the sum. CC10
// and CC11 contain the position and the level of the track's pan. The note's zone contains the rest of the sum
// (SummedPanZone): the position that, added to the position of CC10, gives the position of the sum, and the level of
// the sum against the level of CC11. A note at the centre then plays at 0.707. On a track at the centre, a zone
// contains the position of its region's pan and the level of that pan against the level at the centre. A zone for
// another track pan belongs to a preset for that pan. A note's preset takes the pan that the strike's tick leaves: the
// drivers copy the track's pan to the voice once the tick's commands have run, and the pan that CC10 contains at the
// note-on is that pan too. Where the sum moves under a held note that its zone keeps, such as under a pan LFO, CC10 and
// CC11 can give the rest of the moving sum against the zone (ControllersOfSum).
//
// Files for a mixer that pans linearly by itself keep the pans as they are. CC10 contains the pan. The pan generator of
// a zone contains the position that a CC10 of the same value gives (LinearPanPosition). Neither contains a level of the
// pan. A driver that gives a voice a level on each side, rather than a pan, writes the levels by a LevelLaw.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <numbers>
#include <string>
#include <vector>

#include "seqlib/midi/builder.h"
#include "seqlib/sf2/units.h"

namespace ntdlib::sequence_export
{

// The pan, from -1 for full left to 1 for full right, at which the sin/cos law gives two sides the balance of the
// levels `left` and `right`.
inline double SidesPanPosition(double left, double right)
{
    return 4.0 / std::numbers::pi * std::atan2(right, left) - 1.0;
}

// The level of the two sides together at the levels `left` and `right`, against the sin/cos law's level. `full` is the
// level of one side at full scale.
inline double SidesPanGain(double left, double right, double full)
{
    return std::hypot(left, right) / full;
}

// The value of CC10 whose position (seqlib's Cc10Position) is nearest `position`, from -1 for full left to 1 for full
// right, limited to 0 to 127.
inline uint8_t PositionController(double position)
{
    return static_cast<uint8_t>(std::clamp<long>(std::lround(64.0 + 64.0 * position), 0, 127));
}

// CC10's value for the position of the levels `left` and `right` (SidesPanPosition).
inline uint8_t SidesPanController(double left, double right)
{
    return PositionController(SidesPanPosition(left, right));
}

// The level of the right side at a pan of `pan`, out of 128.
inline int LinearRightLevel(int pan)
{
    return pan >= 127 ? 128 : std::clamp(pan, 0, 127);
}

inline double PanPosition(int pan)
{
    const int right = LinearRightLevel(pan);
    return SidesPanPosition(128 - right, right);
}

inline uint8_t PanController(int pan)
{
    const int right = LinearRightLevel(pan);
    return SidesPanController(128 - right, right);
}

// The position, from -1 for full left to 1 for full right, that CC10 gives a value of `pan` by MIDI's RP-036: 0 and 1
// at full left, 64 at the centre, and an even step of 1/63 between 1 and 127.
inline double LinearPanPosition(int pan)
{
    return (std::clamp(pan, 1, 127) - 64) / 63.0;
}

inline double PanGain(int pan)
{
    const int right = LinearRightLevel(pan);
    return SidesPanGain(128 - right, right, 128.0);
}

// A zone's part of a summed pan (SummedPanZone): its position, from -1 for full left to 1 for full right, and its gain
// in amplitude. The position can pass ±1. seqlib's ToZonePan writes it beyond the pan generator's range.
struct ZoneBalance
{
    double position = 0.0;
    double gain = 1.0;
};

// The zone of a note that the console plays at the position `sum_position` and the gain `sum_gain` of a summed pan,
// on a channel whose CC10 contains `controller` and whose CC11 contains the gain `controller_gain` of the track's pan.
// The position of the zone and the position of CC10 (seqlib's Cc10Position) add up to `sum_position`. The gain of the
// zone times the gain of CC11 gives `sum_gain`. The gains come from the console's pan law, such as PanGain: the
// function takes values, not a law.
inline ZoneBalance SummedPanZone(double sum_position, double sum_gain, int controller, double controller_gain)
{
    return {sum_position - seqlib::sf2::Cc10Position(controller), sum_gain / controller_gain};
}

// The controllers that give the rest of a summed pan beside a zone (ControllersOfSum): the value of CC10, and the gain
// in amplitude that CC11 contains. CC11 takes the square root of the gain, as it does for PanGain.
struct SumControllers
{
    uint8_t controller = 64;
    double gain = 1.0;
};

// The value of CC10 and the gain for CC11 of a note whose zone contains `zone`, while the console plays the sum at
// another pan than the zone: at the position `sum_position` and the gain `sum_gain`, such as under a pan LFO. The
// position of CC10 is the position of the sum less the position of the zone (PositionController), and the gain is the
// gain of the sum over the gain of the zone. The inverse of SummedPanZone. CC10 stops at its ends: a sum further than
// -1 or 63/64 from the zone plays at the nearest end.
inline SumControllers ControllersOfSum(double sum_position, double sum_gain, const ZoneBalance& zone)
{
    return {PositionController(sum_position - zone.position), sum_gain / zone.gain};
}

// The widest step of the track's pan in a preset's key (KeyTrackPan). Every key then takes the centre.
inline constexpr int kWidestPanStep = 128;

// The pan of a preset's key for a track's pan `pan`, from 0 to 127 with 64 at the centre, at the step `step`: the
// multiple of the step from the centre that is nearest, ties away from the centre, clamped to 0 to 127. A track at 127
// then keeps 127 at every step below kWidestPanStep. A step of 1 or less keeps the pan, and kWidestPanStep or more
// gives the centre. A preset for each track pan at a strike can pass the SoundFont's limits, and a wider step gives
// fewer presets (SettlePanStep).
inline int KeyTrackPan(int pan, int step)
{
    if (step <= 1)
    {
        return pan;
    }
    if (step >= kWidestPanStep)
    {
        return 64;
    }

    const int offset = pan - 64;
    const int steps = (std::abs(offset) + step / 2) / step;

    return std::clamp(64 + (offset < 0 ? -steps : steps) * step, 0, 127);
}

// The attenuation in centibels that every zone of a SoundFont takes: 30.1 cB, the gain of a side against the centre. A
// zone panned fully to one side then plays at full level. A SoundFont zone can't amplify its sample, and a zone's pan
// raises its level by up to that gain. One reference for every SoundFont keeps the balance between the files of a game,
// whatever pans their zones have. The SoundFonts then play 3.0 dB under the game.
inline double PanCut()
{
    return 200.0 * std::log10(PanGain(0) / PanGain(64));
}

// How a conversion writes a voice's levels on the left and the right in CC10 and CC11. By default, by the sin/cos law
// of SoundFont's and SFZ's players (seqlib::midi::LevelsToControllers). With `linear`, for a mixer that pans linearly
// by itself, such as the DS's sound unit (LinearLevelsToControllers). `full` is then the sum of the two levels that the
// mixer plays at its full volume. One channel of such a mixer plays both sides together at full scale at most, and a
// driver can play each side at full scale. With `full` at one side's full scale, a voice plays at the driver's level,
// but a voice that one channel can't play stops at the full volume. With `full` at the most that the driver's two
// levels add up to, no voice passes the full volume, and each voice plays at half the driver's level. Two channels
// that play the voice together then give the driver's level. Either way, the voices keep the driver's balance. The
// default suits levels of up to 128 a side.
struct LevelLaw
{
    bool linear = false;
    double full = 256;
};

// The pan p = 128 × right / (left + right), at most 127, at which a mixer that pans linearly plays the levels `left`
// and `right` in their balance. A level below 0 counts as 0. Two levels of 0 give the centre, 64.
inline int LinearPan(double left, double right)
{
    const double sum = std::max(left, 0.0) + std::max(right, 0.0);
    if (sum <= 0)
    {
        return 64;
    }

    return std::clamp(static_cast<int>(std::lround(128 * std::max(right, 0.0) / sum)), 0, 127);
}

// Sets CC10 and CC11 for the levels `left` and `right` of a voice, for a mixer that pans linearly. CC10 contains the
// pan of LinearPan. CC11 contains the sum of the levels against `full` by the square law of CC11:
// 127 × √((left + right) / full). The mixer then plays the left side at left / full of the sample, and the right at
// right / full, at CC7 = 127 and full velocity. Returns the voice's level: (left + right) / full, or 0 when both levels
// are 0. Where the level is above 1, the voice can't play at its levels: CC11 is 127. When both levels are 0, only CC11
// changes.
inline double LinearLevelsToControllers(double left, double right, double full, int& cc10, int& cc11)
{
    const double sum = std::max(left, 0.0) + std::max(right, 0.0);
    if (sum <= 0)
    {
        cc11 = 0;
        return 0;
    }

    const double level = sum / full;
    cc10 = LinearPan(left, right);
    cc11 = std::clamp(static_cast<int>(std::lround(127 * std::sqrt(std::min(level, 1.0)))), 0, 127);

    return level;
}

// Sets CC10 and CC11 for the levels `left` and `right` of a voice by `law`, with the levels out of 128 for the sin/cos
// law. Returns the level that LinearLevelsToControllers returns under the linear law, and 0 under the sin/cos law.
inline double LevelsToControllers(double left, double right, const LevelLaw& law, int& cc10, int& cc11)
{
    if (law.linear)
    {
        return LinearLevelsToControllers(left, right, law.full, cc10, cc11);
    }

    seqlib::midi::LevelsToControllers(left, right, cc10, cc11);

    return 0;
}

// The levels that a conversion writes by a LevelLaw on a MIDI track, or on several: the highest level that
// LevelsToControllers returned, and how many of the levels the linear law played at full scale (a level above 1).
struct LevelTally
{
    double highest = 0;
    int full = 0;

    void Add(double level)
    {
        highest = std::max(highest, level);
        full += level > 1 ? 1 : 0;
    }

    void Add(const LevelTally& tally)
    {
        highest = std::max(highest, tally.highest);
        full += tally.full;
    }
};

// The levels of a conversion's MIDI file: the highest level of each track, by the track's place in the file, the
// conductor track's 0 included, and how many levels the linear law played at full scale. ConversionOf::track_levels
// takes `highest`.
struct TrackLevels
{
    std::vector<double> highest;
    int full = 0;

    // Adds `tally`, the levels of the MIDI file's track `track`.
    void Add(std::size_t track, const LevelTally& tally)
    {
        if (highest.size() <= track)
        {
            highest.resize(track + 1, 0.0);
        }

        highest[track] = std::max(highest[track], tally.highest);
        full += tally.full;
    }
};

// The warning of a conversion whose `count` levels the linear law played at full scale (LinearLevelsToControllers).
inline std::string FullLevelsWarning(int count)
{
    const bool one = count == 1;

    return std::to_string(count) + (one ? " level is" : " levels are") +
           " louder than one channel of a mixer that pans linearly can play, and " + (one ? "plays" : "play") +
           " at full scale";
}

// Whether `warning` is a warning of FullLevelsWarning.
inline bool IsFullLevelsWarning(const std::string& warning)
{
    return warning.find(" louder than one channel of a mixer that pans linearly can play, and ") != std::string::npos;
}

} // namespace ntdlib::sequence_export
