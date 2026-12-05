// SPDX-License-Identifier: MIT

// The conversion of a piece of Krawall: the model's output to a MIDI file, and the instruments of a SoundFont. The
// model is the player with a console's mixer, which the caller makes.

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/player.h"
#include "ntdlib/sequence_export/krawall/soundfont.h"
#include "ntdlib/sequence_export/linear_pan.h"

namespace ntdlib::sequence_export::krawall
{

// Makes the model that plays `piece`: the player with a console's mixer, on the bytes and the settings that the
// conversion is given.
using MakePlayer = std::function<std::unique_ptr<ntdlib::krawall::Player>(const ntdlib::krawall::ModuleSong& piece)>;

// The settings of a piece's conversion.
struct ConvertOptions
{
    int loops = 2;                    // times a looping piece's loop is played
    uint32_t track_mask = 0xFFFFFFFF; // the channels to include: bit c for channel c
    LevelLaw levels; // the law of the channels' levels in CC10 and CC11, out of 128 for the sin/cos law
};

// The texts of a piece's MIDI file: the conductor track's name and the description.
struct PieceText
{
    std::string title;
    std::string description;
};

// What the conversion of a piece gives.
struct ConvertedPiece
{
    bool played = false;    // the model played a tick: the rest of the fields but `warnings` are set only then
    bool silent = false;    // no channel chosen plays a note
    double seconds = 0;     // the length, with the loop's passes
    double loop_start = -1; // seconds; -1 if the piece doesn't loop
    double loop_end = -1;
    int tracks = 0; // the channels chosen that play notes
    double bpm = 0;
    std::vector<std::string> warnings;
    std::vector<uint8_t> midi; // the MIDI file, where the piece played, isn't silent and the conversion has its texts

    // With the MIDI file and the linear law, the highest level of each of its tracks (ConversionOf::track_levels).
    std::vector<double> track_levels;
};

// Converts `piece`, with the model that `make_player` makes. Its samples are in `image`, the bytes that the player
// reads, as `info` describes them. The notes' instruments go into `instruments`. With `text`, the result contains the
// MIDI file. Without it, the conversion only works out the piece's length, loop and channels. The player's ticks fall
// on the mixer's samples rather than on frames.
ConvertedPiece ConvertPiece(const MakePlayer& make_player, xsflib::MappedBytes image,
                            const ntdlib::krawall::PlayerInfo& info, const ntdlib::krawall::ModuleSong& piece,
                            const ConvertOptions& options, InstrumentSet& instruments, const PieceText* text);

} // namespace ntdlib::sequence_export::krawall
