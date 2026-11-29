// SPDX-License-Identifier: MIT

// Tests of n-Space's music system for the DS (ntdlib/nspace/song.h, player.h, driver.h and game.h), on music banks,
// sound archives, cartridge images, file packs and code that the tests build. The expected playlists follow the rule of
// the game's callback that player.h gives: each ref plays its plays, at least once, then the next, and the loop ref
// follows the last. The expected samples are the streams' samples in that order, in 16-bit PCM.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/nspace/driver.h"
#include "ntdlib/nspace/game.h"
#include "ntdlib/nspace/player.h"
#include "ntdlib/nspace/song.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/sdat/files.h"
#include "ntdlib/sdat/formats.h"
#include "ntdlib/testing/nds_files.h"
#include "ntdlib/testing/nspace_files.h"
#include "ntdlib/testing/sdat_files.h"

using xsflib::testing::ErrorOf;

namespace
{

namespace nspace = ntdlib::nspace;
namespace sdat = ntdlib::sdat;
namespace sdat_files = ntdlib::testing::sdat_files;
using ntdlib::testing::nspace_files::Bank;
using ntdlib::testing::nspace_files::CodeOf;
using ntdlib::testing::nspace_files::StreamItem;
namespace nds_files = ntdlib::testing::nds_files;
using Bytes = std::vector<uint8_t>;

// Three songs: a cue that loops on a silent stream, a song of runs with a loop in the middle, and a song of one
// looping stream.
const std::vector<nspace::Song> kSongs = {
    {nspace::NameHash("Cue"), 0, 2, 1, 127},
    {nspace::NameHash("Theme"), 2, 3, 1, 127},
    {nspace::NameHash("Menu"), 5, 1, 0, 127},
};
const std::vector<nspace::SongRef> kRefs = {{0, 1}, {2, 1}, {0, 2}, {1, 0}, {0, 3}, {1, 1}};

void TestNameHash()
{
    XSFLIB_CHECK(nspace::NameHash("") == 0);
    XSFLIB_CHECK(nspace::NameHash("A") == 65);
    XSFLIB_CHECK(nspace::NameHash("ABC") == 64578);
    XSFLIB_CHECK(nspace::NameHash("A_1") == 65 * 31 * 31 + 95 * 31 + 49);
    // The sum runs past 32 bits and wraps.
    XSFLIB_CHECK(nspace::NameHash("DIGITALMUSIC.SMB") == 0xC9AFD2C7);

    // A letter hashes in upper case.
    XSFLIB_CHECK(nspace::NameHash("abc") == 64578);
    XSFLIB_CHECK(nspace::NameHash("DigitalMusic.smb") == 0xC9AFD2C7);

    // A character followed by one of O to X hashes like the next character followed by a digit: 76 * 31 + 79 and
    // 77 * 31 + 48 are both 2435.
    XSFLIB_CHECK(nspace::NameHash("LO") == 2435 && nspace::NameHash("M0") == 2435);
}

void TestBank()
{
    const nspace::MusicBank bank = nspace::MusicBank::Parse(Bank(kSongs, kRefs));
    XSFLIB_CHECK(bank.version == 2);
    XSFLIB_CHECK(bank.songs == kSongs);
    XSFLIB_CHECK(bank.refs == kRefs);

    const nspace::Song* theme = bank.Find(nspace::NameHash("Theme"));
    XSFLIB_CHECK(theme == &bank.songs[1]);
    XSFLIB_CHECK(bank.Find(nspace::NameHash("Credits")) == nullptr);
    const std::span<const nspace::SongRef> refs = bank.RefsOf(*theme);
    XSFLIB_CHECK(refs.size() == 3 && refs[0] == (nspace::SongRef{0, 2}) && refs[2] == (nspace::SongRef{0, 3}));
}

void TestBankRefusals()
{
    using nspace::MusicBank;

    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([] { MusicBank::Parse(Bank(kSongs, kRefs, 1)); }) ==
                 "music bank version 1, not 2");

