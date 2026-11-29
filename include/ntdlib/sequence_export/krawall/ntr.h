// SPDX-License-Identifier: MIT

// The conversion of the music of a DS game with Krawall (ntdlib/krawall/ntr.h) to MIDI and SoundFont files, for the
// DS's converters (ntdlib/sequence_export/ntr/archive_input.h). Each of the game's music files is a piece that plays in
// loop mode. Krawall's conversion (convert.h) plays it on the model of the player with the DS's mixer (NtrPlayer), as
// the game's loaders place it (DefaultNtrLayout()).
//
// - The levels and the pans are the mixer's: each side's volume comes from the channel's volume, the master volumes and
//   the channel's linear pan. A side's level is half its volume, where 128 is full scale.
// - The times and the pitches follow the rate at which the DS plays the mix, kNtrOutputRate. A sample's C-4 plays at
//   its rate at that output rate.
// - The mixer interpolates the notes in the game's quality mode. The performance counts each note's interpolation
//   among its approximations: a SoundFont synth interpolates in its way.
// - A piece gets no SFZ files.

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "ntdlib/krawall/ntr.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/sequence_export/conversion.h"
#include "ntdlib/sequence_export/krawall/performance.h"

namespace ntdlib::sequence_export::krawall
{

// A converted music file's performance: PerformPiece()'s, with the sample of each SoundFont preset, by its number in
// the game's table.
struct NtrPerformance : Performance
{
    std::vector<int> presets;
};

// The files of a converted music file, its performance, and its statistics for the frame's report (frame.h). Its `sfz`
// has no files.
using NtrConversion = ntdlib::sequence_export::ConversionOf<NtrPerformance>;

// The music of a cartridge image of a game with Krawall: the game's row, the places of its samples, and its music
// files in their order (FindNtrMusicFiles()).
struct NtrPieces
{
    ntdlib::krawall::NtrGame game;
    ntdlib::krawall::NtrLayout layout;
    std::vector<ntdlib::krawall::NtrMusicFile> files;
};

// Returns the music of `rom`, or nothing for an image of a game that has no row. A layout that can't be made gives a
// line in `warnings`, and nothing.
std::optional<NtrPieces> FindNtrPieces(const ntdlib::ntr::Rom& rom, std::vector<std::string>& warnings);

// Converts music file `index` of `pieces`, the music of `rom`, and plays its loop `loops` times. `program` is the name
// that the files' comments give the program, such as "xyz2midi". Throws xsflib::FormatError for a music file that the
// model can't read or play, and NotConverted (frame.h) for a piece that plays no note.
NtrConversion ConvertNtrPiece(const ntdlib::ntr::Rom& rom, const NtrPieces& pieces, std::size_t index, int loops,
                              const std::string& program);

} // namespace ntdlib::sequence_export::krawall
