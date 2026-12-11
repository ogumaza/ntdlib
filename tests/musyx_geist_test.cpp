// SPDX-License-Identifier: MIT

// Tests of Geist's catalogue (CatalogueLayout::kGeist, src/musyx/catalogue_geist.cpp) on a small synthetic game: an
// MMF file, an M3D file, songs and three levels' scripts, with a main.dol that holds the table of levels. The expected
// values follow from the rules that the reader's comment gives.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/testing/check.h"
#include "xsflib/text.h"

#include "ntdlib/disc/game.h"
#include "ntdlib/musyx/catalogue.h"
#include "ntdlib/testing/big_endian_bytes.h"
#include "ntdlib/testing/dol_files.h"
#include "ntdlib/testing/mmf_files.h"
#include "ntdlib/testing/musyx_project_files.h"
#include "ntdlib/testing/olc_files.h"

namespace musyx = ntdlib::musyx;
namespace mmf_files = ntdlib::testing::mmf_files;
namespace olc = ntdlib::testing::olc_files;
namespace project_files = ntdlib::testing::musyx_project_files;
using ntdlib::testing::BigEndianBytes;
using xsflib::testing::Check;
using xsflib::testing::ErrorOf;

namespace
{

constexpr uint32_t kLevels = 0x80100000;

// The functions that every test module starts with: the wrappers of the song queue, by number.
enum Wrapper : uint32_t
{
    kLoadMidi,
    kPlayMidi,
    kPlayMidiV,
    kFadeMidi,
    kFadeMidiV,
};

// The code of a level script's function. Its frame has 0x10 bytes. The script's object is then at 0x10 on the stack.
class Script
{
public:
    Script()
    {
        function_.code = {olc::Allocate(kFrame), olc::LoadWord(kObject, 1, kFrame)};
    }

    // Loads the song `name` and stores it in the object's word at `word`, with a store of a byte where `byte` is set.
    Script& Load(const std::string& name, uint32_t word, bool byte = false)
    {
        function_.strings.emplace_back(function_.code.size(), name);
        Add({olc::LoadUpper(15, 0), olc::OrImmediate(15, 15, 0), olc::StoreWord(15, 1, 0), olc::Call(kLoadMidi),
             byte ? olc::StoreByte(3, kObject, word) : olc::StoreWord(3, kObject, word)});

        return *this;
    }

    // Queues the song in the object's word at `word` through `wrapper`. A wrapper with a volume passes `volume`.
    Script& Queue(Wrapper wrapper, uint32_t word, uint32_t volume = 0)
    {
        Add({olc::LoadWord(15, kObject, word), olc::StoreWord(15, 1, 0)});
        if (wrapper == kPlayMidiV || wrapper == kFadeMidiV)
        {
            Add({olc::OrImmediate(15, 0, volume), olc::StoreWord(15, 1, wrapper == kPlayMidiV ? 4 : 12)});
        }
        Add({olc::Call(wrapper)});

        return *this;
    }

    // Queues the song in the object's word at `word` through VNSPlayMidiV. A store of a byte passes `volume`.
    Script& QueueWithByteVolume(uint32_t word, uint32_t volume)
    {
        Add({olc::LoadWord(15, kObject, word), olc::StoreWord(15, 1, 0), olc::OrImmediate(15, 0, volume),
             olc::StoreByte(15, 1, 4), olc::Call(kPlayMidiV)});

        return *this;
    }

    // Queues the song in the object's word at `word` through VNSPlayMidiV, at the volume in the object's word at
    // `volume_word`: a volume that isn't a constant.
    Script& QueueAtWordVolume(uint32_t word, uint32_t volume_word)
    {
        Add({olc::LoadWord(15, kObject, word), olc::StoreWord(15, 1, 0), olc::LoadWord(15, kObject, volume_word),
             olc::StoreWord(15, 1, 4), olc::Call(kPlayMidiV)});

        return *this;
    }

    olc::Function Done(const std::string& name)
    {
        function_.name = name;
        function_.code.push_back(olc::Return());

        return function_;
    }

private:
    static constexpr uint32_t kFrame = 0x10, kObject = 7;

    void Add(const std::vector<uint32_t>& words)
    {
        function_.code.insert(function_.code.end(), words.begin(), words.end());
    }

