// SPDX-License-Identifier: MIT

#include "ntdlib/rockstar/game.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "xsflib/binary.h"

#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"

namespace ntdlib::rockstar
{

namespace
{

// The word that ends the stations' table, and the most words that it may take.
constexpr uint32_t kTableEnd = 0xFFFFFFFF;
constexpr uint32_t kMostStations = 64;

// Grand Theft Auto: Chinatown Wars (USA): 0x020164BC compares its argument with 7, 9 and 10.
constexpr std::array<uint32_t, 3> kChinatownWarsOneShots = {7, 9, 10};

// The rows.
constexpr std::array kGames = {
    // Grand Theft Auto: Chinatown Wars (USA). The routines are Thumb code. The stations' table holds 0, 2, 11, 12 and
    // 13, and the update reads it through the literals at 0x0201604C, 0x02016260, 0x02016314 and 0x020165B8. The
    // channel's set-up reads the buffer's address from a word of the stream manager (0x021715B4). The sound's set-up
    // stores it there from the literal at 0x02010268. The set-up compares the stream's size with 0x6000 words
    // (0x020159A4 to 0x020159CA) and divides 0xFFB0FF (the literal at 0x02015A58) by the rate (0x0201597C). It passes
    // volume 0x7F, a divider of 1 and pan 0x40 (0x02015A00 to 0x02015A0A). 0x02015510 gives the fade's step 0x28 for
    // the stations (0x02015574), and 2 for every stream while the manager's byte at +0x7C is set. A run of the game's
    // code on ntdlib's DS sets Station 1's channel to 0x28, 0x50, 0x78 and 0x7F in four frames of the game. The game's
    // frame waits for two vertical blanks.
    Game{.code = "YGXE",
         .stream_setup = {0x02014FB1, {0x1C04B570, 0xF7FB482F}},
         .stream_update = {0x020151C9, {0x1C04B510, 0x7A40482E}},
         .channel_setup = {0x02015969, {0xB088B5F8, 0x49394838}},
         .one_shot = {0x020164BD, {0xD0022807, 0x28013809}},
         .one_shot_streams = kChinatownWarsOneShots,
         .music_volume = {0x02016331, {0x6E804809, 0xD00B2800}},
         .stations = 0x02158A38,
         .stations_literal = 0x020165B8,
         .buffer = 0x021B8380,
         .buffer_bytes = 0x18000,
         .buffer_literal = 0x02010268,
         .timer_clock = 0xFFB0FF,
         .timer_clock_literal = 0x02015A58,
         .channel = 0,
         .volume = 0x7F,
         .pan = 0x40,
         .station_fade = 0x28,
         .frame_blanks = 2},
};

} // namespace

std::span<const Game> Games()
{
    return kGames;
}

std::vector<ntr::GameWord> WordsOf(const Game& game)
{
    return ntr::RowWords(
        {
            {.address = game.stations_literal, .value = game.stations},
            {.address = game.buffer_literal, .value = game.buffer},
            {.address = game.timer_clock_literal, .value = game.timer_clock},
        },
        {&game.stream_setup, &game.stream_update, &game.channel_setup, &game.one_shot, &game.music_volume});
}

const Game* GameOf(std::string_view game_code, const ntr::LoadedCode& arm9)
{
    return ntr::GameRowOf(Games(), game_code, arm9, WordsOf);
}

const Game* GameOf(const ntr::Rom& rom)
{
    return ntr::GameRowOf(Games(), rom, WordsOf);
}

std::vector<uint32_t> StationsOf(const Game& game, const ntr::LoadedCode& arm9, uint32_t streams)
{
    std::vector<uint32_t> stations;
    for (uint32_t i = 0; i < kMostStations; i++)
    {
        const std::optional<uint32_t> word = ntr::WordAt(arm9, game.stations + 4 * i);
        if (!word)
        {
            throw xsflib::FormatError("the stations' table passes the end of the ARM9 binary");
        }
        if (*word == kTableEnd)
        {
            return stations;
        }
        if (*word >= streams)
        {
            throw xsflib::FormatError("the stations' table names stream " + std::to_string(*word) +
                                      ", and the game has " + std::to_string(streams));
        }

        stations.push_back(*word);
    }

    throw xsflib::FormatError("the stations' table has no end");
}

bool PlaysOnce(const Game& game, uint32_t stream)
{
    return std::ranges::find(game.one_shot_streams, stream) != game.one_shot_streams.end();
}

uint16_t ChannelTimer(const Game& game, uint32_t rate)
{
    const uint32_t timer = rate == 0 ? 0 : game.timer_clock / rate;
    if (timer == 0 || timer > 0xFFFF)
    {
        throw std::invalid_argument("a stream at " + std::to_string(rate) + " Hz has no channel timer");
    }

    return static_cast<uint16_t>(timer);
}

} // namespace ntdlib::rockstar