    Bytes cut = Bank(kSongs, kRefs);
    cut.resize(cut.size() - 4);
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { MusicBank::Parse(cut); }).empty());

    std::vector<nspace::Song> past = kSongs;
    past[2].ref_count = 2;
    std::vector<nspace::SongRef> many = kRefs;
    many[3].plays = 1001;
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { MusicBank::Parse(Bank(kSongs, many)); }) ==
                 "ref 3 plays 1001 times");

    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { MusicBank::Parse(Bank(past, kRefs)); }) ==
                 "song 2 has refs past the table");
}

void TestPlaylists()
{
    const nspace::MusicBank bank = nspace::MusicBank::Parse(Bank(kSongs, kRefs));

    XSFLIB_CHECK(nspace::PlaylistOf(bank, bank.songs[0]) == (nspace::Playlist{{0, 2}, 1}));
    // Stream 0 plays twice, stream 1 once for its plays of 0, and stream 0 three times. The loop starts at the second
    // ref.
    XSFLIB_CHECK(nspace::PlaylistOf(bank, bank.songs[1]) == (nspace::Playlist{{0, 0, 1, 0, 0, 0}, 2}));
    XSFLIB_CHECK(nspace::PlaylistOf(bank, bank.songs[1], true) == (nspace::Playlist{{1, 0, 0, 0}, 0}));
    XSFLIB_CHECK(nspace::PlaylistOf(bank, bank.songs[2]) == (nspace::Playlist{{1}, 0}));

    nspace::Song loop_past = bank.songs[1];
    loop_past.loop_ref = 3;
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { nspace::PlaylistOf(bank, loop_past); }) ==
                 "the song has no refs, or a loop ref past them");
    nspace::Song empty = bank.songs[1];
    empty.ref_count = 0;
    XSFLIB_CHECK(!ErrorOf<xsflib::FormatError>([&] { nspace::PlaylistOf(bank, empty); }).empty());
}

std::vector<int16_t> Ramp(std::size_t count, int start, int step)
{
    std::vector<int16_t> samples;
    for (std::size_t i = 0; i < count; i++)
    {
        samples.push_back(static_cast<int16_t>(start + step * static_cast<int>(i)));
    }

    return samples;
}

// Stream 0: 5 mono samples. Stream 1: 3 mono samples. Stream 2: 4 stereo samples of silence. Stream 3: 2 mono
// samples at another rate.
Bytes Archive()
{
    const std::vector<std::vector<int16_t>> zero = {Ramp(5, 1000, -300)};
    const std::vector<std::vector<int16_t>> one = {Ramp(3, -7, 2)};
    const std::vector<std::vector<int16_t>> two = {Ramp(4, 0, 0), Ramp(4, 0, 0)};
    const std::vector<std::vector<int16_t>> three = {Ramp(2, 5, 5)};

    sdat_files::Archive spec;
    spec.files = {sdat::EncodeStream(zero, 16364, sdat::WaveEncoding::kPcm16, std::nullopt),
                  sdat::EncodeStream(one, 16364, sdat::WaveEncoding::kPcm16, 0),
                  sdat::EncodeStream(two, 16364, sdat::WaveEncoding::kPcm16, std::nullopt),
                  sdat::EncodeStream(three, 22767, sdat::WaveEncoding::kPcm16, std::nullopt)};
    spec.items[7] = {StreamItem(0), StreamItem(1), StreamItem(2), StreamItem(3)};

    return sdat_files::SoundArchive(spec);
}

std::vector<int16_t> Joined(const std::vector<std::vector<int16_t>>& parts)
{
    std::vector<int16_t> joined;
    for (const std::vector<int16_t>& part : parts)
    {
        joined.insert(joined.end(), part.begin(), part.end());
    }

    return joined;
}

