// SPDX-License-Identifier: MIT

// Amaze Entertainment's module player on the DS, as LEGO Star Wars II: The Original Trilogy (2006) has it: a player of
// Impulse Tracker modules on the ARM9, packed in the file `Sound/SoundData.rom` (sound_data.h). The VBlank interrupt
// runs its tick, and each tick drives the hardware channels through the SDK's direct channel commands to the ARM7's
// sound driver: channel set-ups, timers, volumes and pans. The game plays a piece by its music number, with a table of
// the numbers' songs (music_table), and the level music from a table of each level's numbers (level_table).
//
// A game's row gives the addresses of the routines and tables that a run of the game's code calls and reads (run.h).
// Each routine's first two words, and the text of the option defaults, show that an image is the release that the row
// was read from. They don't show what a routine does. Every address is in the ARM9 binary, decompressed. The driver is
// the same code in each release, at another address. Its records and tables have the same layout.

#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"

namespace ntdlib::amaze
{

// A routine of a game's code.
using Routine = ntr::GameRoutine;

struct Game
{
    std::string_view code; // the cartridge's game code
    int version = 0;       // the version byte of the cartridge's header

    // The first routine that the main loop calls each frame, and its bytes with its literal pool. The loop is its only
    // caller, so a stub can take its place.
    Routine loop_routine;
    uint32_t loop_routine_size = 0;

    // The set-up of the save data. Without a backup memory it calls the game's fatal error routine.
    Routine save_setup;

    // The setters of the options' sound effects volume and music volume, each with the option (0 to 127). The sound
    // set-up calls them with the options' bytes at kEffectsOptionByte and kMusicOptionByte.
    Routine effects_option;
    Routine music_option;

    // The options' defaults that the save set-up copies: a text such as "LEGO000D", then the options' bytes.
    uint32_t option_defaults = 0;
    std::string_view defaults_text;

    // play(number, section): plays the music number `number` from its song's section `section`, or kTableSection for
    // the music table's section. volume(player, from, to, step): sets the player volume of player `player` to `from`
    // (kKeepVolume keeps it), then fades it to `to` by `step` each tick, or sets `to` at once for a step of 0.
    Routine play;
    Routine volume;

    // The tick of one player (its number), and the sound work of the VBlank interrupt, which runs the players' ticks
    // and sends their commands.
    Routine tick;
    Routine vblank_sound;

    // The table of the players' records: a word for each of 3 players, 0 for a player that plays nothing.
    uint32_t players = 0;

    // The music table: 4 bytes for each music number (kMusicNumbers): the song (a halfword), the flags (MusicFlags)
    // and the section.
    uint32_t music_table = 0;

    // The level music table: kLevels rows of kLevelSlots slots of kLevelSlotBytes bytes. A slot contains a music
    // number, or kNoMusic for none, then a byte that the level manager passes to code outside the sound.
    uint32_t level_table = 0;
};

// The options' bytes in their defaults, after the text.
constexpr uint32_t kEffectsOptionByte = 9;
constexpr uint32_t kMusicOptionByte = 0xA;

// play's section for the music table's section.
constexpr uint32_t kTableSection = 0xFF;

// volume's `from` that keeps the player volume.
constexpr uint32_t kKeepVolume = 0xFF;

// A player volume of full level, at which a song starts.
constexpr uint32_t kFullVolume = 128;

constexpr uint32_t kMusicNumbers = 29;
constexpr uint32_t kMusicEntryBytes = 4;
constexpr uint32_t kLevels = 27;
constexpr uint32_t kLevelSlots = 4;
constexpr uint32_t kLevelSlotBytes = 2;
constexpr uint8_t kNoMusic = 29;

// The sections that the level manager starts in turn: 0, 1, 2, then 0 again.
constexpr uint32_t kManagerSections = 3;

// The flags of a music number: the song loops to order 0 at its end, and ends at the next 0xFE marker of the orders.
// Without kEndAtMarker, the player skips the markers.
constexpr uint8_t kLoopFlag = 0x01;
constexpr uint8_t kEndAtMarker = 0x02;

// Every game read, in the order of their rows.
std::span<const Game> Games();

// The words of the ARM9 binary that `game`'s row expects: the defaults' text, then each routine's first two words.
std::vector<ntr::GameWord> WordsOf(const Game& game);

// The row of `game_code` when `arm9`, the ARM9 binary decompressed at its address, contains every word of the row
// (WordsOf). Null for another game, or for code that differs, such as another release's.
const Game* GameOf(std::string_view game_code, const ntr::LoadedCode& arm9);

// The row of `rom`'s game and version, with its ARM9 binary decompressed (ntr::Arm9Code). Throws xsflib::FormatError
// when the ARM9 binary of a game in the table doesn't decompress.
const Game* GameOf(const ntr::Rom& rom);

// The SDK's routines that a run calls or hooks: OS_WaitVBlankIntr, and the routine that queues one command of the
// driver (ntr::SoundRoutines's `waits` and `commands`).
struct SdkRoutines
{
    uint32_t wait = 0;
    uint32_t queue = 0;
};

// The SDK's routines of `arm9`, the ARM9 binary decompressed at its address, whose entry code starts at `entry`.
// Throws xsflib::FormatError when the search finds no routine or more than one of either kind.
SdkRoutines SdkRoutinesOf(const ntr::LoadedCode& arm9, uint32_t entry);

} // namespace ntdlib::amaze
