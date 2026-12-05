// SPDX-License-Identifier: MIT

// Krawall on the DS: a port of the modified build to the ARM9, with a software mixer that the SDK's sound driver plays
// on two channels. The game keeps each module in a packed music file (`.mus`) and each sample in a file of its own
// (`.sfx`), in a folder of the file system. A game's row gives the addresses of its routines and tables. The image
// gives the bytes that the player reads: the ARM9 binary, and the samples and the module that the game's loaders place
// in main memory. NtrPlayer is the model of the player with the DS's mixer.

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/mixer.h"
#include "ntdlib/krawall/module.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/main_memory.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/sound.h"

namespace ntdlib::krawall
{

// The DS's mixer: its channels, the samples of a call of its worker, and its records. The SDK's stream has a buffer of
// 576 16-bit samples on each side, the left on channel 1 and the right on channel 3, and calls the worker for each
// half. Each channel's timer counts at half the system clock and plays a sample each 0x400 counts: 16,364.249 samples a
// second. A capture unit on each buffer writes the output of the sound unit's mixer behind each sample that its channel
// plays. The SDK's stream keeps channels 1 and 3 out of that mixer, and no other channel plays: the capture writes 0.
// The player's steps and ticks count kLibraryMixRate samples a second. The music therefore plays 0.12 % slower and 2.1
// cents lower than at that rate.
constexpr int kNtrMixChannels = 32;
constexpr int kNtrFrameSamples = 288;
constexpr uint32_t kNtrStreamTimer = 0x400;
constexpr double kNtrOutputRate = ntdlib::ntr::kSystemClockHz / 2.0 / kNtrStreamTimer;
constexpr MixRecordLayout kNtrMixRecord = {.sfx = 0x23, .loop_from = 0x24, .sample = 0x28};

// A DS game with Krawall. Each version of a game has a row. The addresses are in the ARM9 binary.
struct NtrGame
{
    const char* code = ""; // the game code of the cartridge's header
    int version = 0;       // the version byte of the header

    // Words of the ARM9 binary (overlay -1). They tell the game's version from another build.
    std::array<ntdlib::ntr::GameWord, 4> words = {};

    // The game's routine that plays a music file: (name, loop). It stops the music, loads the file, and calls
    // krapPlay() in loop mode for a loop of 1 and in the jingle mode for 0. The start of the game's main loop is where
    // a call of it returns.
    uint32_t play_music = 0;
    uint32_t main_loop = 0;

    // The stream's callback: the SDK's stream calls it for each half of its buffers, and it calls the mixer's worker
    // for that half on both sides.
    uint32_t stream_callback = 0;

    // The table of the samples' file names, a word each, and the halfword with their count. A music file lists its
    // samples by their numbers in that table.
    uint32_t sample_names = 0;
    uint32_t sample_count = 0;

    // The player's tables (PlayerInfo).
    uint32_t sine = 0;
    uint32_t ramp = 0;
    uint32_t square = 0;
    uint32_t random = 0;
    uint32_t periods = 0;
    uint32_t fine_tunes = 0;
    uint32_t linear = 0;

    // The game's settings: kragInit(stereo), kramQualityMode(), kramSetMasterVol() and the music volume of
    // krapSetMusicVol() from the options' default.
    bool stereo = true;
    uint8_t quality = 0;
    uint32_t master_volume = 0;
    uint32_t music_volume = 128;
};

// Returns the rows of the games, each version of a game after the one before.
std::span<const NtrGame> NtrGames();

// Returns the row of the game in `rom`, or nothing if no row matches its game code, version and code.
std::optional<NtrGame> FindNtrGame(const ntdlib::ntr::Rom& rom);

// The folder of the music files and the samples, as the game names it. The file system's names match it without
// regard to case.
inline constexpr const char* kNtrSoundFolder = "sound";

// A music file of the game.
struct NtrMusicFile
{
    uint32_t id = 0;
    std::string path;
    std::string name; // the file's name without its folder and extension, such as 1_Menu