void TestRenders()
{
    const Bytes bytes = Archive();
    const sdat::Archive archive = sdat::Archive::Parse(bytes);
    const nspace::MusicBank bank = nspace::MusicBank::Parse(Bank(kSongs, kRefs));

    const nspace::Playlist theme = nspace::PlaylistOf(bank, bank.songs[1]);
    XSFLIB_CHECK(nspace::LengthOf(archive, theme) == (nspace::SongLength{16364, 10, 18}));
    const nspace::SongAudio theme_audio = nspace::RenderSong(archive, theme);
    const std::vector<int16_t> zero = Ramp(5, 1000, -300);
    const std::vector<int16_t> one = Ramp(3, -7, 2);
    XSFLIB_CHECK(theme_audio.sample_rate == 16364 && theme_audio.channels.size() == 1);
    XSFLIB_CHECK(theme_audio.channels[0] == Joined({zero, zero, one, zero, zero, zero}));
    XSFLIB_CHECK(theme_audio.loop_start == 10 && !theme_audio.silent_loop);

    // The cue's mono stream plays at half its level on both channels of the song, which the silent stereo stream makes
    // stereo. The loop is silent.
    const nspace::Playlist cue = nspace::PlaylistOf(bank, bank.songs[0]);
    XSFLIB_CHECK(nspace::LengthOf(archive, cue) == (nspace::SongLength{16364, 5, 4}));
    const nspace::SongAudio cue_audio = nspace::RenderSong(archive, cue);
    const std::vector<int16_t> half = {500, 350, 200, 50, -100};
    XSFLIB_CHECK(cue_audio.channels.size() == 2);
    XSFLIB_CHECK(cue_audio.channels[0] == Joined({half, Ramp(4, 0, 0)}) &&
                 cue_audio.channels[1] == cue_audio.channels[0]);
    XSFLIB_CHECK(cue_audio.loop_start == 5 && cue_audio.silent_loop);

    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { nspace::RenderSong(archive, {{0, 3}, 0}); }) ==
                 "the song's streams play at different rates");
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { nspace::LengthOf(archive, {{4}, 0}); }) ==
                 "the sound archive has no stream 4");
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { nspace::RenderSong(archive, {}); }) ==
                 "the playlist has no streams, or a loop past them");
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { nspace::RenderSong(archive, {{0, 1}, 2}); }) ==
                 "the playlist has no streams, or a loop past them");
}

// A file pack of `files` in the directory "sounds", after one empty directory, with the names in lower case.
struct Pack
{
    Bytes info;
    Bytes names;
    Bytes data;
};

Pack PackOf(const std::vector<std::pair<std::string, Bytes>>& files)
{
    std::vector<std::string> entries = {"", "sounds"};
    for (const auto& file : files)
    {
        entries.push_back(file.first);
    }

    Pack pack;
    pack.info = {'N', 'R', 'F', '0', 2, 0, 2, 0};
    xsflib::AppendLe32(pack.info, 0); // the root: first subdirectory 1, one subdirectory, no file
    pack.info.insert(pack.info.end(), {1, 0, 1, 0, 0, 0, 0, 0});
    xsflib::AppendLe32(pack.info, nspace::NameHash("SOUNDS")); // "sounds": no subdirectory, every file
    pack.info.insert(pack.info.end(), {0, 0, 0, 0, 0, 0, static_cast<uint8_t>(files.size()), 0});
    for (const auto& [name, bytes] : files)
    {
        xsflib::AppendLe32(pack.info, nspace::NameHash(name));
        xsflib::AppendLe32(pack.info, static_cast<uint32_t>(pack.data.size()));
        xsflib::AppendLe32(pack.info, static_cast<uint32_t>(bytes.size()));
        pack.data.insert(pack.data.end(), bytes.begin(), bytes.end());
    }

    Bytes strings;
    for (const std::string& entry : entries)
    {
        xsflib::AppendLe32(pack.names, static_cast<uint32_t>(entries.size() * 4 + strings.size()));
        strings.insert(strings.end(), entry.begin(), entry.end());
        strings.push_back(0);
    }
    pack.names.insert(pack.names.end(), strings.begin(), strings.end());

    return pack;
}

