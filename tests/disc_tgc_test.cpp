// SPDX-License-Identifier: MIT

// Tests of ntdlib::disc's reader of TGC files (tgc.h): a game loads from a TGC file with its system files and its
// files, the formats' names, a Wii program's refusal, and damaged headers and tables. The files are made up here, in a
// temporary folder.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "xsflib/testing/check.h"

#include "disc_helpers.h"
#include "ntdlib/disc/game.h"
#include "ntdlib/disc/image.h"
#include "ntdlib/disc/tgc.h"
#include "temp_folder.h"

namespace fs = std::filesystem;
namespace disc = ntdlib::disc;
using disc_helpers::StoreBe32;
using disc_helpers::StoreFstEntry;
using ntdlib::testing::TempFolder;
using xsflib::testing::Check;

namespace
{

// The TGC file's layout. The game's disc header follows the TGC header. main.dol, the file system table and the files
// follow at these offsets from the disc header.
constexpr uint32_t kStart = 0x40;
constexpr uint32_t kDol = 0x2500;
constexpr uint32_t kFst = 0x2800;
constexpr uint32_t kFiles = 0x3000;

// Where the first disc held the files, and what its header gave for main.dol and the table.
constexpr uint32_t kFilesOnDisc = 0x50000000;
constexpr uint32_t kDolOnDisc = 0x1F700;
constexpr uint32_t kFstOnDisc = 0x11B800;

// A TGC file of a game with three files: "z.aw" and "a.baa", 16 bytes each, and the empty "none.bin". The table gives
// "z.aw" the offset `first_file` on the first disc, and "a.baa" a size of `baa_size`. main.dol has one text section of
// 0x20 bytes.
std::vector<uint8_t> TgcFile(uint32_t first_file = kFilesOnDisc, uint32_t baa_size = 16)
{
    std::vector<uint8_t> fst(4 * 12);
    const std::string names = std::string("z.aw") + '\0' + "a.baa" + '\0' + "none.bin" + '\0';
    StoreFstEntry(fst, 0, true, 0, 0, 4);
    StoreFstEntry(fst, 1, false, 0, first_file, 16);
    StoreFstEntry(fst, 2, false, 5, kFilesOnDisc + 0x10, baa_size);
    StoreFstEntry(fst, 3, false, 11, 0, 0);
    fst.insert(fst.end(), names.begin(), names.end());

    std::vector<uint8_t> tgc(kStart + kFiles + 0x20, 0);
    StoreBe32(tgc, 0x00, 0xAE0F38A2);
    StoreBe32(tgc, 0x08, kStart);
    StoreBe32(tgc, 0x10, kStart + kFst);
    StoreBe32(tgc, 0x14, static_cast<uint32_t>(fst.size()));
    StoreBe32(tgc, 0x18, static_cast<uint32_t>(fst.size()));
    StoreBe32(tgc, 0x1C, kStart + kDol);
    StoreBe32(tgc, 0x20, 0x120);
    StoreBe32(tgc, 0x24, kStart + kFiles);
    StoreBe32(tgc, 0x28, 0x20);
    StoreBe32(tgc, 0x34, kFilesOnDisc);

    // The game's disc header keeps the first disc's offsets.
    tgc[kStart] = 'G';
    StoreBe32(tgc, kStart + 0x1C, 0xC2339F3D);
    StoreBe32(tgc, kStart + 0x420, kDolOnDisc);
    StoreBe32(tgc, kStart + 0x424, kFstOnDisc);
    StoreBe32(tgc, kStart + 0x428, static_cast<uint32_t>(fst.size()));

    StoreBe32(tgc, kStart + kDol + 0x00, 0x100);      // the text section's offset in main.dol
    StoreBe32(tgc, kStart + kDol + 0x48, 0x80003100); // its load address
    StoreBe32(tgc, kStart + kDol + 0x90, 0x20);       // its size
    StoreBe32(tgc, kStart + kDol + 0xE0, 0x80003100);
    std::copy(fst.begin(), fst.end(), tgc.begin() + kStart + kFst);
    for (size_t i = 0; i < 0x20; i++)
    {
        tgc[kStart + kFiles + i] = static_cast<uint8_t>(0x80 + i);
    }

    return tgc;
}

// LoadGame's message for `path` as a GameCube disc, or "loaded".
std::string Outcome(const fs::path& path)
{
    disc::GameFiles game;

    return disc::LoadGame(path, game, {disc::Console::kGameCube, "xyz"}).value_or("loaded");
}

void TestGame()
{
    const TempFolder folder("disc_tgc_test");
    const fs::path path = folder.Write("game.tgc", TgcFile());

    disc::GameFiles game;
    const std::optional<std::string> error = disc::LoadGame(path, game, {disc::Console::kGameCube, "xyz"});

    Check(!error, "a TGC file loads: " + error.value_or(""));
    Check(game.source == "TGC", "the source names the format");
    Check(game.files.size() == 3 && game.files[0].path == "a.baa" && game.files[1].path == "none.bin" &&
              game.files[2].path == "z.aw",
          "the game's files are listed");
    Check(game.dol.size() == 0x120 && game.boot.size() == 0x440 && game.bi2.size() == 0x2000,
          "the system files are read");

    std::vector<uint8_t> aw;
    std::vector<uint8_t> baa;
    std::vector<uint8_t> none = {1};
    Check(game.read_file && game.read_file("z.aw", aw) && aw.size() == 16 && aw[0] == 0x80 && aw[15] == 0x8F,
          "the first file reads");
    Check(game.read_file && game.read_file("a.baa", baa) && baa.size() == 16 && baa[0] == 0x90 && baa[15] == 0x9F,
          "the second file reads");
    Check(game.read_file && game.read_file("none.bin", none) && none.empty(), "an empty file reads");
}

void TestFormats()
{
    const std::vector<uint8_t> tgc = TgcFile();
    const std::vector<uint8_t> ciso = {'C', 'I', 'S', 'O', 0, 0, 0, 0};

    XSFLIB_CHECK(disc::IsTgc(tgc) && !disc::IsTgc(ciso) && !disc::IsTgc({}));
    XSFLIB_CHECK(disc::IsTgc({tgc.data(), 4}) && !disc::IsTgc({tgc.data(), 3}));
    XSFLIB_CHECK(disc::ImageFormat(tgc) == "TGC" && disc::ContainerFormat(tgc).empty());
}

void TestRefusals()
{
    const TempFolder folder("disc_tgc_test");
    std::vector<uint8_t> short_file = TgcFile();
    short_file.resize(0x20);
    std::vector<uint8_t> fst_past_end = TgcFile();
    StoreBe32(fst_past_end, 0x10, 0x100000);
    std::vector<uint8_t> small_header = TgcFile();
    StoreBe32(small_header, 0x08, 0x10);
    const std::string damaged = "the TGC file is damaged";

    disc::GameFiles game;
    const std::optional<std::string> wii =
        disc::LoadGame(folder.Write("game.tgc", TgcFile()), game, {disc::Console::kWii, "xyz"});

    Check(wii.has_value(), "a program for Wii discs refuses a TGC file");
    Check(Outcome(folder.Write("short.tgc", short_file)) == damaged, "a TGC file that ends in its header");
    Check(Outcome(folder.Write("fst.tgc", fst_past_end)) == damaged, "a table past the file's end");
    Check(Outcome(folder.Write("header.tgc", small_header)) == damaged, "a header smaller than its fields");
    Check(Outcome(folder.Write("before.tgc", TgcFile(kFilesOnDisc - 0x10))) == damaged,
          "a file before the first of the files");
    Check(Outcome(folder.Write("past.tgc", TgcFile(kFilesOnDisc, 0x10000))) == damaged, "a file past the file's end");
}

} // namespace

int main()
{
    TestGame();
    TestFormats();
    TestRefusals();

    return xsflib::testing::Summary("disc tgc");
}
