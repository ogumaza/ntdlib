// SPDX-License-Identifier: MIT

#include "ntdlib/krawall/ntr.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "xsflib/ascii.h"
#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/mapped_bytes.h"
#include "xsflib/text.h"

#include "ntdlib/krawall/build.h"
#include "ntdlib/krawall/mixer.h"
#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/music_file.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/divider.h"
#include "ntdlib/ntr/main_memory.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/rounding.h"

namespace ntdlib::krawall
{

namespace
{

// M&M's Break 'Em (DSI Games, 2006), version 0. Version 1 adds 0x74 bytes of boot code at 0x02018530. They move
// everything after them 0x80 higher. Its sound code is the same, instruction for instruction.
NtrGame BreakEm(int version, uint32_t shift)
{
    NtrGame g;
    g.code = "A2VE";
    g.version = version;

    // The literals of the play routine, the sample loader and the mixer's worker: addresses that move with the code.
    g.words = {{
        {.address = 0x0201E754 + shift, .value = 0x02071A08 + shift},
        {.address = 0x0201F008 + shift, .value = 0x02064848 + shift},
        {.address = 0x02020B14 + shift, .value = 0x0205C52C + shift},
        {.address = 0x02020FF8 + shift, .value = 0x020728DC + shift},
    }};

    g.play_music = 0x0201E6E8 + shift;
    g.main_loop = 0x020266BC + shift;
    g.stream_callback = 0x0201E9D8 + shift;
    g.sample_names = 0x02064848 + shift;
    g.sample_count = 0x02058EB4 + shift;

    // The waves' table at 0x0205C538 lists the sine, the ramp, the square and the random wave.
    g.sine = 0x02057090 + shift;
    g.ramp = 0x02057210 + shift;
    g.square = 0x02057190 + shift;
    g.random = 0x02057110 + shift;
    g.periods = 0x02057290 + shift;
    g.fine_tunes = 0x02057010 + shift;
    g.linear = 0x02057380 + shift;

    // The sound's set-up (0x0201E7EC) calls kragInit(1) and kramQualityMode(0x22). The main function then calls
    // kramSetMasterVol(0x400FF) and krapSetMusicVol(128), the default of the options at 0x0205C2E0.
    g.stereo = true;
    g.quality = 0x22;
    g.master_volume = 0x400FF;
    g.music_volume = 128;

    return g;
}

const std::array<NtrGame, 2> kNtrGames = {BreakEm(0, 0), BreakEm(1, 0x80)};

// The bytes of a sample file before its points.
constexpr uint32_t kSampleFileHeader = kSamplePoints + 1;

// The flag at kSampleInterpolate that selects the loader's 4-bit ADPCM.
constexpr uint8_t kSampleAdpcm = 1;

// The end of main memory.
constexpr uint64_t kMainMemoryEnd = uint64_t(ntdlib::ntr::kMainMemory) + ntdlib::ntr::kMainMemorySize;

// Returns the string at `address` of `code`, up to its 0 or the end of the code.
std::string StringAt(const ntdlib::ntr::LoadedCode& code, uint32_t address)
{
    return xsflib::Reader(code.bytes).CString(address - code.address, code.bytes.size());
}

// Returns the file `name` in the sound folder, matched without regard to case as the DS's file system matches it.
std::optional<uint32_t> SoundFile(const ntdlib::ntr::Rom& rom, std::string_view name)
{
    const std::string wanted = xsflib::AsciiLower(std::string(kNtrSoundFolder) + "/" + std::string(name));
    for (const ntdlib::ntr::RomFile& file : rom.Files())
    {
        if (xsflib::AsciiLower(file.path) == wanted)
        {
            return file.id;
        }
    }

    return std::nullopt;
}

// Writes `bytes` at `address` of the image. The image grows to fit them.
void Place(std::vector<uint8_t>& image, uint32_t address, std::span<const uint8_t> bytes)
{
    const size_t at = address - ntdlib::ntr::kMainMemory;
    if (image.size() < at + bytes.size())
    {
        image.resize(at + bytes.size(), 0);
    }

    std::copy(bytes.begin(), bytes.end(), image.begin() + std::ptrdiff_t(at));
}

// Returns the samples that a music file lists: a byte of their count, then a byte for each sample's number.
std::vector<uint32_t> ListedSamples(std::span<const uint8_t> music)
{
    if (music.empty() || music.size() < size_t(1) + music[0])
    {
        throw xsflib::FormatError("the music file's list of samples is cut short");
    }

    return std::vector<uint32_t>(music.begin() + 1, music.begin() + 1 + music[0]);
}

// Returns the count of samples that the game's table names: the halfword at `sample_count`.
uint32_t SampleCount(const ntdlib::ntr::LoadedCode& arm9, const NtrGame& game)
{
    return ntdlib::ntr::WordAt(arm9, game.sample_count).value_or(0) & 0xFFFF;
}

// Returns the file of sample `number` that the game's table names, or nothing.
std::optional<uint32_t> SampleFileOf(const ntdlib::ntr::Rom& rom, const ntdlib::ntr::LoadedCode& arm9,
                                     const NtrGame& game, uint32_t number)
{
    if (number >= SampleCount(arm9, game))
    {
        return std::nullopt;
    }

    const std::optional<uint32_t> name = ntdlib::ntr::WordAt(arm9, game.sample_names + 4 * number);
    if (!name)
    {
        return std::nullopt;
    }

    return SoundFile(rom, StringAt(arm9, *name));
}

// Returns the number that starts a music file's name, or nothing for a name that starts with no digit.
std::optional<uint32_t> NameNumber(const std::string& name)
{
    uint32_t number = 0;
    size_t digits = 0;
    while (digits < name.size() && digits < 9 && name[digits] >= '0' && name[digits] <= '9')
    {
        number = number * 10 + uint32_t(name[digits] - '0');
        digits++;
    }

    return digits ? std::optional<uint32_t>(number) : std::nullopt;
}

} // namespace

std::span<const NtrGame> NtrGames()
{
    return kNtrGames;
}

std::optional<NtrGame> FindNtrGame(const ntdlib::ntr::Rom& rom)
{
    const ntdlib::ntr::RomHeader& header = rom.Header();
    std::optional<ntdlib::ntr::LoadedCode> arm9;
    for (const NtrGame& game : kNtrGames)
    {
        if (header.game_code != game.code || header.version != game.version)
        {
            continue;
        }

        if (!arm9)
        {
            arm9 = ntdlib::ntr::Arm9Code(rom);
        }

        if (!ntdlib::ntr::MissingWord(*arm9, game.words))
        {
            return game;
        }
    }

    return std::nullopt;
}

std::vector<NtrMusicFile> FindNtrMusicFiles(const ntdlib::ntr::Rom& rom)
{
    const std::string folder = std::string(kNtrSoundFolder) + "/";
    std::vector<NtrMusicFile> files;
    for (const ntdlib::ntr::RomFile& file : rom.Files())
    {
        const std::string path = xsflib::AsciiLower(file.path);
        if (path.size() <= folder.size() + 4 || path.compare(0, folder.size(), folder) != 0 ||
            path.find('/', folder.size()) != std::string::npos || path.compare(path.size() - 4, 4, ".mus") != 0)
        {
            continue;
        }

        NtrMusicFile music;
        music.id = file.id;
        music.path = file.path;
        music.name = file.path.substr(folder.size(), file.path.size() - folder.size() - 4);
        music.file_name = file.path.substr(folder.size());
        files.push_back(std::move(music));
    }

    // The numbered names first, by their numbers, then the others. The names break the ties: 2_EggIsland comes before
    // 2a_EggIsland_HurryUp.
    const auto order = [](const NtrMusicFile& f)
    {
        const std::optional<uint32_t> number = NameNumber(f.name);
        return std::make_tuple(!number, number.value_or(0), xsflib::AsciiLower(f.name), f.id);
    };
    std::sort(files.begin(), files.end(),
              [&](const NtrMusicFile& a, const NtrMusicFile& b) { return order(a) < order(b); });

    return files;
}

std::optional<uint32_t> NtrSampleFile(const ntdlib::ntr::Rom& rom, const NtrGame& game, uint32_t number)
{
    return SampleFileOf(rom, ntdlib::ntr::Arm9Code(rom), game, number);
}

std::vector<uint8_t> LoadNtrSample(std::span<const uint8_t> file)
{
    if (file.size() < kSampleFileHeader)
    {
        throw xsflib::FormatError("the sample file is shorter than its header");
    }

    if (file[kSampleInterpolate] & kSampleAdpcm)
    {
        throw xsflib::FormatError("the sample file is in 4-bit ADPCM: the model reads only 8-bit points");
    }

    // The header, then the points from the file's byte 19 over the byte at kSamplePoints, and the buffer's last byte.
    const uint32_t points = (xsflib::LoadLe32(&file[kSampleEnd]) + kNtrExtraPoints) & ~1u;
    if (file.size() < kSampleFileHeader + uint64_t(points))
    {
        throw xsflib::FormatError("the sample file has fewer points than its loader reads");
    }

    std::vector<uint8_t> buffer(kSampleFileHeader + points, 0);
    std::copy(file.begin(), file.begin() + kSamplePoints, buffer.begin());
    std::copy(file.begin() + kSampleFileHeader, file.begin() + kSampleFileHeader + points,
              buffer.begin() + kSamplePoints);

    return buffer;
}

NtrLayout DefaultNtrLayout(const ntdlib::ntr::Rom& rom, const NtrGame& game)
{
    const ntdlib::ntr::LoadedCode arm9 = ntdlib::ntr::Arm9Code(rom);
    if (arm9.address + uint64_t(arm9.bytes.size()) > kNtrDataBase)
    {
        throw xsflib::FormatError("the ARM9 binary overlaps the samples' place at " +
                                  xsflib::Hex(kNtrDataBase, 8, true));
    }

    // Every sample that the table names and the file system has, in the order of the numbers.
    const uint32_t count = SampleCount(arm9, game);
    NtrLayout layout;
    layout.sample_table = kNtrDataBase;
    layout.samples.assign(count, 0);
    uint64_t next = kNtrDataBase + 4 * uint64_t(count);
    for (uint32_t number = 0; number < count; number++)
    {
        const std::optional<uint32_t> file = SampleFileOf(rom, arm9, game, number);
        if (!file)
        {
            continue;
        }

        layout.samples[number] = uint32_t(next);
        next = ntdlib::AlignUp(next + LoadNtrSample(rom.FileData(*file)).size(), uint64_t(4));
        if (next > kMainMemoryEnd)
        {
            throw xsflib::FormatError("the game's samples pass the end of main memory");
        }
    }

    layout.module_data = uint32_t(next);

    return layout;
}

NtrImage BuildNtrImage(const ntdlib::ntr::Rom& rom, const NtrGame& game, std::span<const uint8_t> music,
                       const NtrLayout& layout)
{
    NtrImage image;

    // The ARM9 binary as the console runs it (UncompressedArm9).
    const ntdlib::ntr::LoadedCode arm9{.address = rom.Header().arm9.ram_address,
                                       .bytes = ntdlib::ntr::UncompressedArm9(rom)};
    Place(image.bytes, arm9.address, arm9.bytes);

    // The samples that the file lists have to be in the game's table and in the layout.
    for (const uint32_t number : ListedSamples(music))
    {
        if (!SampleFileOf(rom, arm9, game, number))
        {
            throw xsflib::FormatError("the music file lists sample " + std::to_string(number) +
                                      " that the game's table doesn't name");
        }

        if (number >= layout.samples.size() || layout.samples[number] == 0)
        {
            throw xsflib::FormatError("the layout has no place for sample " + std::to_string(number));
        }
    }

    // Each sample that the layout places, and the table's entry for it.
    for (uint32_t number = 0; number < layout.samples.size(); number++)
    {
        const std::optional<uint32_t> file =
            layout.samples[number] != 0 ? SampleFileOf(rom, arm9, game, number) : std::nullopt;
        if (!file)
        {
            continue;
        }

        std::array<uint8_t, 4> entry = {};
        xsflib::StoreLe32(entry.data(), layout.samples[number]);
        Place(image.bytes, layout.sample_table + 4 * number, entry);
        Place(image.bytes, layout.samples[number], LoadNtrSample(rom.FileData(*file)));
    }

    // The module, unpacked and placed as the game's loader places it.
    MusicFile unpacked;
    if (!ReadMusicFile(xsflib::MappedBytes(music, 0), 0, unpacked))
    {
        throw xsflib::FormatError("the music file can't be unpacked");
    }

    if (layout.module_data + uint64_t(unpacked.data.size()) > kMainMemoryEnd)
    {
        throw xsflib::FormatError("the module passes the end of main memory");
    }

    PlaceModule(unpacked, layout.module_data);
    Place(image.bytes, layout.module_data, unpacked.data);
    image.module = layout.module_data + unpacked.module;

    PlayerInfo& info = image.info;
    info.build = Build::kModified;
    info.samples = layout.sample_table;
    info.sine = game.sine;
    info.ramp = game.ramp;
    info.square = game.square;
    info.random = game.random;
    info.periods = game.periods;
    info.fine_tunes = game.fine_tunes;
    info.linear = game.linear;
    info.mix_rate = kNtrOutputRate;
    info.frame_samples = kNtrFrameSamples;
    info.stereo = game.stereo;
    info.quality = game.quality;
    info.master_volume = game.master_volume;
    info.music_volume = game.music_volume;
    info.modules = {image.module};
    info.songs = {ModuleSong{.module = image.module, .mode = kModeLoop}};

    return image;
}

NtrPlayer::NtrPlayer(xsflib::MappedBytes image, const PlayerInfo& info, const ModuleSong& song)
    : MixerPlayer(image, info, kNtrMixChannels)
{
    // The DS's kramStop() stores the ramp's level and its step at the same place (0x0201F4F4 and 0x0201F504), and the
    // ramp's routine reads that halfword as both. The model plays the ramp as the GBA builds do, so it refuses a
    // quality mode with the ramp on.
    if (hq_ramp_ != 0)
    {
        throw std::invalid_argument("the DS's mixer ramps a stopped note down in a way that the model doesn't play");
    }

    Start(song);
}

void NtrPlayer::MixOutput(bool on)
{
    mix_output_ = on;
    output_[0].clear();
    output_[1].clear();
}

void NtrPlayer::Frame()
{
    if (mix_output_)
    {
        output_[0].assign(size_t(std::max(info_.frame_samples, 0)), 0);
        output_[1].assign(size_t(std::max(info_.frame_samples, 0)), 0);
    }

    at_ = 0;
    MixerPlayer::Frame();
}

std::pair<int32_t, int32_t> NtrPlayer::Divide(int32_t n, int32_t d) const
{
    const ntdlib::ntr::DivisionResult r = ntdlib::ntr::Divide(n, d, 0);
    return {int32_t(r.result), int32_t(r.remainder)};
}

void NtrPlayer::Convert(uint32_t amount)
{
    // A worker whose channels are all silent clears half of its samples. The capture has written 0 to them already.
    const uint32_t start = at_;
    at_ += amount;
    if (!audible_)
    {
        return;
    }

    // Each half of a sum, less the side's volumes times the middle of 128 shifted down 3 bits, is shifted up 3 bits.
    // The worker adds the low half's word to the high half's shifted 19 bits up: a low half below 0 takes 1 from the
    // high half. Neither half saturates.
    for (size_t side = 0; side < 2; side++)
    {
        const uint32_t middle = (volume_sums_[side] << 7) >> 3;
        for (uint32_t i = 0; i + 4 <= amount; i += 4)
        {
            for (uint32_t pair = 0; pair < 2; pair++)
            {
                const uint32_t word = sums_[i + 2 * side + pair];
                const uint32_t high = (word >> 16) - middle;
                const uint32_t low = (word - ((word >> 16) << 16)) - middle;
                const uint32_t samples = (low << 3) + (high << 19);
                output_[side][start + i + 2 * pair] = int16_t(uint16_t(samples));
                output_[side][start + i + 2 * pair + 1] = int16_t(uint16_t(samples >> 16));
            }
        }
    }
}

} // namespace ntdlib::krawall
