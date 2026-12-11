// SPDX-License-Identifier: MIT

// The writer of a channel's track that the conversions of several drivers share, with the MIDI channels, the pitch bend
// ranges and the presets' banks and programs that it uses.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "seqlib/midi/builder.h"

#include "ntdlib/sequence_export/linear_pan.h"

namespace ntdlib::sequence_export::steps
{

// A preset's bank and program.
struct BankProgram
{
    int bank = 0;
    int program = 0;
};

// The MIDI channel that General MIDI players keep for drums.
constexpr int kDrumChannel = 9;

// The MIDI channels other than the drum channel.
constexpr size_t kMelodicChannels = 15;

// Returns channel `n` of the MIDI channels other than the drum channel, from 0: channels 0-8, and then 10 on.
constexpr int MelodicChannel(int n)
{
    return n < kDrumChannel ? n : n + 1;
}

// The widest pitch bend range that a track gets, in semitones.
constexpr int kMaxBendRange = 96;

// The widest bend that a track can leave out, in semitones: half a cent.
constexpr double kSmallBend = 0.005;

// Returns the pitch bend range that covers a track's bends of up to `widest` semitones either way: at least 2 semitones
// and at most kMaxBendRange. It's 0 when no bend is wider than `smallest`. The track then writes no bends.
inline int BendRangeFor(double widest, double smallest)
{
    return widest > smallest ? std::clamp(int(std::ceil(widest - 1e-9)), 2, kMaxBendRange) : 0;
}

// Returns the pitch bend value for `bend` semitones with a bend range of `range` (seqlib::midi::PitchWheelValue).
inline int BendValue(double bend, int range)
{
    return seqlib::midi::PitchWheelValue(bend / range);
}

// Returns the gain in centibels at which a SoundFont player plays the levels of ChannelWriter::SetLevels() by the
// sin/cos law, against a driver that plays a side at its level / 128 of the sample: -29.42 cB. The player plays a side
// at level / 128 / seqlib::midi::kLoudestCentred of the sample. A target that plays the files at the driver's level
// takes the gain off. The linear law of the default LevelLaw plays the levels at half the driver's: -60.21 cB.
inline double ReferenceGain()
{
    return -200 * std::log10(seqlib::midi::kLoudestCentred);
}

// Returns the bank and program of the preset numbered `number`. Each bank has 128 presets.
constexpr BankProgram NumberedPreset(int number)
{
    return {number / 128, number % 128};
}

// Writes a channel's track for a driver whose notes give their program, and their levels and bend frame by frame. The
// track starts with the first note's program, full volume, the centre pan, no expression, the channel's reverb send,
// no chorus, and, with a bend range, no bend. After that, the writer writes each setting where it changes. A player
// that jumps back to the loop's start keeps the settings that the loop's end left. The writer writes each setting again
// from the first tick that it reaches at or after the loop's start. SetProgram(), SetLevels() and SetBend() call
// Reach() with their tick first.
//
// Tracks can share a MIDI channel. Their settings then act on each other's notes. A writer for such a track starts
// with the settings that the tracks share alone: the volume, reverb, chorus and bend range. It writes the program, pan,
// expression and bend again for each note. The writer writes the levels by a LevelLaw, and keeps their tally: the
// highest level, and how many levels the linear law plays at full scale.
class ChannelWriter
{
public:
    // Starts `track` on MIDI channel `channel` with program `program`. `preset` is the bank and program number that the
    // program plays. `range` is the bend range in semitones, or 0 for a track without bends. `loop_start` is the tick
    // of the loop's start, or 0 if the song doesn't loop or loops from its start. `shared` is set if other tracks use
    // the MIDI channel too. They have to have the same bend range and reverb send. `law` is the law of the levels.
    // `reverb` is the channel's CC91 for the whole track.
    ChannelWriter(seqlib::midi::TrackBuilder& track, int channel, int program, BankProgram preset, int range,
                  uint32_t loop_start, bool shared = false, const LevelLaw& law = {}, int reverb = 0);

    // Reaches tick `at`. On the first call at or after the loop's start, the writer clears its record of the settings.
    void Reach(uint32_t at);

    // Changes to program `program` at tick `at` if it's another program. `preset` is the bank and program number that
    // the program plays. The bank select comes first if the bank changes too.
    void SetProgram(uint32_t at, int program, BankProgram preset);

    // Sets the pan and expression at tick `at` to those that the levels `left` and `right` give by the writer's law.
    void SetLevels(uint32_t at, double left, double right);

    // Sets the bend at tick `at` to `semitones` if the track has a bend range.
    void SetBend(uint32_t at, double semitones);

    // Clears the record of the pan, expression and bend. The writer then sets them again. A track on a shared MIDI
    // channel calls this where another track's note ends: that note's settings stay in force until then.
    void SetSettingsAgain();

    // Writes a note on `key` at full velocity from tick `on` to tick `off`. The expression gives the note's loudness.
    // For a shared MIDI channel, the writer then clears its record of the settings.
    void Note(uint32_t on, uint32_t off, int key);

    // Returns the tally of the levels of the SetLevels() calls (LevelsToControllers).
    const LevelTally& Levels() const;

private:
    seqlib::midi::TrackBuilder& track_;
    int channel_;
    int range_;
    uint32_t loop_start_;
    bool shared_;
    bool before_loop_;
    int program_; // -1 from the loop's start to the next SetProgram()
    int bank_;    // the bank of `program_`'s preset
    int pan_ = 64;
    int expression_ = 0;
    int bend_ = 8192;
    LevelLaw law_;
    LevelTally levels_;
};

} // namespace ntdlib::sequence_export::steps