void TestPack()
{
    const Pack pack = PackOf({{"digitalmusic.smb", {1, 2, 3}}, {"sound_all.sdat", {4, 5}}});
    const nspace::FilePack parsed = nspace::FilePack::Parse(pack.info, pack.names, pack.data);
    XSFLIB_CHECK(parsed.files.size() == 2);
    XSFLIB_CHECK(parsed.files[1] == (nspace::PackFile{"sound_all.sdat", nspace::NameHash("SOUND_ALL.SDAT"), 3, 2}));
    const nspace::PackFile* bank = parsed.Find("DigitalMusic.smb");
    XSFLIB_CHECK(bank == &parsed.files[0]);
    XSFLIB_CHECK(std::ranges::equal(parsed.FileData(*bank), Bytes{1, 2, 3}));
    XSFLIB_CHECK(parsed.Find("sound_all.sd") == nullptr);

    // The lookup goes by the hash, as the game's does, not by the pack's spelling of the name.
    nspace::FilePack renamed = parsed;
    renamed.files[0].name = "other";
    XSFLIB_CHECK(renamed.Find("DIGITALMUSIC.SMB") == &renamed.files[0]);

    Bytes short_data = pack.data;
    short_data.pop_back();
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { nspace::FilePack::Parse(pack.info, pack.names, short_data); }) ==
                 "the pack's file sound_all.sdat runs past the end of its data");
    Bytes other = pack.info;
    other[3] = '1';
    XSFLIB_CHECK(ErrorOf<xsflib::FormatError>([&] { nspace::FilePack::Parse(other, pack.names, pack.data); }) ==
                 "not a file pack");
}

void TestFindFiles()
{
    const Bytes bank = Bank(kSongs, kRefs);
    const Bytes archive = Archive();

    nds_files::Image spec;
    spec.files = {{"Sounds/DigitalMusic.smb", bank}, {"Sounds/Sound_All.sdat", archive}, {"Sounds/Sound_All.sd", {9}}};
    const Bytes image = nds_files::BuildImage(spec).first;
    const std::optional<nspace::DriverInfo> files = nspace::FindDriver(ntdlib::ntr::Rom::Parse(image));
    XSFLIB_CHECK(files && std::ranges::equal(files->bank_file, bank) &&
                 std::ranges::equal(files->sound_archive, archive));
    XSFLIB_CHECK(files && std::ranges::equal(files->definitions, Bytes{9}));
    XSFLIB_CHECK(files && files->bank.songs == kSongs && files->bank.refs == kRefs);
    XSFLIB_CHECK(nspace::SongName(kSongs[0]) == "0x00010613");

    // The names in the data, in upper case: a word inside a longer one doesn't count, and a word without a letter or of
    // 2 characters is no name.
    const std::string_view text = "level=theme;MENU Cue2 xCUE THEME";
    const std::vector<std::string> names =
        nspace::FindSongNames(std::span(reinterpret_cast<const uint8_t*>(text.data()), text.size()),
                              nspace::MusicBank{2,
                                                {{nspace::NameHash("THEME"), 0, 1, 0, 127},
                                                 {nspace::NameHash("CUE"), 0, 1, 0, 127},
                                                 {nspace::NameHash("123"), 0, 1, 0, 127},
                                                 {nspace::NameHash("MENU"), 0, 1, 0, 127}},
                                                {{0, 1}}});
    XSFLIB_CHECK((names == std::vector<std::string>{"THEME", "", "", "MENU"}));

    const Pack pack = PackOf({{"digitalmusic.smb", bank}, {"sound_all.sdat", archive}});
    nds_files::Image packed;
    packed.files = {{"FileData.bin", pack.data}, {"FileInfo.bin", pack.info}, {"FileNames.bin", pack.names}};
    const Bytes packed_image = nds_files::BuildImage(packed).first;
    const std::optional<nspace::DriverInfo> packed_files = nspace::FindDriver(ntdlib::ntr::Rom::Parse(packed_image));
    XSFLIB_CHECK(packed_files && std::ranges::equal(packed_files->bank_file, bank));
    XSFLIB_CHECK(packed_files && std::ranges::equal(packed_files->sound_archive, archive));
    XSFLIB_CHECK(packed_files && packed_files->definitions.empty());

    nds_files::Image without;
    without.files = {{"Sounds/Sound_All.sdat", archive}};
    const Bytes without_image = nds_files::BuildImage(without).first;
    XSFLIB_CHECK(!nspace::FindDriver(ntdlib::ntr::Rom::Parse(without_image)));
}

