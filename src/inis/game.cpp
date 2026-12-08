// SPDX-License-Identifier: MIT

#include "ntdlib/inis/game.h"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "xsflib/known_bugs.h"

#include "ntdlib/inis/known_bugs.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/sdat/files.h"

namespace ntdlib::inis
{

namespace
{

// The rows.
constexpr std::array kGames = {
    // Elite Beat Agents (USA). The stage's list builder is at 0x02059AE0, the chain's step inside the buffer fill at
    // 0x02048634 to 0x0204874C. The title scene (0x02053D78) asks for "data/bgm/title" at 0x02053DB4 and calls the bgm
    // frame routine at 0x02053F40. The boot opens the sound archive at 7.83 s on ntdlib's DS (0x020283F8, from
    // 0x02051AC8). The boot calls the update for the first time at 0.54 s, before the open. The hook is 0x02028934. The
    // boot scene's init 0x02053990 calls it at 0x020539D8 right after the archive's open returns: first at 7.87 s on
    // ntdlib's DS. The hook returns at once there: the word at the manager's 0xA0 is under its argument, and the close
    // 0x020284CC before the open sets that word to 0. Nothing has played by then. The bgm request (12.30 s) can't be
    // the hook: the title scene starts a sequence on player 1 at 12.26 s, before it. At the hook no bgm object exists.
    // The title scene's init 0x02053BEC makes it with the allocator 0x020290C0 (48 bytes) and the constructor
    // 0x0205EC64. The constructor stores the object at 0x020CD32C (0x0205ECA0) and returns it. The string
    // "data/bgm/title" at 0x020B3DAB is the path of the title's request (0x02053DAC). The manager's word is in the code
    // of the bgm loader (0x0205EDF4), the words of the list and the counts in the code of the sample counts
    // (0x02047080, 0x0204707C), and the bgm object's word in the code of the title scene (0x02053F4C). The charts'
    // table of difficulties is the 10 letters "enhxtabcdt" (0x020B20B4, loaded at 0x0205B1CC), and the chart's loader
    // (0x0205C944) reads the sections' count after the header. The buffer fill 0x02047F18 decodes with IMA's step. The
    // step clamps at -0x8000 and 0x7FFF (0x0204817C, 0x02048198, 0x020481AC). The fill writes the midpoint and the
    // sample at 0x020483E8 to 0x020483F8 and 0x0204847C to 0x0204849C. The midpoint is the sample itself where the
    // sample before is 0, as at the start of each fill (0x0204829C).
    Game{.code = "AOSE",
         .start = {0x02028664, {0xE92D4078, 0xE24DD004}},
         .seek_start = {0x0202898C, {0xE92D4070, 0xE1A05001}},
         .stop = {0x020287BC, {0xE92D4010, 0xE1A04000}},
         .manager = 0x020BE8AC,
         .manager_literal = 0x0205EDF4,
         .list = 0x020CC340,
         .list_entries = 100,
         .sample_counts = 0x020CC1B0,
         .count_samples = {0x02046FCC, {0xE92D4FF8, 0xE24DD040}},
         .list_literal = 0x02047080,
         .sample_counts_literal = 0x0204707C,
         .bgm_request = {0x0205EDF8, {0xE92D40F8, 0xE1A04000}},
         .bgm_frame = {0x0205EE74, {0xE92D4010, 0xE59F10E0}},
         .bgm_loader = {0x0205ECC8, {0xE92D4038, 0xE24DD018}},
         .bgm_object = 0x020CD32C,
         .bgm_object_literal = 0x02053F4C,
         .fill_midpoint = {0x020483E8, {0xE082300C, 0xE0833FA3}},
         .buffer_step = 2,
         .frame_wait = {0x0200ACF8, {0xE92D4000, 0xE24DD004}},
         .update = {0x020444A0, {0xE92D4010, 0xE3A04000}},
         .hook = {0x02028934, {0xE92D4038, 0xE1A05000}},
         .allocate = {0x020290C0, {0xE59FC004, 0xE3A01004}},
         .bgm_construct = {0x0205EC64, {0xE92D4010, 0xE59F2038}},
         .bgm_object_bytes = 48,
         .bgm_path = 0x020B3DAB,
         .bgm_file = "data/bgm/title",
         .chart_version = 12,
         .chart_sections = 0xAF,
         .stages = {"SS", "SSB"},
         .pair_stages = {"SM", "SMB"},
         .difficulties = "enhx"},

    // Osu! Tatakae! Ouendan 2 (Japan). Much of the ARM9 binary is Elite Beat Agents' code at other addresses. The
    // buffer fill 0x0204C054 is that game's fill with a store added to the chain's step. The step reads the next
    // stream's record volume and stores it as the stream's volume (0x0204C84C, 0x0204C850). The stream player's update
    // (0x0204B5CC) sends the new level to the channels within a frame. On ntdlib's DS a request of
    // "data/bgm/outro_OS15B" set channels 6 and 7 to volume 0 during STRM_1600 (record volume 0) and to 0x7F at each
    // join to a stream of volume 127. The stage's list builder is at 0x020B4C54 in overlay 5. The title scene in
    // overlay 1 makes the bgm object (the allocator 0x0202C354 at 0x020A84D0, the constructor 0x020628FC at
    // 0x020A84DC), asks for "data/bgm/title" at 0x020A8634 with the string at 0x020ADA8F of the overlay, and calls the
    // bgm frame routine at 0x020A87E4 and 0x020A8830. The ARM9 binary has no path of a list, and the overlay isn't
    // loaded at the hook: the row gives no `bgm_path`. The main loop calls the scene's frame (0x02056B1C), the update
    // through 0x0202B7C4 (0x02056B2C), then the wait (0x02000DC0). The boot scene's init 0x02056484 opens the sound
    // archive (0x02053D14, called at 0x020564BC) and calls the hook 0x0202BB20, Elite Beat Agents' routine, at
    // 0x020564CC: first at 7.90 s on ntdlib's DS, before any request. The constructor stores the object at 0x020A7BB4
    // (0x02062938). The manager's word is in the code of the bgm loader (0x02062AB8), the list's and the counts' in the
    // code of the sample counts (0x0204B184, 0x0204B180), and the object's in the constructor's (0x02062944). The
    // charts are 1OZL data, a 12-byte header and an LZO1X stream (ntdlib/lzo1x.h), read by 0x0202E6E4. The charts'
    // table of difficulties is "enhxtabcdt" (0x0208FCB8), and the chart's loader (0x0205FE00) reads the sections' count
    // after the header (0x02060058 to 0x020600D8). A stage that starts doesn't fade its stream in: on ntdlib's DS the
    // start of OS01 (0x0205B694) set the channels to 0x7F at once, and the fade 0x0204B540 that the play state
    // 0x020AC8B8 of overlay 0 calls (0x020ACC60, 0x020ACC78) belongs to the stage's restart.
    Game{.code = "AO2J",
         .start = {0x0202B850, {0xE92D4078, 0xE24DD004}},
         .seek_start = {0x0202BB78, {0xE92D4070, 0xE1A05001}},
         .stop = {0x0202B9A8, {0xE92D4010, 0xE1A04000}},
         .manager = 0x02098EEC,
         .manager_literal = 0x02062AB8,
         .list = 0x020A69D0,
         .list_entries = 200,
         .sample_counts = 0x020A66B0,
         .count_samples = {0x0204B0D0, {0xE92D4FF8, 0xE24DD040}},
         .list_literal = 0x0204B184,
         .sample_counts_literal = 0x0204B180,
         .bgm_request = {0x02062ABC, {0xE92D40F8, 0xE1A04000}},
         .bgm_frame = {0x02062B38, {0xE92D4010, 0xE59F10E0}},
         .bgm_loader = {0x02062960, {0xE92D4038, 0xE24DD018}},
         .bgm_object = 0x020A7BB4,
         .bgm_object_literal = 0x02062944,
         .fill_midpoint = {0x0204C524, {0xE082300C, 0xE0833FA3}},
         .buffer_step = 2,
         .frame_wait = {0x020086C8, {0xE92D4000, 0xE24DD004}},
         .update = {0x020487B0, {0xE92D4010, 0xE3A04000}},
         .hook = {0x0202BB20, {0xE92D4038, 0xE1A05000}},
         .allocate = {0x0202C354, {0xE59FC004, 0xE3A01004}},
         .bgm_construct = {0x020628FC, {0xE92D4010, 0xE59F2038}},
         .bgm_object_bytes = 48,
         .bgm_file = "data/bgm/title",
         .entry_volume = true,
         .chart_version = 13,
         .chart_sections = 0xB7,
         .stages = {"OS", "OSB"},
         .pair_stages = {"OM", "OMB"},
         .difficulties = "enhx"},

    // Osu! Tatakae! Ouendan (Japan). The stage's list builder is at 0x0202DB50 (from 0x02029D50), the chain's step
    // inside the buffer fill at 0x02079EE0 to 0x02079FA8. The title scene asks for "data/bgm/title" (0x020886FC) at
    // 0x02026930 and calls the bgm frame routine at 0x02026A28. The credits ask for "data/bgm/ending" at 0x0205DD40.
    // The boot opens the sound archive at 0.12 s on ntdlib's DS (0x0205E954, through 0x02024A18 from 0x02027254),
    // before its first call of the update at 0.16 s. The hook is the update 0x020764D0. The main loop (0x02003034)
    // waits for a frame, runs the scene (0x02026D60) and then calls the update through 0x0205E7E8 (at 0x02026DAC). That
    // routine returns at once while the sound manager's first word is 0. Nothing has played by the first call. The wait
    // is the SDK's SVC_WaitVBlankIntr in Thumb code at 0x0200011E (movs r2, #0; svc #5; bx lr), called with blx at
    // 0x02003034. Its first word also contains the halfword before it. At the hook no bgm object exists. The title
    // scene makes it at 0x02026B04 to 0x02026B14 with the allocator 0x0205EF74 (48 bytes) and the constructor
    // 0x02059A98. The constructor stores the object at 0x02090554 (0x02059AD4) and returns it. The bgm loader
    // 0x0205994C reads the list through the game's file routines (0x0207B424, 0x0202A340), fills the list with 255,
    // sets the next index (0x0209C024) to 1 and the samples before the entry (0x0209C030) to 0, copies the streams,
    // calls the sample counts, starts the first stream with start(manager, list[0], 0, 0) and seeks with
    // seek-start(manager, start, 0 for a length of -1, else 60). The manager's word is in the code of the bgm loader
    // (0x02059A60), the words of the list and the counts in the code of the sample counts (0x0207B180, 0x0207B17C), and
    // the bgm object's word in the code of the title scene (0x02026A44). The charts' table of difficulties is "enhxt"
    // (0x020861C0): 't' is the tutorial's chart `s00_t`. Its records start sequences: the record start 0x0202AA84 sends
    // a record's stream to the sequence start 0x0205E5AC (at 0x0202AAD0) when the game's mode (`*(*0x0208F58C)`) is 4,
    // the tutorial, and to the list player's start otherwise (0x0202AB20). The sequence start 0x0205E5AC(manager,
    // sequence, fade) takes the first of the manager's five handles at 0xB4 that plays nothing (0x02076E98) and calls
    // NNS_SndArcPlayerStartSeq (0x02079540) with it. A fade of 0, as the record start passes, changes no volume. The
    // chart's loader loads each record's sequence with NNS_SndArcLoadSeq in the tutorial (0x0202AF64). The sequences
    // use bank 50, whose waves take 1085120 bytes. The boot's sound heap has 665536 bytes. The stage scene's init calls
    // the sound's set-up 0x02024A18 with a heap of 1572864 bytes in the tutorial and 665600 otherwise (0x020336E8 to
    // 0x020336F8). The set-up 0x0205E814 frees the heap's memory, takes the new size from the game's allocator and
    // makes the heap at the same address. Called from the hook with 1572864, it leaves the heap at 0x02146C44, and the
    // load of sequence 0 then succeeds. In the boot's heap it fails with 9, the wave archive's load. The buffer fill
    // 0x020796B8 writes the midpoint and the sample as Elite Beat Agents' does (0x02079C44 to 0x02079C64, 0x02079CF8 to
    // 0x02079D14, 0x02079DC0 to 0x02079DDC).
    Game{.code = "AOSJ",
         .start = {0x0205E650, {0xE92D4070, 0xE24DD008}},
         .seek_start = {0x0205E15C, {0xE92D4070, 0xE1A05001}},
         .stop = {0x0205E4AC, {0xE92D4010, 0xE1A04000}},
         .manager = 0x020907D4,
         .manager_literal = 0x02059A60,
         .list = 0x0209C420,
         .list_entries = 100,
         .sample_counts = 0x0209C290,
         .count_samples = {0x0207B0E8, {0xE92D4FF0, 0xE24DD044}},
         .list_literal = 0x0207B180,
         .sample_counts_literal = 0x0207B17C,
         .bgm_request = {0x020598BC, {0xE92D40F0, 0xE24DD004}},
         .bgm_frame = {0x020597C4, {0xE92D4030, 0xE24DD004}},
         .bgm_loader = {0x0205994C, {0xE92D4030, 0xE24DD014}},
         .bgm_object = 0x02090554,
         .bgm_object_literal = 0x02026A44,
         .fill_midpoint = {0x02079DC0, {0xE0832841, 0xE0822FA2}},
         .buffer_step = 2,
         .frame_wait = {0x0200011F, {0x22008420, 0x4770DF05}},
         .update = {0x020764D0, {0xE92D4010, 0xE3A04000}},
         .hook = {0x020764D0, {0xE92D4010, 0xE3A04000}},
         .allocate = {0x0205EF74, {0xE59F2010, 0xE59FC010}},
         .bgm_construct = {0x02059A98, {0xE92D4010, 0xE59F103C}},
         .bgm_object_bytes = 48,
         .bgm_path = 0x020886FC,
         .bgm_file = "data/bgm/title",
         .chart_version = 9,
         .chart_sections = 0xA7,
         .stages = {"s", ""},
         .pair_stages = {"m", ""},
         .difficulties = "enhx",
         .sequence_chart = "s00_t",
         .sound_setup = {0x02024A18, {0xE92D4000, 0xE24DD004}},
         .sequence_heap_bytes = 1572864},
};

} // namespace

uint32_t ChannelTimer(uint32_t buffer_step, uint32_t record_timer, xsflib::KnownBugs bugs)
{
    if (bugs.Plays(kStreamTimerRemainder))
    {
        return record_timer / buffer_step * sdat::kStreamTimerDivider;
    }

    return record_timer * sdat::kStreamTimerDivider / buffer_step;
}

std::span<const Game> Games()
{
    return kGames;
}

std::vector<ntr::GameWord> WordsOf(const Game& game)
{
    std::vector<ntr::GameWord> words = ntr::RowWords(
        {
            {.address = game.manager_literal, .value = game.manager},
            {.address = game.list_literal, .value = game.list},
            {.address = game.sample_counts_literal, .value = game.sample_counts},
            {.address = game.bgm_object_literal, .value = game.bgm_object},
        },
        {&game.start, &game.seek_start, &game.stop, &game.count_samples, &game.bgm_request, &game.bgm_frame,
         &game.bgm_loader, &game.fill_midpoint, &game.frame_wait, &game.update, &game.hook, &game.allocate,
         &game.bgm_construct});
    if (game.bgm_path)
    {
        const std::vector<ntr::GameWord> path = ntr::TextWords(*game.bgm_path, game.bgm_file);
        words.insert(words.end(), path.begin(), path.end());
    }

    if (game.sound_setup.address != 0)
    {
        const std::array<ntr::GameWord, 2> setup = ntr::WordsOf(game.sound_setup);
        words.insert(words.end(), setup.begin(), setup.end());
    }

    return words;
}

const Game* GameOf(std::string_view game_code, const ntr::LoadedCode& arm9)
{
    return ntr::GameRowOf(Games(), game_code, arm9, WordsOf);
}

const Game* GameOf(const ntr::Rom& rom)
{
    return ntr::GameRowOf(Games(), rom, WordsOf);
}

} // namespace ntdlib::inis
