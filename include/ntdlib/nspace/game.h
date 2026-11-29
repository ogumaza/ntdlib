// SPDX-License-Identifier: MIT

// The routines of n-Space's music system in the games read, by game code. The player's state is a block of main memory
// that the callback reads (`state`). Tony Hawk's Motion keeps its queue of commands and the hash of the song that plays
// in a second block (0x021418E0).
//
// - PlaySong(hash, fade-out time, start at the loop ref, drop the queued commands) finds the song by its hash. Tony
//   Hawk's Motion's PlaySong takes only the first three. Nothing happens when the song plays already. Otherwise it
//   queues a fade-out of the song that plays and the start of the new one. The fade-out time counts microseconds:
//   500,000 and 2,000,000 in the calls read.
// - The command runner runs the queued commands. The game calls it each frame with the time since the last call, in
//   the unit of the fade-out time: the runner takes it off a waiting command's time (Tony Hawk's Motion at 0x0208C3DC),
//   and a fade divides its time by 16,715, about one frame (0x0208C3C0). The start sets the song's pointer, its first
//   ref (or its loop ref) and a play count of 0 in the state. It starts the first ref's stream through the SDK's stream
//   player with the callback.
// - The callback runs at the end of a stream's data and gives the stream player the next stream (player.h).
//
// The routines' first words, and the word of the callback's code that contains the state's address, show that an image
// is the release that was read. They don't show what a routine does. A run of each game's callback over the songs of
// its bank confirms the callback and the state's offsets.
//
// melonDS 1.1 runs of Call of Duty 4 and 007: Blood Stone confirmed PlaySong and the runner in those
// two games. Each menu called PlaySong with the arguments of its row, and the runner took 16,715 in each frame. A set
// that starts each song through PlaySong and the runner matches what melonDS plays at the song's start and at each join.
// Tony Hawk's Motion's and Modern Warfare 3: Defiance's rows of PlaySong and the runner, and their unit of the time,
// remain readings of the games' code.

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"

namespace ntdlib::nspace
{

// A routine of a game's code.
struct Routine
{
    uint32_t address = 0;               // with bit 0 set for Thumb
    std::array<uint32_t, 2> words = {}; // its first two words, from its address with bit 0 clear, a multiple of 4
};

struct Game
{
    std::string_view code; // the cartridge's game code
    Routine play_song;
    Routine command_runner;
    Routine callback;
    uint32_t state = 0;         // the player's state in main memory
    uint32_t state_literal = 0; // the word of the callback's code that contains `state`
    uint32_t song = 0;          // the offset in the state of the song's pointer
    uint32_t ref = 0;           // the offset of the current ref
    uint32_t count = 0;         // the offset of the current ref's play count

    // The fade-out time and the last argument (drop the queued commands) of the menu's call of PlaySong, and the time
    // of a frame that the game passes the runner. A frame time of 0 means that no run has read these values.
    uint32_t menu_fade = 0;
    uint32_t menu_drop = 0;
    uint32_t frame_time = 0;
};

// Every game read, in the order of their rows.
std::span<const Game> Games();

// The row of `game_code` when `arm9`, the ARM9 binary decompressed at its address, contains each routine's words and
// the state's literal. Null for another game, or for code that differs, such as another release's.
const Game* GameOf(std::string_view game_code, const ntr::LoadedCode& arm9);

// The row of `rom`'s game, with its ARM9 binary decompressed (ntr::Arm9Code). Throws xsflib::FormatError when the ARM9
// binary of a game in the table doesn't decompress.
const Game* GameOf(const ntr::Rom& rom);

} // namespace ntdlib::nspace
