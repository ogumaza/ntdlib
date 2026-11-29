// SPDX-License-Identifier: MIT

#include "ntdlib/nspace/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"

namespace ntdlib::nspace
{

namespace
{

// The rows. The ARM9 binaries of Call of Duty 4 and Modern Warfare 3: Defiance are compressed. The addresses are those
// of the decompressed code.
constexpr std::array kGames = {
    // Call of Duty 4: Modern Warfare. The code of 007: Blood Stone at other addresses. The game calls the runner at
    // 0x0203E1F4, in the routine at 0x0203E1E8, and the update of the SDK's sound library at 0x0203E268. The menu calls
    // PlaySong(0x00240D5F, 500000, 0, -1) at 0x020B0BB4. melonDS 1.1 ran the boot with no key down: the call came at
    // VBlank 809, and the runner took 16,715 in each frame of the run.
    Game{.code = "YCOE",
         .play_song = {0x020477E4, {0xE92D40F8, 0xE59F3160}},
         .command_runner = {0x02047584, {0xE92D4FF0, 0xE24DD014}},
         .callback = {0x02047384, {0xE92D4008, 0xE3500000}},
         .state = 0x0213F4A4,
         .state_literal = 0x0204740C,
         .song = 0x24,
         .ref = 0x28,
         .count = 0x2C,
         .menu_fade = 500000,
         .menu_drop = 0xFFFFFFFF,
         .frame_time = 16715},
    // 007: Blood Stone. The bank's loader is at 0x0203BED8. The game calls the runner at 0x020B8408, and at 0x020B94C4
    // in the routine at 0x020B94B0, with the time since the last frame. That routine then calls the update at
    // 0x020B95BC. The menu's six calls of PlaySong with the hash of MENU, 0x00240D5F (0x020CB780, 0x020F0BE0,
    // 0x020F1C5C, 0x02151028, 0x02162120 and 0x021623AC), each pass 500,000 (0x7A120), 0 and 0. melonDS ran the boot
    // with no key down: the call from 0x02151028 came at VBlank 1484. The run gave the runner 16,715 in most frames,
    // 16,539 to 16,890 in others.
    Game{.code = "BJBE",
         .play_song = {0x0203C32C, {0xE92D41F0, 0xE59F4190}},
         .command_runner = {0x0203C04C, {0xE92D4FF0, 0xE24DD014}},
         .callback = {0x0203BE4C, {0xE92D4008, 0xE3500000}},
         .state = 0x021A0C50,
         .state_literal = 0x0203BED4,
         .song = 0x24,
         .ref = 0x28,
         .count = 0x2C,
         .menu_fade = 500000,
         .frame_time = 16715},
    // Tony Hawk's Motion, for Hue Pixel Painter, in Thumb. The song lookup is at 0x0208C0D8, and the start that the
    // runner calls at 0x0208C21C. The runner keeps its commands in another block (0x021418E0). 0x0208C498 queues a song
    // for the end of the stream that plays, and the callback then starts that song: the flag at +0x14 of the state.
    Game{.code = "CTWE",
         .play_song = {0x0208C445, {0x1C0CB5F8, 0x1C164910}},
         .command_runner = {0x0208C385, {0x1C06B5F8, 0x6900481C}},
         .callback = {0x0208C1A5, {0x2800B570, 0x4B1AD131}},
         .state = 0x02141960,
         .state_literal = 0x0208C214,
         .song = 0x08,
         .ref = 0x0C,
         .count = 0x10},
    // Call of Duty: Modern Warfare 3: Defiance. The game calls the runner at 0x0209F1E8 and 0x020A0198.
    Game{.code = "B5BE",
         .play_song = {0x020381CC, {0xE92D43F8, 0xE59F4184}},
         .command_runner = {0x02037D1C, {0xE92D4FF8, 0xE24DD018}},
         .callback = {0x02037ABC, {0xE92D4008, 0xE3500000}},
         .state = 0x0219B260,
         .state_literal = 0x02037B44,
         .song = 0x2C,
         .ref = 0x30,
         .count = 0x34},
};

} // namespace

std::span<const Game> Games()
{
    return kGames;
}

const Game* GameOf(std::string_view game_code, const ntr::LoadedCode& arm9)
{
    const auto game = std::ranges::find(kGames, game_code, &Game::code);
    if (game == kGames.end())
    {
        return nullptr;
    }

    std::vector<ntr::GameWord> words = {{.address = game->state_literal, .value = game->state}};
    for (const Routine* routine : {&game->play_song, &game->command_runner, &game->callback})
    {
        const uint32_t start = routine->address & ~1u;
        words.push_back({.address = start, .value = routine->words[0]});
        words.push_back({.address = start + 4, .value = routine->words[1]});
    }

    return ntr::MissingWord(arm9, words) ? nullptr : &*game;
}

const Game* GameOf(const ntr::Rom& rom)
{
    const std::string_view code = rom.Header().game_code;
    if (std::ranges::find(kGames, code, &Game::code) == kGames.end())
    {
        return nullptr;
    }

    return GameOf(code, ntr::Arm9Code(rom));
}

} // namespace ntdlib::nspace
