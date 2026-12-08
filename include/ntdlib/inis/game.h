// SPDX-License-Identifier: MIT

// The routines of the music code of iNiS's rhythm games for the DS, by game code. song.h gives the files.
//
// The games play a song as a list of the sound archive's streams (STRM, IMA-ADPCM) back to back, as one stream of the
// SDK's stream player. The game's ARM9 decodes the ADPCM and fills the stream's buffers. When a stream's data runs out
// in a fill, the fill reads the next stream of the list and goes on in the same buffer: the streams join without a gap.
// The list ends at its first -1.
//
// - The list player. Start(manager, stream, fade frames, stop first) starts the list at the entry of `stream`, from the
//   place where a pause left it, and fades in over the fade frames. SeekStart(manager, ms, fade frames) finds the entry
//   and the sample of `ms` and starts there. Stop(manager, fade frames) fades out and stops. The manager is the game's
//   sound manager. The sample counts are the samples of each entry: (blocks - 1) * block samples + the last block's
//   samples, from each STRM header (Elite Beat Agents at 0x02046FCC).
// - A stage copies its chart's streams into the list and starts it (Elite Beat Agents at 0x02059AE0).
// - The bgm list player plays the lists of the folder `data/bgm`: the title, the menus, the credits and the song
//   select's previews (song.h). Request(object, path, stop the current list, fade, [sp] loop) asks for a list. The game
//   calls the frame routine once a frame. Once a list is asked for, the frame routine calls the loader. The loader
//   reads the list into the list player's list, sets the sample counts, starts the first stream and seeks to the list's
//   start. Shortly before the list's length the frame routine stops the stream with a fade of 16 frames, 60 in Osu!
//   Tatakae! Ouendan. With the loop set, it asks for the list again 120 frames later.
// - The frame: the game waits for a frame and calls the update of the SDK's sound library once a frame.
//
// The routines' first words, and the words of the code that contain the data's addresses, show that an image is the
// release that was read. They don't show what a routine does. A run of the list builder, the sample counts and the bgm
// loader over every chart and list of a game's image confirms the list and the counts.

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "xsflib/known_bugs.h"

#include "ntdlib/inis/known_bugs.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"

namespace ntdlib::inis
{

struct Game
{
    std::string_view code; // the cartridge's game code

    // The list player. `manager` is the word of main memory that holds the sound manager's address, and
    // `manager_literal` the word of the code that contains `manager`.
    ntr::GameRoutine start;
    ntr::GameRoutine seek_start;
    ntr::GameRoutine stop;
    uint32_t manager = 0;
    uint32_t manager_literal = 0;

    // The list of stream ids and its room in entries, the samples of each entry, the routine that sets them, and the
    // words of the code that contain the two arrays' addresses.
    uint32_t list = 0;
    uint32_t list_entries = 0;
    uint32_t sample_counts = 0;
    ntr::GameRoutine count_samples;
    uint32_t list_literal = 0;
    uint32_t sample_counts_literal = 0;

    // The bgm list player. `bgm_object` is the word of main memory that holds the object's address, the first argument
    // of the request and the frame routine, and `bgm_object_literal` the word of the code that contains it.
    ntr::GameRoutine bgm_request;
    ntr::GameRoutine bgm_frame;
    ntr::GameRoutine bgm_loader;
    uint32_t bgm_object = 0;
    uint32_t bgm_object_literal = 0;

    // The buffer fill. The game decodes each stream's IMA-ADPCM with IMA's step. The SDK's stream player does the same.
    // For each sample of the stream, the fill writes `buffer_step` samples to the stream's buffer: the midpoint between
    // the sample and the one before, rounded toward 0, then the sample. The channels play at the timer of
    // ChannelTimer: about `buffer_step` times the stream's rate. `fill_midpoint` is the code that writes the midpoint.
    ntr::GameRoutine fill_midpoint;
    uint32_t buffer_step = 1;

    // The frame: the wait and the update of the SDK's sound library (NNS_SndMain).
    ntr::GameRoutine frame_wait;
    ntr::GameRoutine update;

    // A routine that the game's boot reaches once the sound archive is open and the list player is set up, before any
    // sound starts.
    ntr::GameRoutine hook;

