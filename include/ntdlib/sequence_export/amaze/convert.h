// SPDX-License-Identifier: MIT

// The conversion of the music of Amaze Entertainment's module player on the DS (ntdlib/amaze/) to MIDI and SoundFont
// files, for the DS's converters (ntdlib/sequence_export/ntr/archive_input.h). Each state in which the game starts a
// music number (ntdlib/amaze/starts.h) is a piece. A run of the game's code plays it (ntdlib/amaze/walk.h), and the
// conversion records the commands that the game sends to the sound driver in each of the player's ticks.
//
// - A MIDI tick is a tick of the player, at the player's average tick: kTickUnits / tempo video frames. The game ticks
//   on video frames. A tick whose average time falls between two frames therefore plays on the frame after it.
// - Each of the console's 16 hardware channels is a track. A channel's set-up and start begin a note, and its stop, a
//   new set-up or the end of a sample that plays once end it. The channel's timer gives the note's pitch, and its
//   volume, divider and pan give its sides' levels, where 128 is full scale. A pan is linear, as the console's mixer
//   pans.
// - Each sample that the set-ups play, with the set-up's format and loop, is a SoundFont preset. The samples decode as
//   the sound channels decode them, with the loop unrolled where it is short.
// - The console plays the samples without interpolation. The performance counts each note among its approximations: a
//   SoundFont synth interpolates in its way.
// - A piece gets no SFZ files.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "ntdlib/amaze/game.h"
#include "ntdlib/amaze/starts.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/sequence_export/conversion.h"
#include "ntdlib/sequence_export/performance_base.h"

namespace ntdlib::sequence_export::amaze
{

// A converted piece's performance: the length, the loop and the approximations, with the sample of each SoundFont
// preset, by its number in the sound data. Its tracks are empty.
struct Performance : PerformanceBase
{
    std::vector<int> presets;
};

// The files of a converted piece, its performance, and its statistics for the frame's report (frame.h). Its `sfz` has
// no files.
using Conversion = ConversionOf<Performance>;

// A piece: a state of a music number, the song that the number plays, and the piece's name, the number and the
// state's suffix, such as 10_SECTION1.
struct Piece
{
    ntdlib::amaze::PieceStart start;
    uint16_t song = 0;
    std::string name;
};

// The music of a cartridge image with the module player: the game's row, the image that a run boots
// (ntdlib::amaze::PlayImage), and the pieces in the order of their numbers.
struct Pieces
{
    ntdlib::amaze::Game game;
    std::vector<uint8_t> image;
    std::vector<Piece> pieces;
};

// Returns the music of `rom`, or nothing for an image of a game that has no row. An image whose music can't be read
// gives a line in `warnings`, and nothing.
std::optional<Pieces> FindPieces(const ntdlib::ntr::Rom& rom, std::vector<std::string>& warnings);

// The name of the piece of `start`: its number and its suffix.
std::string PieceName(const ntdlib::amaze::PieceStart& start);

// Converts piece `index` of `pieces`, the music of `rom`, and plays its loop `loops` times. `program` is the name that
// the files' comments give the program, such as "xyz2midi". Throws xsflib::FormatError for a piece that the game's code
// doesn't play, and NotConverted (frame.h) for one that plays no note.
Conversion ConvertPiece(const ntdlib::ntr::Rom& rom, const Pieces& pieces, std::size_t index, int loops,
                        const std::string& program);

} // namespace ntdlib::sequence_export::amaze