void TestFindNamesInImage()
{
    const nspace::MusicBank bank{2,
                                 {{nspace::NameHash("THEME"), 0, 1, 0, 127},
                                  {nspace::NameHash("MENU"), 0, 1, 0, 127},
                                  {nspace::NameHash("CREDITS"), 0, 1, 0, 127},
                                  {nspace::NameHash("LOSE"), 0, 1, 0, 127}},
                                 {{0, 1}}};
    nds_files::Image spec;
    const std::string_view code = "play Theme; M0SE;";
    std::ranges::copy(code, spec.arm9.begin() + 0x10);
    const std::string_view level = "THEME MENU LOSE";
    spec.files = {{"level.txt", Bytes(level.begin(), level.end())}};
    const Bytes image = nds_files::BuildImage(spec).first;

    const std::vector<std::string> names = nspace::FindSongNames(ntdlib::ntr::Rom::Parse(image), bank);

    // The ARM9 binary comes before the files. Its word M0SE hashes as LOSE does (TestNameHash), and the song gets that
    // word.
    XSFLIB_CHECK((names == std::vector<std::string>{"THEME", "MENU", "", "M0SE"}));
}

void TestGames()
{
    const std::span<const nspace::Game> games = nspace::Games();
    XSFLIB_CHECK(games.size() == 4);
    for (const nspace::Game& game : games)
    {
        XSFLIB_CHECK(nspace::GameOf(game.code, CodeOf(game)) == &game);
    }

    // Blood Stone's row. Tony Hawk's Motion's routines are Thumb code, with bit 0 of their addresses set.
    const nspace::Game& blood_stone = games[1];
    XSFLIB_CHECK(blood_stone.code == "BJBE" && blood_stone.play_song.address == 0x0203C32C &&
                 blood_stone.callback.address == 0x0203BE4C && blood_stone.command_runner.address == 0x0203C04C);
    XSFLIB_CHECK(games[2].code == "CTWE" && (games[2].callback.address & 1) == 1);

    // The menu's call of PlaySong and the frame's time, read in runs of Call of Duty 4 and Blood Stone only.
    XSFLIB_CHECK(games[0].menu_fade == 500000 && games[0].menu_drop == 0xFFFFFFFF && games[0].frame_time == 16715);
    XSFLIB_CHECK(blood_stone.menu_fade == 500000 && blood_stone.menu_drop == 0 && blood_stone.frame_time == 16715);
    XSFLIB_CHECK(games[2].frame_time == 0 && games[3].frame_time == 0);

    // Another game, a word that differs, another state and code that ends before a routine give no row.
    const ntdlib::ntr::LoadedCode code = CodeOf(blood_stone);
    XSFLIB_CHECK(nspace::GameOf("ATST", code) == nullptr);
    XSFLIB_CHECK(nspace::GameOf("YCOE", code) == nullptr);
    for (const uint32_t address : {blood_stone.play_song.address + 4, blood_stone.command_runner.address,
                                   blood_stone.callback.address + 4, blood_stone.state_literal})
    {
        ntdlib::ntr::LoadedCode changed = code;
        changed.bytes[address - code.address] ^= 1;
        XSFLIB_CHECK(nspace::GameOf("BJBE", changed) == nullptr);
    }
    ntdlib::ntr::LoadedCode cut = code;
    cut.bytes.resize(blood_stone.play_song.address + 6 - code.address);
    XSFLIB_CHECK(nspace::GameOf("BJBE", cut) == nullptr);
    XSFLIB_CHECK(nspace::GameOf("BJBE", ntdlib::ntr::LoadedCode{}) == nullptr);

    // An image: its game code and its ARM9 binary.
    nds_files::Image spec;
    spec.game_code = "BJBE";
    spec.arm9 = code.bytes;
    const Bytes image = nds_files::BuildImage(spec).first;
    XSFLIB_CHECK(nspace::GameOf(ntdlib::ntr::Rom::Parse(image)) == &blood_stone);
    spec.game_code = "ATST";
    const Bytes other = nds_files::BuildImage(spec).first;
    XSFLIB_CHECK(nspace::GameOf(ntdlib::ntr::Rom::Parse(other)) == nullptr);
}

} // namespace

int main()
{
    TestNameHash();
    TestBank();
    TestBankRefusals();
    TestPlaylists();
    TestRenders();
    TestPack();
    TestFindFiles();
    TestFindNamesInImage();
    TestGames();

    return xsflib::testing::Summary("n-Space's music system");
}
