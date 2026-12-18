// SPDX-License-Identifier: MIT

#include "ntdlib/amaze/game.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "xsflib/binary.h"

#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/sound_routines.h"

namespace ntdlib::amaze
{

namespace
{

// The words of the tick and of play that contain the addresses of the table of players and of the music table.
constexpr uint32_t kTickPlayersLiteral = 0x134;
constexpr uint32_t kPlayMusicTableLiteral = 0xA4;

// LEGO Star Wars II: The Original Trilogy. The four releases have the same driver, at other addresses: USA's first
// release and EUR's at +0x1560 and +0x1204 from USA's second release, and JPN's at +0x16C4. Only the literals and the
// branches out of the driver differ. The routines and tables were read from the code of USA's second release, and a
// run of each release's code confirms them.
//
// - The main loop (USA 0x02000DB0) calls the loop routine, then a second routine, each frame. The loop routine waits
//   for two VBlanks with OS_WaitVBlankIntr and runs the frame's work. Nothing else calls it.
// - NitroMain calls the save set-up (0x02000CAC), the sound set-up (0x02000CF8) and the VBlank set-up, then enters the
//   main loop. The sound set-up (0x020B7820) opens the sound data and calls the two option setters with the options'
//   bytes 9 and 0xA (0x020B7838 to 0x020B784C). The save set-up copies the defaults into the options; without a
//   backup memory it calls the fatal error routine (0x02061648), which ends in OS_Terminate.
// - play (0x020B7B84) reads the song, the flags and the section of the music number from the music table and starts
//   the song on player 0 (0x020B27A8). It returns at once for the number that plays, unless flag 2 of the music
//   manager's byte 0xA is set.
// - The VBlank interrupt's handler (0x0205B82C) calls the sound work (0x020B78F8). It drains the driver's replies, runs
//   each player's tick as often as its tempo asks (0x020B26BC), and sends the commands (SND_FlushCommand). A lock that
//   the API's routines take (0x020B7F84) defers that work to the unlock (0x020B7F9C).
constexpr std::array<Game, 4> kGames = {{
    {.code = "AL7E",
     .version = 1,
     .loop_routine = {0x020013A4, {0xE92D4070, 0xE59F1090}},
     .loop_routine_size = 0xC0,
     .save_setup = {0x02061524, {0xE92D47F0, 0xE3A000A0}},
     .effects_option = {0x020B79C0, {0xE92D4010, 0xE1A04000}},
     .music_option = {0x020B79E8, {0xE92D4010, 0xE1A04000}},
     .option_defaults = 0x020EC6FC,
     .defaults_text = "LEGO000D",
     .play = {0x020B7B84, {0xE92D4038, 0xE59F208C}},
     .volume = {0x020B7B50, {0xE92D40F8, 0xE1A07000}},
     .tick = {0x020B30CC, {0xE92D4008, 0xE59F1128}},
     .vblank_sound = {0x020B78F8, {0xE92D4030, 0xE24DD01C}},
     .players = 0x0210CB5C,
     .music_table = 0x020FFA74,
     .level_table = 0x020EED64},
    {.code = "AL7E",
     .version = 0,
     .loop_routine = {0x020013A4, {0xE92D4070, 0xE59F1090}},
     .loop_routine_size = 0xC0,
     .save_setup = {0x02062E98, {0xE92D47F0, 0xE3A000A0}},
     .effects_option = {0x020B8F20, {0xE92D4010, 0xE1A04000}},
     .music_option = {0x020B8F48, {0xE92D4010, 0xE1A04000}},
     .option_defaults = 0x020EDC58,
     .defaults_text = "LEGO000D",
     .play = {0x020B90E4, {0xE92D4038, 0xE59F208C}},
     .volume = {0x020B90B0, {0xE92D40F8, 0xE1A07000}},
     .tick = {0x020B462C, {0xE92D4008, 0xE59F1128}},
     .vblank_sound = {0x020B8E58, {0xE92D4030, 0xE24DD01C}},
     .players = 0x0210DAFC,
     .music_table = 0x02100A00,
     .level_table = 0x020F02BC},
    {.code = "AL7P",
     .version = 0,
     .loop_routine = {0x020013D8, {0xE92D4070, 0xE59F1090}},
     .loop_routine_size = 0xC0,
     .save_setup = {0x0206240C, {0xE92D47F0, 0xE3A000A0}},
     .effects_option = {0x020B8BC4, {0xE92D4010, 0xE1A04000}},
     .music_option = {0x020B8BEC, {0xE92D4010, 0xE1A04000}},
     .option_defaults = 0x020ED8FC,
     .defaults_text = "LEGO000C",
     .play = {0x020B8D88, {0xE92D4038, 0xE59F208C}},
     .volume = {0x020B8D54, {0xE92D40F8, 0xE1A07000}},
     .tick = {0x020B42D0, {0xE92D4008, 0xE59F1128}},
     .vblank_sound = {0x020B8AFC, {0xE92D4030, 0xE24DD01C}},
     .players = 0x0210D81C,
     .music_table = 0x02100718,
     .level_table = 0x020EFF74},
    {.code = "AL7J",
     .version = 0,
     .loop_routine = {0x020013A4, {0xE92D4070, 0xE59F1090}},
     .loop_routine_size = 0xC0,
     .save_setup = {0x020620DC, {0xE92D47F0, 0xE3A000A0}},
     .effects_option = {0x020B9084, {0xE92D4010, 0xE1A04000}},
     .music_option = {0x020B90AC, {0xE92D4010, 0xE1A04000}},
     .option_defaults = 0x020EDEB8,
     .defaults_text = "LEGO000F",
     .play = {0x020B9248, {0xE92D4038, 0xE59F208C}},
     .volume = {0x020B9214, {0xE92D40F8, 0xE1A07000}},
     .tick = {0x020B4790, {0xE92D4008, 0xE59F1128}},
     .vblank_sound = {0x020B8FBC, {0xE92D4030, 0xE24DD01C}},
     .players = 0x0210E03C,
     .music_table = 0x02100ED4,
     .level_table = 0x020F06FC},
}};

// Exactly one of `routines`, or a FormatError that names the routine.
uint32_t OnlyOne(const std::vector<uint32_t>& routines, std::string_view name)
{
    if (routines.size() != 1)
    {
        throw xsflib::FormatError("the search finds " + std::to_string(routines.size()) + " of " + std::string(name) +
                                  " in the ARM9 binary, where it requires one");
    }

    return routines.front();
}

} // namespace

std::span<const Game> Games()
{
    return kGames;
}

std::vector<ntr::GameWord> WordsOf(const Game& game)
{
    std::vector<ntr::GameWord> literals = ntr::TextWords(game.option_defaults, game.defaults_text);
    literals.push_back({.address = game.tick.address + kTickPlayersLiteral, .value = game.players});
    literals.push_back({.address = game.play.address + kPlayMusicTableLiteral, .value = game.music_table});

    return ntr::RowWords(std::move(literals),
                         {&game.loop_routine, &game.save_setup, &game.effects_option, &game.music_option, &game.play,
                          &game.volume, &game.tick, &game.vblank_sound});
}

const Game* GameOf(std::string_view game_code, const ntr::LoadedCode& arm9)
{
    return ntr::GameRowOf(Games(), game_code, arm9, WordsOf);
}

const Game* GameOf(const ntr::Rom& rom)
{
    const auto version = [](const Game& game, const ntr::RomHeader& header)
    {
        return header.version == game.version;
    };

    return ntr::GameRowOf(Games(), rom, WordsOf, version);
}

SdkRoutines SdkRoutinesOf(const ntr::LoadedCode& arm9, uint32_t entry)
{
    const ntr::SoundRoutines routines = ntr::FindSoundRoutines(arm9, entry);
    std::vector<uint32_t> waits;
    for (const ntr::SoundWait& wait : routines.waits)
    {
        waits.push_back(wait.address);
    }

    return {.wait = OnlyOne(waits, "OS_WaitVBlankIntr"), .queue = OnlyOne(routines.commands, "the queue of commands")};
}

} // namespace ntdlib::amaze
