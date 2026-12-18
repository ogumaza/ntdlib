// SPDX-License-Identifier: MIT

// The states in which the game starts each music number: the player volume, and the section of the song that the
// level manager starts from. A rip makes a piece of each state, and a conversion converts the same states.
//
// The game starts music in two ways. A level's music comes from the level manager, which reads the level table and
// fades player 0 to the music option's level. Other scenes call play directly, and the song plays at full level
// (kFullVolume). starts.cpp gives the rule and its evidence.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "ntdlib/amaze/game.h"
#include "ntdlib/amaze/sound_data.h"
#include "ntdlib/ntr/code.h"

namespace ntdlib::amaze
{

// A state of a music number: what the stub's words are set to (run.h), and the suffix of the name of the piece that
// plays it. The first state of a number has no suffix.
struct PieceStart
{
    friend bool operator==(const PieceStart&, const PieceStart&) = default;

    uint32_t number = 0;
    uint32_t section = kTableSection;
    uint32_t level = kFullVolume;
    std::string suffix;
    uint8_t flags = 0; // the number's flags in the music table (kLoopFlag, kEndAtMarker)
};

// The music numbers of the game's direct calls of play, one for each call, in the order of the calls in the code.
std::span<const uint8_t> DirectStarts();

// The song of music number `number` in the music table of `game`, whose ARM9 binary decompressed is `arm9`. Throws
// xsflib::FormatError when the table is outside the binary.
uint16_t SongOf(const Game& game, const ntr::LoadedCode& arm9, uint32_t number);

// The states of every music number of `game`, by number, each number's first state first. `arm9` is the ARM9 binary
// decompressed, and `sound_data` the game's SoundData.rom. Throws xsflib::FormatError when a table is outside the
// binary, or when the music table names a song that the sound data doesn't have.
std::vector<PieceStart> StartsOf(const Game& game, const ntr::LoadedCode& arm9, const SoundData& sound_data);

} // namespace ntdlib::amaze