    olc::Function function_;
};

// A script module with the wrappers and `scripts`.
std::vector<uint8_t> Module(const std::vector<olc::Function>& scripts)
{
    std::vector<olc::Function> functions;
    for (const char* name : {"VNSLoadMidi", "VNSPlayMidi", "VNSPlayMidiV", "VNSFadeMidi", "VNSFadeMidiV"})
    {
        functions.push_back({.name = name, .code = {olc::Return()}});
    }
    functions.insert(functions.end(), scripts.begin(), scripts.end());

    return olc::ScriptModule(functions);
}

// A level's OLC file: a chunk of another type, then the module with the wrappers and `scripts`.
std::vector<uint8_t> Level(const std::vector<olc::Function>& scripts)
{
    return olc::Olc({{1, {9, 9, 9, 9, 9}}, {0xF, Module(scripts)}});
}

// The game's files, by path, and a main.dol whose table of levels at kLevels names ZLEVEL, then ALEVEL.
struct TestGame
{
    std::map<std::string, std::vector<uint8_t>> files;
    std::vector<uint8_t> dol;

    ntdlib::disc::GameFiles Files() const
    {
        ntdlib::disc::GameFiles game;
        game.dol = dol;
        for (const auto& [path, data] : files)
        {
            game.files.push_back({.path = path, .size = data.size()});
        }
        game.read_file = [this](const std::string& path, std::vector<uint8_t>& data)
        {
            const auto found = files.find(path);
            if (found == files.end())
            {
                return false;
            }

            data = found->second;
            return true;
        };

        return game;
    }
};

// The project: CommonSfx (ID 0) lists effects 0 and 1, LevelSfx (ID 2) effects 1, 2, 3 and 4, CommonOrch (ID 3) the
// MIDI setups of songs 0, 1, 2, 3 and 5, Score (ID 4) song 4's, and ScoreDrums (ID 5) no effects. Effect 3 allows no
// voices. Song 3's channel 0 plays at 100.
std::vector<uint8_t> TestProject()
{
    project_files::Setup louder = project_files::DefaultSetup(3);
    louder.channels[0][1] = 100;

    return project_files::Project(
        {{.id = 0, .effects = true, .effect_rows = {{.id = 0}, {.id = 1}}},
         {.id = 2, .effects = true, .effect_rows = {{.id = 1}, {.id = 2}, {.id = 3, .max_voices = 0}, {.id = 4}}},
         {.id = 3,
          .setups = {project_files::DefaultSetup(0), project_files::DefaultSetup(1), project_files::DefaultSetup(2),
                     louder, project_files::DefaultSetup(5)}},
         {.id = 4, .setups = {project_files::DefaultSetup(4)}},
         {.id = 5, .effects = true}});
}

// The game. Songs 1 (Beta) and 2 (Gamma) have the same file and setup. Songs 0 (Alpha) and 3 (Delta) have the same
// file and different setups. Song 4 (Other) plays in Score, through the table of song groups. ZLevel queues Alpha at
// 100 and Gamma three times at 120. ALevel queues Alpha at 90, Beta at 110, and Delta through VNSPlayMidi and at a
// volume of 0. The table doesn't name Bonus. It queues Other at 70. No script queues Echo (song 5).
TestGame MakeGame()
{
    TestGame game;
    game.files["Fear.MMF"] =
        mmf_files::Mmf({.effects = {"fx_zero", "fx_one", "fx_two"},
                        .groups = {"CommonSfx", "<Excluded>", "LevelSfx", "CommonOrch", "Score", "ScoreDrums"},
                        .songs = {"Alpha", "Beta", "Gamma", "Delta", "Other", "Echo"},
                        .song_groups = {{"Default", "CommonOrch"}, {"other", "SCORE"}},
                        .pool = {1, 2, 3},
                        .project = TestProject(),
                        .sdir = {4, 5}});
    game.files["Fear.samp"] = {6, 6, 6, 6};
    game.files["Fear.m3d"] = mmf_files::M3d({mmf_files::M3dSettings(255, 255, 0), mmf_files::M3dSettings(100, 255, 50),
                                             mmf_files::M3dSettings(255, 30, 0)});
    const std::vector<uint8_t> same = {0x10, 0x11};
    game.files["songs/alpha.song"] = same;
    game.files["Songs/Beta.song"] = {0x20};
    game.files["Songs/Gamma.song"] = {0x20};
    game.files["Songs/Delta.song"] = same;
    game.files["Songs/Other.song"] = {0x40};
    game.files["Songs/Echo.song"] = {0x50};

    // ALevel also loads a song that the table doesn't have, queues a word that it stores no song in, and queues a song
    // at a volume that isn't a constant. Its Player_script queues the word that Levelscript stores Alpha in: another
    // function runs on another object. None of them counts.
    game.files["ZLevel/ZLevel.OLC"] = Level({Script()
                                                 .Load("alpha", 32)
                                                 .Load("GAMMA", 40)
                                                 .Queue(kPlayMidiV, 32, 100)
                                                 .Queue(kFadeMidiV, 40, 120)
                                                 .Queue(kFadeMidiV, 40, 120)
                                                 .Queue(kPlayMidiV, 40, 120)
                                                 .Done("Levelscript")});
    game.files["ALevel/ALevel.olc"] = Level({Script()
                                                 .Load("Alpha", 32)
                                                 .Load("Beta", 40)
                                                 .Load("Delta", 48)
                                                 .Load("Missing", 56)
                                                 .Queue(kFadeMidiV, 32, 90)
                                                 .Queue(kPlayMidiV, 40, 110)
                                                 .Queue(kPlayMidi, 48)
                                                 .Queue(kFadeMidiV, 48, 0)
                                                 .Queue(kPlayMidiV, 56, 10)
                                                 .Queue(kFadeMidi, 64)
                                                 .QueueAtWordVolume(40, 72)
                                                 .Done("Levelscript"),
                                             Script().Queue(kPlayMidiV, 32, 10).Done("Player_script")});
    game.files["Bonus/Bonus.OLC"] = Level({Script().Load("Other", 32).Queue(kPlayMidiV, 32, 70).Done("Levelscript")});

    BigEndianBytes table;
    table.U32(kLevels + 0x40).PadTo(20).U32(kLevels + 0x50).PadTo(40).U32(0).PadTo(0x40);
    table.Text("ZLEVEL").U8(0).PadTo(0x50).Text("ALEVEL").U8(0);
    game.dol = ntdlib::testing::DolWithData(kLevels, table.Data());

    return game;
}

musyx::Catalogue ReadGame(const TestGame& game)
{
    return musyx::ReadCatalogue(musyx::CatalogueLayout::kGeist, game.Files(), {.levels = kLevels});
}

// The sound named `name`, or null.
const musyx::Sound* Find(const musyx::Catalogue& catalogue, const std::string& name)
{
    const auto named = [&name](const musyx::Sound& sound)
    {
        return sound.name == name;
    };
    const auto found = std::find_if(catalogue.sounds.begin(), catalogue.sounds.end(), named);

    return found == catalogue.sounds.end() ? nullptr : &*found;
}

std::vector<uint16_t> GroupIds(const musyx::Sound& sound)
{
    std::vector<uint16_t> ids;
    for (const musyx::PushedGroup& group : sound.groups)
    {
        ids.push_back(group.id);
    }

    return ids;
}

// The file set, and the songs in order: the queued ones in the table's order, then the others. Gamma joins Beta.
void TestSongs()
{
    const TestGame game = MakeGame();

    const musyx::Catalogue catalogue = ReadGame(game);

    Check(catalogue.sets.size() == 1 && catalogue.sets[0].samples == game.files.at("Fear.samp") &&
              catalogue.sets[0].pool == std::vector<uint8_t>{1, 2, 3} &&
              catalogue.sets[0].sdir == std::vector<uint8_t>{4, 5},
          "one file set: the MMF's parts and Fear.samp");
    Check(catalogue.modules.empty(), "no module");
    std::vector<std::string> songs;
    for (const musyx::Sound& sound : catalogue.sounds)
    {
        if (sound.kind == musyx::SoundKind::kSong)
        {
            songs.push_back(sound.name + "/" + std::to_string(sound.id));
        }
    }
    Check(songs == std::vector<std::string>{"Alpha/0", "Beta/1", "Delta/3", "Other/4", "Echo/5"},
          "the queued songs in the table's order, then Echo. Gamma joins Beta, and Delta stays apart from Alpha");
    const musyx::Sound* alpha = Find(catalogue, "Alpha");
    const musyx::Sound* other = Find(catalogue, "Other");
    if (Check(alpha != nullptr && other != nullptr, "Alpha and Other are in the catalogue"))
    {
        Check(alpha->song_group == 3 && GroupIds(*alpha) == std::vector<uint16_t>{0, 3},
              "Alpha plays in CommonOrch and pushes the common groups");
        Check(catalogue.songs[alpha->song] == std::vector<uint8_t>{0x10, 0x11}, "Alpha's file, found in any case");
        Check(other->song_group == 4 && GroupIds(*other) == std::vector<uint16_t>{0, 3, 4, 5},
              "Other plays in Score, through the table of song groups, and pushes Score's groups too");
    }
}

// Each song takes the volume of most of its calls. A tie takes the earliest level's call, in the table's order. A song
// that no script queues takes the volume of most of the game's calls.
void TestVolumes()
{
    const musyx::Catalogue catalogue = ReadGame(MakeGame());
    const auto volume = [&catalogue](const std::string& name) -> std::optional<uint8_t>
    {
        const musyx::Sound* sound = Find(catalogue, name);
        return sound == nullptr ? std::nullopt : sound->volume;
    };

    Check(volume("Alpha") == 100, "a tie between 100 and 90 takes ZLevel's 100: the table names ZLevel first");
    Check(volume("Beta") == 120, "the pair takes the calls of both songs: three at 120, one at 110");
    Check(volume("Delta") == 127, "VNSPlayMidi passes 127, and the queue plays 0 at 127");
    Check(volume("Other") == 70, "a level that the table doesn't name counts too");
    Check(volume("Echo") == 120, "an unqueued song takes the volume of most of the game's calls");
}

// The effects in the order of their IDs, with their names, groups and M3D settings.
void TestEffects()
{
    const musyx::Catalogue catalogue = ReadGame(MakeGame());

    std::vector<const musyx::Sound*> effects;
    for (const musyx::Sound& sound : catalogue.sounds)
    {
        if (sound.kind == musyx::SoundKind::kEffect)
        {
            effects.push_back(&sound);
        }
    }
    if (!Check(effects.size() == 4, "four effects: effect 3 allows no voices"))
    {
        return;
    }

    const musyx::Sound& zero = *effects[0];
    const musyx::Sound& one = *effects[1];
    const musyx::Sound& two = *effects[2];
    const musyx::Sound& four = *effects[3];
    Check(zero.name == "fx_zero" && zero.id == 0 && !zero.volume && !zero.pan && zero.controls.empty(),
          "effect 0: its name, and 255 leaves MusyX's defaults");
    Check(one.name == "fx_one" && one.volume == 100 && !one.pan && GroupIds(one) == std::vector<uint16_t>{0, 3},
          "effect 1: the M3D's volume, and the common group that lists it");
    if (Check(one.controls.size() == 2, "effect 1 starts with two parameters"))
    {
        Check(one.controls[0].controller == 0x5B && !one.controls[0].fine && one.controls[0].value == 50,
              "the reverb send");
        Check(one.controls[1].controller == 0x80 && one.controls[1].fine && one.controls[1].value == 0x2000,
              "the pitch wheel at its centre");
    }
    Check(two.name == "fx_two" && !two.volume && two.pan == 30 && GroupIds(two) == std::vector<uint16_t>{0, 3, 2},
          "effect 2: the M3D's pan, and the common groups, then LevelSfx");
    Check(four.name == "Fear-0004" && !four.volume && !four.pan, "effect 4: no name and no M3D record");
}

// The offset in `file` of the copy `n` (from 0) of the big-endian word `word`, or the file's size.
std::size_t OffsetOfWord(const std::vector<uint8_t>& file, uint32_t word, std::size_t n)
{
    const std::vector<uint8_t> bytes = {static_cast<uint8_t>(word >> 24), static_cast<uint8_t>(word >> 16),
                                        static_cast<uint8_t>(word >> 8), static_cast<uint8_t>(word)};
    auto at = file.begin();
    for (std::size_t i = 0;; i++)
    {
        at = std::search(at, file.end(), bytes.begin(), bytes.end());
        if (i == n || at == file.end())
        {
            return static_cast<std::size_t>(at - file.begin());
        }

        at += 4;
    }
}

// The calls that get no vote: one warning for each script, with the place of each call in the file.
void TestLeftOutCalls()
{
    const TestGame game = MakeGame();
    const std::vector<uint8_t>& level = game.files.at("ALevel/ALevel.olc");
    const auto place = [&level](const char* function, uint32_t wrapper, std::size_t n)
    {
        return std::string(function) + " at " +
               xsflib::Hex(static_cast<uint32_t>(OffsetOfWord(level, olc::Call(wrapper), n)), 0, true);
    };

    const musyx::Catalogue catalogue = ReadGame(game);

    const std::string expected =
        "ALevel/ALevel.olc: 4 song queue calls left out of the songs' volumes (no song of "
        "Fear.mmf, or no known volume): " +
        place("Levelscript", kPlayMidiV, 1) + ", " + place("Levelscript", kFadeMidi, 0) + ", " +
        place("Levelscript", kPlayMidiV, 2) + ", " + place("Player_script", kPlayMidiV, 3);
    Check(catalogue.warnings == std::vector<std::string>{expected},
          "one warning, for ALevel: the missing song, the word without a song, the volume that isn't a constant and "
          "the word of another function's object");
}

// A song stored with a store of a byte, or a volume passed with one, is a part of a word: the call gets no vote.
void TestStoreWidths()
{
    TestGame game = MakeGame();
    game.files["Bonus/Bonus.OLC"] =
        Level({Script().Load("Other", 32, true).Queue(kPlayMidiV, 32, 70).Done("Levelscript"),
               Script().Load("Other", 32).QueueWithByteVolume(32, 70).Done("Second_script")});

    const musyx::Catalogue catalogue = ReadGame(game);

    const musyx::Sound* other = Find(catalogue, "Other");
    Check(other != nullptr && other->volume == 120, "Other gets no vote and takes the volume of most of the calls");
    Check(catalogue.warnings.size() == 2 && catalogue.warnings[1].starts_with("Bonus/Bonus.OLC: 2 song queue calls"),
          "Bonus's two calls are left out");
}

// The game keeps the module of the last module chunk of a level's file.
void TestLastModule()
{
    TestGame game = MakeGame();
    game.files["Bonus/Bonus.OLC"] =
        olc::Olc({{0xF, Module({Script().Load("Other", 32).Queue(kPlayMidiV, 32, 70).Done("Levelscript")})},
                  {1, {9}},
                  {0xF, Module({Script().Load("Other", 32).Queue(kPlayMidiV, 32, 60).Done("Levelscript")})}});

    const musyx::Catalogue catalogue = ReadGame(game);

    const musyx::Sound* other = Find(catalogue, "Other");
    Check(other != nullptr && other->volume == 60, "Other takes the volume of the last module's call");
}

// A song without a MIDI setup in its group, a song without its file, an M3D of another version and a script module of
// another version fail.
void TestDamaged()
{
    TestGame no_setup = MakeGame();
    no_setup.files["Fear.MMF"] = mmf_files::Mmf({.groups = {"CommonOrch"},
                                                 .songs = {"Alpha"},
                                                 .song_groups = {{"Default", "CommonOrch"}},
                                                 .project = project_files::Project({{.id = 0}})});
    TestGame no_file = MakeGame();
    no_file.files.erase("Songs/Echo.song");
    TestGame other_m3d = MakeGame();
    other_m3d.files["Fear.m3d"][3] = 2;
    TestGame other_module = MakeGame();
    other_module.files["Bonus/Bonus.OLC"] = olc::Olc({{0xF, olc::ScriptModule({}, 7)}});

    const std::string setup = ErrorOf([&] { ReadGame(no_setup); });
    const std::string file = ErrorOf([&] { ReadGame(no_file); });
    const std::string m3d = ErrorOf([&] { ReadGame(other_m3d); });
    const std::string module = ErrorOf([&] { ReadGame(other_module); });

    Check(setup == "Fear.mmf's project has no MIDI set-up for the song Alpha", "a song without a setup: " + setup);
    Check(file == "the disc has no Songs/Echo.song", "a song without its file: " + file);
    Check(m3d == "Fear.m3d isn't version 3", "an M3D of another version: " + m3d);
    Check(module == "Bonus/Bonus.OLC's script module isn't version 8", "a script module of another version: " + module);
}

} // namespace

int main()
{
    TestSongs();
    TestVolumes();
    TestEffects();
    TestLeftOutCalls();
    TestStoreWidths();
    TestLastModule();
    TestDamaged();

    return xsflib::testing::Summary("musyx_geist");
}