    // The routines that a rip's driver calls to play a list through the bgm list player from the hook, where no bgm
    // object exists yet: the game's allocator (size) and the object's constructor (object). The constructor stores the
    // object at `bgm_object`. `bgm_object_bytes` is the object's size. `bgm_file` is the path of a list of `data/bgm`
    // that the driver asks for. The request copies the path into the object. `bgm_path` is the address of the game's
    // string of that path in the ARM9 binary. A game whose ARM9 binary has no such string, only an overlay that isn't
    // loaded at the hook, has none: the driver then brings the path's text.
    ntr::GameRoutine allocate;
    ntr::GameRoutine bgm_construct;
    uint32_t bgm_object_bytes = 0;
    std::optional<uint32_t> bgm_path;
    std::string_view bgm_file;

    // Whether the chain's step sets each entry's record volume (the stream's volume in the sound archive) as the
    // stream's volume. The stream player sends a new volume to the channels at its next update. Without it, the chain
    // plays at the record volume of the entry that the start opened.
    bool entry_volume = false;

    // The charts: their version (the first word), and the offset of the byte that counts the sections in the
    // decompressed chart (song.h).
    uint32_t chart_version = 0;
    uint32_t chart_sections = 0;

    // The series of the stages that a player plays alone, the series of the stages for two players in the same order,
    // and the letters of the difficulties in the game's order. A chart's name is the stage, '_' and the difficulty's
    // letter (song.h). An empty name is no series.
    std::array<std::string_view, 2> stages;
    std::array<std::string_view, 2> pair_stages;
    std::string_view difficulties;

    // The name of a chart whose records start the sound archive's sequences, not its streams: a record's stream is the
    // number of a sequence that the game starts at the record's time. No song plays it (song.h). Empty for none.
    std::string_view sequence_chart;

    // For a game with a sequence chart whose sequences don't fit the sound heap that the boot makes: the game's set-up
    // of its sound (any, heap bytes) and the heap's size in the scene of the chart. The set-up stops the sound, makes
    // the sound heap again with the size at the same address and opens the sound archive again. The game calls it with
    // `sequence_heap_bytes` when the chart's scene starts. Address 0 for none.
    ntr::GameRoutine sound_setup;
    uint32_t sequence_heap_bytes = 0;
};

// The timer that the game's stream player sets on a stream's channels, in the hardware's ticks (16,756,991 Hz), from
// the record's timer (`record_timer`, sdat::Stream::timer, a 32nd of the timer of the stream's rate) and the fill's
// step (Game::buffer_step). Where `bugs` plays kStreamTimerRemainder (known_bugs.h), as the game does: the record's
// timer divided by the step with the remainder dropped, then times 32. A stream whose timer the step doesn't divide
// then plays faster than twice its rate: in Osu! Tatakae! Ouendan 2, Block08_IN and NewStage_App (timer 47) play at
// 0x2E0 for 0x2F0, about 2.2 % fast, and Block_Drums (timer 11) at 0xA0 for 0xB0, about 10 % fast. The fix: the
// record's timer times 32, divided by the step. The two forms give the same timer for a stream whose timer the step
// divides.
uint32_t ChannelTimer(uint32_t buffer_step, uint32_t record_timer, xsflib::KnownBugs bugs = {});

// Every game read, in the order of their rows.
std::span<const Game> Games();

// The words of the ARM9 binary that `game`'s row expects: each routine's first two words, each literal, and the bytes
// of the string `bgm_file` at `bgm_path` (ntr::TextWords). The path's words and those of `sound_setup` count only where
// the row gives them.
std::vector<ntr::GameWord> WordsOf(const Game& game);

// The row of `game_code` when `arm9`, the ARM9 binary decompressed at its address, contains every word of the row
// (WordsOf). Null for another game, or for code that differs, such as another release's.
const Game* GameOf(std::string_view game_code, const ntr::LoadedCode& arm9);

// The row of `rom`'s game, with its ARM9 binary decompressed (ntr::Arm9Code). Throws xsflib::FormatError when the ARM9
// binary of a game in the table doesn't decompress.
const Game* GameOf(const ntr::Rom& rom);

} // namespace ntdlib::inis