    // The file's name in the sound folder, with its extension, such as 1_Menu.mus: the name that the game's play
    // routine takes.
    std::string file_name;
};

// Returns the game's music files: the files that end in .mus in the sound folder. They come in the order of the number
// that starts each name, then by name: 1_Menu, 2_EggIsland, 2a_EggIsland_HurryUp, 3_GreenHill and on to 15_EndGame.
// The names without a number come after them, by name.
std::vector<NtrMusicFile> FindNtrMusicFiles(const ntdlib::ntr::Rom& rom);

// Returns the file of sample `number` that the game's table names, or nothing if the table has no such entry or the
// file system has no such file.
std::optional<uint32_t> NtrSampleFile(const ntdlib::ntr::Rom& rom, const NtrGame& game, uint32_t number);

// The points past a sample's count that the game's loader reads (LoadNtrSample()).
constexpr uint32_t kNtrExtraPoints = 70;

// The bytes of a sample file that the game's loader places in memory. The file starts with the modified build's 18
// bytes of a sample's header (kSampleLoopLength to kSampleInterpolate, with the points' count at kSampleEnd), and a
// byte that the loader leaves out. The loader reads the header and the byte, then `(count + 70) & ~1` points from the
// file's byte 19 to the buffer's byte 18, over that byte. Its buffer is a byte longer than it reads. The last byte
// stays as the heap left it: 0 here. Bit 0 of the byte at kSampleInterpolate selects a 4-bit ADPCM that the loader
// decodes. Throws xsflib::FormatError for a file that is too short or that sets that bit: no file of the game does.
std::vector<uint8_t> LoadNtrSample(std::span<const uint8_t> file);

// Where an image places what the game's loaders place: the game's table of samples (a word for each sample's
// address), each sample by its number (0 for a sample that the image leaves out), and the module's unpacked data. The
// samples' places don't depend on the music file.
struct NtrLayout
{
    uint32_t sample_table = 0;
    std::vector<uint32_t> samples;
    uint32_t module_data = 0;
};

// The first address that DefaultNtrLayout() gives: past the ARM9 binary's data in main memory. The check against it
// covers only the binary's bytes. The image contains no BSS, and the model keeps its state outside the image.
constexpr uint32_t kNtrDataBase = 0x02100000;

// The memory that the player reads for a music file: from the start of main memory, the ARM9 binary, and the samples
// and the module that the game's loaders place.
struct NtrImage
{
    std::vector<uint8_t> bytes; // from ntr::kMainMemory
    PlayerInfo info;            // the tables, the game's settings, and the module as a piece that plays in loop mode
    uint32_t module = 0;        // the module's header

    xsflib::MappedBytes View() const
    {
        return xsflib::MappedBytes(bytes, ntdlib::ntr::kMainMemory);
    }
};

// Returns a layout for every music file of the game: the table at kNtrDataBase, every sample that the table names and
// the file system has after it, in the order of their numbers, and the module's data after them, each on a multiple of
// 4. A sample then has one address in every image, and one set of instruments can serve every piece. Throws
// xsflib::FormatError when the ARM9 binary reaches kNtrDataBase, or the samples pass the end of main memory.
NtrLayout DefaultNtrLayout(const ntdlib::ntr::Rom& rom, const NtrGame& game);

// Builds the image of the music file `music` of the game in `rom`, as `layout` places the samples and the module: each
// sample that the layout places and the file system has, loaded as the game's loader loads it, and the module, unpacked
// and placed as the game's loader places it. The image's rate is kNtrOutputRate. Throws xsflib::FormatError for a
// music file that the game's loader can't read, a sample that the file lists and the table doesn't name, a layout
// without a place for a sample that the file lists, or a module that passes the end of main memory.
NtrImage BuildNtrImage(const ntdlib::ntr::Rom& rom, const NtrGame& game, std::span<const uint8_t> music,
                       const NtrLayout& layout);

// A model of Krawall playing a module on the DS: the player with the DS's mixer. Each Frame() is a call of the mixer's
// worker for 288 samples.
class NtrPlayer : public MixerPlayer
{
public:
    // Starts `song` as krapPlay() does. Keeps `image` and a reference to `info`. Both have to outlive the player.
    // Throws std::invalid_argument for a quality mode that ramps a stopped note down: the model doesn't play the DS's
    // ramp.
    NtrPlayer(xsflib::MappedBytes image, const PlayerInfo& info, const ModuleSong& song);

    // The output: a channel's points times its side's volume, as 16-bit samples, where 128 is full scale.
    double OutputScale() const override
    {
        return 0.5;
    }

    // Returns mixer channel `m`'s record, laid out as the game keeps it.
    std::vector<uint8_t> MixRecord(const MixChannel& m) const
    {
        return MixRecordOf(m, kNtrMixRecord);
    }

    // From the next frame on, mixes the output as the mixer's worker does when `on`: Frame() then leaves the frame's
    // 16-bit samples in LeftOutput() and RightOutput(), as the half of the stream's buffers that the worker fills.
    void MixOutput(bool on);

    const std::vector<int16_t>& LeftOutput() const
    {
        return output_[0];
    }

    const std::vector<int16_t>& RightOutput() const
    {
        return output_[1];
    }

    void Frame() override;

protected:
    // The DS's division unit, in its mode of 32 bits by 32.
    std::pair<int32_t, int32_t> Divide(int32_t n, int32_t d) const override;

    // Turns the sums of the last Mix() into the frame's 16-bit samples. The worker converts 4 samples at a time. Where
    // no channel played at a volume above 0, it clears as many bytes as it mixed samples: the first half of the
    // samples. Every sample that the worker leaves contains the 0 that the capture wrote.
    void Convert(uint32_t amount) override;

private:
    // The frame's samples on each side, and the first sample of the next Mix().
    std::array<std::vector<int16_t>, 2> output_;
    uint32_t at_ = 0;
};

} // namespace ntdlib::krawall
