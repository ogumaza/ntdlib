// SPDX-License-Identifier: MIT

// The places in a game's code that play the streams of streams.h, by game code. The facts come from the ARM9 code of
// Grand Theft Auto: Chinatown Wars (USA).
//
// - The stream manager's set-up 0x02014FB0 reads the table (streams.h). Its update 0x020151C8 plays the radio stations
//   and the other streams, one at a time.
// - The channel's set-up 0x02015968 calls the SDK's SND_SetupChannelPcm (0x02015A14) for channel 0, at volume 0x7F, a
//   divider of 1 and pan 0x40, on a buffer in main memory. The channel's timer is 0xFFB0FF divided by the stream's
//   rate. A stream whose size is over the buffer's loops on the whole buffer, and an alarm of the SDK's driver wakes
//   the ARM9 to refill each half after the channel has played it. A stream whose size fits the buffer plays its size,
//   rounded down to a word, without refills: once for the streams that 0x020164BC returns 0 for, otherwise in a loop.
// - Each frame of the game, the update sets the channel's volume (SND_SetChannelVolume). A station fades in from 0 by
//   a step that 0x02015510 gives for each stream, the first step in the frame of the start. The game runs a frame
//   every two video frames.
//
// The routines' first words, and the words of the code that contain the data's addresses, show that an image is the
// release that was read. They don't show what a routine does.

#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"

namespace ntdlib::rockstar
{

struct Game
{
    std::string_view code; // the cartridge's game code

    // The stream manager's set-up and update, and the channel's set-up.
    ntr::GameRoutine stream_setup;
    ntr::GameRoutine stream_update;
    ntr::GameRoutine channel_setup;

    // The predicate of the streams that play once: it takes the stream's number, and returns 0 for each of
    // `one_shot_streams`. Such a stream plays once when its size fits the buffer, and stops at the refill of its last
    // bytes when it is larger (OneShotSamples). A stream outside the list loops: in a Unicorn run of stream 8, 110,252
    // bytes of PCM, the refills wrap to the stream's start, and 0x020112F8 never runs.
    ntr::GameRoutine one_shot;
    std::span<const uint32_t> one_shot_streams;

    // The predicate of the streams that the game plays at the music's volume, the stations' factor of the options: it
    // reads the current stream, and returns 0 for such a stream. 0x0200FE70 sets the stream channel's volume from it.
    ntr::GameRoutine music_volume;

    // The table of the radio stations' streams in the ARM9 binary, words up to -1, and a word of the code that contains
    // its address.
    uint32_t stations = 0;
    uint32_t stations_literal = 0;

    // The buffer that the channel plays, its bytes, and a word of the code that contains its address.
    uint32_t buffer = 0;
    uint32_t buffer_bytes = 0;
    uint32_t buffer_literal = 0;

    // The clock that the channel's set-up divides by the stream's rate, and the word of the code that contains it.
    uint32_t timer_clock = 0;
    uint32_t timer_clock_literal = 0;

    // The channel's settings in its set-up.
    int channel = 0;
    uint8_t volume = 0;
    uint8_t pan = 0;

    // The step of a station's fade in a frame of the game, and the video frames of a frame of the game.
    uint8_t station_fade = 0;
    uint32_t frame_blanks = 0;
};

// Every game read, in the order of their rows.
std::span<const Game> Games();

// The words of the ARM9 binary that `game`'s row expects: each routine's first two words, and each literal.
std::vector<ntr::GameWord> WordsOf(const Game& game);

// The row of `game_code` when `arm9`, the ARM9 binary decompressed at its address, contains every word of the row
// (WordsOf). Null for another game, or for code that differs, such as another release's.
const Game* GameOf(std::string_view game_code, const ntr::LoadedCode& arm9);

// The row of `rom`'s game, with its ARM9 binary decompressed (ntr::Arm9Code). Throws xsflib::FormatError when the ARM9
// binary of a game in the table doesn't decompress.
const Game* GameOf(const ntr::Rom& rom);

// The streams of the radio stations, in the order of the game's table, read from `arm9`. Throws xsflib::FormatError
// when the table names a stream from `streams` on, when it passes the end of `arm9`, or when it has no end within 64
// words.
std::vector<uint32_t> StationsOf(const Game& game, const ntr::LoadedCode& arm9, uint32_t streams);

// Whether stream `stream` plays once (Game::one_shot_streams): once when its size fits the buffer, and up to the refill
// of its last bytes when it is larger (OneShotSamples).
bool PlaysOnce(const Game& game, uint32_t stream);

// The timer that the channel's set-up gives the channel for a stream at `rate` samples a second: the game's clock
// divided by the rate, in ticks at half the system clock. Throws std::invalid_argument for a rate of 0, or for a timer
// of 0 or one that doesn't fit in 16 bits.
uint16_t ChannelTimer(const Game& game, uint32_t rate);

} // namespace ntdlib::rockstar
