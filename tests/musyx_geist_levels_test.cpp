// SPDX-License-Identifier: MIT

// Tests of the streams of Geist's levels (ntdlib/musyx/geist_levels.h): the SLT tables of an OLC file, the IDs of the
// streams' names, the calls of the streams in a level's script, and the levels' packs, on OLC files built by
// testing/olc_files.h. The expected values follow from the layouts that the reader's comments give.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "xsflib/testing/check.h"

#include "game_in_memory.h"
#include "geist_level_table.h"
#include "ntdlib/musyx/geist_levels.h"
#include "ntdlib/testing/olc_files.h"

namespace musyx = ntdlib::musyx;
namespace olc = ntdlib::testing::olc_files;
using ntdlib::testing::GameInMemory;
using xsflib::testing::Check;
using xsflib::testing::ErrorOf;

namespace
{

constexpr uint32_t kLevels = 0x80100000;

// A table with an entry of a cutscene ('R' then 'A') and an entry of audio alone.
std::vector<uint8_t> LevelTable()
{
    return olc::Slt(
        "lev_a.sdf_GC",
        {{.id = 0x11111111,
          .first_sector = 40,
          .descriptors = {{.type = 'R', .count = 2, .sectors = 30, .last_sector = 38, .frames = 900},
                          {.type = 'A', .count = 2, .sectors = 100, .last_sector = 140, .start = 2}}},
         {.id = 0x22222222, .first_sector = 142, .descriptors = {{.type = 'A', .count = 2, .sectors = 8}}}});
}

// Both tables of a level's OLC file, the level's pack first, and the fields of each entry.
void TestSltTables()
{
    const std::vector<uint8_t> level = LevelTable();
    const std::vector<uint8_t> common = olc::Slt("commonl.sdf", {{.id = 0x33333333, .descriptors = {{.type = 'A'}}}});
    const std::vector<uint8_t> file = olc::Olc({{1, {9, 9}}, {0x18, level}, {0x19, common}});

    const std::vector<musyx::SltTable> tables = musyx::ReadSltTables(file, "lev_a.OLC");

    if (!Check(tables.size() == 2, "two tables"))
    {
        return;
    }

    const musyx::SltTable& first = tables[0];
    Check(first.chunk_type == musyx::kSltLevelChunk && first.pack == "lev_a.sdf_GC" && first.data == level,
          "the level's table: its chunk's type, the pack's name and the chunk's data");
    Check(tables[1].chunk_type == musyx::kSltCommonChunk && tables[1].pack == "commonl.sdf", "the common table");
    if (!Check(first.entries.size() == 2, "two entries"))
    {
        return;
    }

    const musyx::SltEntry& cutscene = first.entries[0];
    Check(cutscene.id == 0x11111111 && cutscene.first_sector == 40 && cutscene.total_sectors == 130,
          "the cutscene's ID, first sector and total");
    if (Check(cutscene.descriptors.size() == 2, "the cutscene's two descriptors"))
    {
        const musyx::SltDescriptor& r = cutscene.descriptors[0];
        Check(
            r.type == 'R' && r.count == 2 && r.sectors == 30 && r.last_sector == 38 && r.frames == 900 && r.start == 0,
            "the R descriptor");
    }

    const musyx::SltDescriptor* audio = cutscene.Audio();
    Check(audio != nullptr && audio->sectors == 100 && audio->last_sector == 140 && audio->start == 2,
          "the cutscene's A descriptor");
    Check(first.entries[1].Audio() != nullptr && first.entries[1].descriptors.size() == 1, "the audio alone");
}

// A table of another version, of another size than its entries give, or with four descriptors in an entry.
void TestDamagedTables()
{
    std::vector<uint8_t> longer = LevelTable();
    longer.push_back(0);
    std::vector<uint8_t> four = LevelTable();
    four[0x88 + 8] = 4;

    const std::string version = ErrorOf([] { musyx::ReadSltTables(olc::Olc({{0x18, olc::Slt("a", {}, 3)}}), "a"); });
    const std::string size = ErrorOf([&] { musyx::ReadSltTables(olc::Olc({{0x18, longer}}), "b"); });
    const std::string descriptors = ErrorOf([&] { musyx::ReadSltTables(olc::Olc({{0x19, four}}), "c"); });

    Check(version == "a's SLT table isn't version 4", "another version: " + version);
    Check(size == "b's SLT table has another size than its entries give", "another size: " + size);
    Check(descriptors == "c's SLT table has an entry with 4 descriptors", "four descriptors: " + descriptors);
}

// The ID of the one stream that the disc names: 01B_X's table has the entry 0x3C5B46A1. The value comes from a read of
// Geist's main.dol. The hash takes the letters in upper case.
void TestSltId()
{
    Check(musyx::SltId("01B_BossIntro") == 0x3C5B46A1, "01B_BossIntro");
    Check(musyx::SltId("01b_bossintro") == 0x3C5B46A1, "in any case");
}

// The functions that the module of the stream tests starts with, by number.
enum StreamWrapper : uint32_t
{
    kPreloadRta,
    kPlayRta,
    kAddAudioStream,
    kRemoveAudioStream,
    kPlayStreamingAudio,
    kRepeatOne,
    kCreateTimer,
};

// The script of a menu, laid out as Geist's mainmenu.OLC: a dispatch on the message in register 6 with three cases. The
// level's start preloads a cutscene and adds two tracks. The intro's end creates a timer, and the timer's event removes
// the intro and repeats the loop. Its frame has 0x10 bytes, and the object is in register 7.
olc::Function MenuScript()
{
    constexpr uint32_t kObject = 7, kMessage = 6, kFrame = 0x10;
    const auto constant = [](uint32_t r, uint32_t value)
    {
        return std::vector<uint32_t>{olc::LoadUpper(r, value >> 16), olc::OrImmediate(r, r, value & 0xFFFF)};
    };

    olc::Function f{.name = "Levelscript"};
    const auto add = [&f](const std::vector<uint32_t>& words)
    {
        f.code.insert(f.code.end(), words.begin(), words.end());
    };

    // The dispatch: words 0 to 13. Each case's branch is the third word of its comparison. The cases start at words 14,
    // 31 and 41.
    add({olc::Allocate(kFrame), olc::LoadWord(kObject, 1, kFrame), olc::LoadWord(kMessage, kObject, 4)});
    add(constant(14, 0x2170BB9E));
    add({olc::BranchIfEqual(kMessage, 14, (14 - 5) * 4)});
    add(constant(14, 0xBD6D3BC2));
    add({olc::BranchIfEqual(kMessage, 14, (31 - 8) * 4)});
    add(constant(14, 0x36C759A6));
    add({olc::BranchIfEqual(kMessage, 14, (41 - 11) * 4), olc::Return(), olc::Return()});

    // The level's start: words 14 to 30.
    add(constant(15, 0x680E2E3A));
    add({olc::StoreWord(15, 1, 0), olc::Call(kPreloadRta)});
    f.strings.emplace_back(f.code.size(), "P:\\Music\\menuIntro.wav");
    add(constant(15, 0));
    add({olc::StoreWord(15, 1, 0)});
    add(constant(15, 0xBD6D3BC2));
    add({olc::StoreWord(15, 1, 4), olc::Call(kAddAudioStream), olc::StoreWord(3, kObject, 0x38)});
    f.strings.emplace_back(f.code.size(), "P:\\Music\\menuLoop.wav");
    add(constant(15, 0));
    add({olc::StoreWord(15, 1, 0), olc::StoreWord(0, 1, 4), olc::Call(kAddAudioStream)});

    // The intro's end: words 31 to 40. Word 31 is the store of the second track's handle.
    add({olc::StoreWord(3, kObject, 0x40), olc::OrImmediate(15, 0, 500), olc::StoreWord(15, 1, 0),
         olc::StoreWord(0, 1, 4)});
    add(constant(15, 0x36C759A6));
    add({olc::StoreWord(15, 1, 8), olc::Call(kCreateTimer), olc::Call(kPlayStreamingAudio), olc::Return()});

    // The timer's event: words 41 to 45.
    add({olc::LoadWord(15, kObject, 0x38), olc::StoreWord(15, 1, 0), olc::Call(kRemoveAudioStream),
         olc::Call(kRepeatOne), olc::Return()});

    return f;
}

// The calls of the menu's script, each with its case and its known arguments.
void TestStreamCalls()
{
    std::vector<olc::Function> functions;
    for (const char* name : {"VNSPreloadRTA", "VNSPlayRTA", "VNSAddAudioStream", "VNSRemoveAudioStream",
                             "VNSPlayStreamingAudio", "VNSRepeatOne", "VNSCreateTimer"})
    {
        functions.push_back({.name = name, .code = {olc::Return()}});
    }

    functions.push_back(MenuScript());
    const std::vector<uint8_t> file = olc::Olc({{0x18, LevelTable()}, {0xF, olc::ScriptModule(functions)}});

    const std::vector<musyx::StreamCall> calls = musyx::ReadStreamCalls(file, "menu.OLC");

    using Kind = musyx::StreamCall::Kind;
    if (!Check(calls.size() == 7, "seven calls: " + std::to_string(calls.size())))
    {
        return;
    }

    Check(calls[0].kind == Kind::kPreloadRta && calls[0].id == 0x680E2E3A && calls[0].message == 0x2170BB9E &&
              calls[0].function == "Levelscript",
          "the preload, in the level's start");
    Check(calls[1].kind == Kind::kAddAudioStream && calls[1].path == "P:\\Music\\menuIntro.wav" &&
              calls[1].event == 0xBD6D3BC2 && calls[1].message == 0x2170BB9E,
          "the intro, with its end's event");
    Check(calls[2].kind == Kind::kAddAudioStream && calls[2].path == "P:\\Music\\menuLoop.wav" && calls[2].event == 0,
          "the loop, without an event");
    Check(calls[3].kind == Kind::kCreateTimer && calls[3].milliseconds == 500 && calls[3].event == 0x36C759A6 &&
              calls[3].message == 0xBD6D3BC2,
          "the timer, in the intro's end");
    Check(calls[4].kind == Kind::kPlayStreamingAudio && !calls[4].id && !calls[4].path, "the play, without arguments");
    Check(calls[5].kind == Kind::kRemoveAudioStream && calls[5].path == "P:\\Music\\menuIntro.wav" &&
              calls[5].message == 0x36C759A6,
          "the removal of the track whose handle the object's word 0x38 contains");
    Check(calls[6].kind == Kind::kRepeatOne && calls[6].message == 0x36C759A6, "the repeat");
    Check(calls[0].offset < calls[1].offset && calls[5].offset < calls[6].offset, "the calls in the code's order");
}

// The game's files, and a main.dol whose table of levels names LEV_B, then LEV_A. NOPACK has no pack of streams, and
// OTHER isn't in the table.
GameInMemory MakeGame()
{
    GameInMemory game;
    game.files["Lev_A/Lev_A.OLC"] = olc::Olc({{0x18, LevelTable()}, {0x19, olc::Slt("commonl.sdf", {})}});
    game.files["Lev_A/LEV_A.SDF_GC"] = {1};
    game.files["lev_b/lev_b.olc"] = olc::Olc({{0x18, olc::Slt("lev_b.sdf_GC", {})}});
    game.files["lev_b/lev_b.sdf_GC"] = {2};
    game.files["NoPack/NoPack.OLC"] = olc::Olc({{0x19, olc::Slt("commonl.sdf", {})}});
    game.files["Other/Other.OLC"] = olc::Olc({{0x18, olc::Slt("other.sdf_GC", {})}});
    game.files["Other/other.sdf_gc"] = {3};

    game.dol = ntdlib::testing::GeistLevelTableDol(kLevels, "LEV_B", "LEV_A");

    return game;
}

// The levels with packs in the order of the table, then the others, each pack found in any case. A level whose pack is
// missing has an empty path.
void TestLevelPacks()
{
    const GameInMemory game = MakeGame();
    GameInMemory missing = MakeGame();
    missing.files.erase("Lev_A/LEV_A.SDF_GC");

    const std::vector<musyx::GeistLevelPack> packs = musyx::GeistLevelPacks(game.Files(), kLevels);
    const std::vector<musyx::GeistLevelPack> without = musyx::GeistLevelPacks(missing.Files(), kLevels);

    if (Check(packs.size() == 3, "three levels with packs"))
    {
        Check(packs[0].script == "lev_b/lev_b.olc" && packs[0].pack == "lev_b/lev_b.sdf_GC", "LEV_B first");
        Check(packs[1].script == "Lev_A/Lev_A.OLC" && packs[1].pack == "Lev_A/LEV_A.SDF_GC" &&
                  packs[1].table.entries.size() == 2,
              "LEV_A, with its table of chunk type 0x18");
        Check(packs[2].script == "Other/Other.OLC" && packs[2].pack == "Other/other.sdf_gc", "OTHER last");
    }

    Check(without.size() == 3 && without[1].script == "Lev_A/Lev_A.OLC" && without[1].pack.empty() &&
              without[1].table.pack == "lev_a.sdf_GC",
          "a missing pack, listed with an empty path");
}

// Every level's script, a level without a pack of streams too, in the same order as the packs.
void TestLevelScripts()
{
    const std::vector<std::string> scripts = musyx::GeistLevelScripts(MakeGame().Files(), kLevels);
    Check(scripts ==
              std::vector<std::string>{"lev_b/lev_b.olc", "Lev_A/Lev_A.OLC", "NoPack/NoPack.OLC", "Other/Other.OLC"},
          "the scripts in the table's order, then the others");
}

// The messages of the drive's audio streams, and none for the other calls.
void TestSoundMessages()
{
    using Kind = musyx::StreamCall::Kind;
    Check(musyx::GeistSoundMessage(Kind::kAddAudioStream) == 0x2403u &&
              musyx::GeistSoundMessage(Kind::kStopStreamingAudio) == 0x2407u &&
              musyx::GeistSoundMessage(Kind::kRepeatOne) == 0x240Bu &&
              musyx::GeistSoundMessage(Kind::kRepeatNone) == 0x240Du,
          "the messages of the tracks' calls");
    Check(!musyx::GeistSoundMessage(Kind::kPlayRta) && !musyx::GeistSoundMessage(Kind::kCreateTimer),
          "no message for a stream of a pack or a timer");
}

// A track's file: its name without the folders and the extension, in Audio, found in any case.
void TestTrackFiles()
{
    GameInMemory game;
    game.files["Audio/menuIntro.adp"] = {1};
    game.files["Audio/menuloop.adp"] = {2};
    Check(musyx::GeistTrackFile(game.Files(), "P:\\Fear\\Data\\Audio\\Music\\menuIntro.wav") ==
              std::optional<std::string>("Audio/menuIntro.adp"),
          "the intro's file");
    Check(musyx::GeistTrackFile(game.Files(), "P:\\Music\\menuLoop.wav") ==
              std::optional<std::string>("Audio/menuloop.adp"),
          "a file found in any case");
    Check(musyx::GeistTrackFile(game.Files(), "menuIntro") == std::optional<std::string>("Audio/menuIntro.adp"),
          "a path without folders or an extension");
    Check(!musyx::GeistTrackFile(game.Files(), "P:\\Music\\other.wav"), "no file");
    Check(musyx::GeistTrackName("P:\\Music\\menu.Loop.wav") == "menu.Loop" && musyx::GeistTrackName("a/b") == "b",
          "a track's name, up to the last dot, after the last separator");
}

} // namespace

int main()
{
    TestSltTables();
    TestDamagedTables();
    TestSltId();
    TestStreamCalls();
    TestLevelPacks();
    TestLevelScripts();
    TestSoundMessages();
    TestTrackFiles();

    return xsflib::testing::Summary("musyx_geist_levels");
}
