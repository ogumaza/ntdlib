// SPDX-License-Identifier: MIT

// Krawall's files on the DS for tests (krawall/ntr.h): the test module of the modified build in a packed music file,
// the test samples as sample files, and a cartridge image of a game's row that contains them. The game's code plays
// the same files when they take the place of its first music file and that file's samples in the game's image.

#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include "ntdlib/krawall/build.h"
#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/ntr.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/testing/krawall_files.h"
#include "ntdlib/testing/nds_files.h"

namespace ntdlib::testing::krawall_files
{

// The DS test module's samples, by their numbers in the game's table. Instrument 1 plays the first, the test sample
// that loops forwards, and instrument 2 the second, the test sample that doesn't loop.
inline constexpr uint32_t kNtrTestSamples[2] = {30, 31};

// The DS test module's channels, and the name of its music file in the sound folder.
inline constexpr int kNtrTestChannels = 2;
inline constexpr const char* kNtrTestMusic = "1_Menu.mus";

// Returns the sample file of `sample`: the modified build's 18 bytes of a sample's header, the byte that the game's
// loader leaves out (0), then the points that the loader reads. Those are (points + 70) & ~1, with the sine going on
// past the sample's end.
inline std::vector<uint8_t> NtrSampleFile(const TestSample& sample)
{
    ImageBytes header(0);
    WriteTestSample(header, 0, sample, Build::kModified);
    std::vector<uint8_t> file(header.Bytes().begin(), header.Bytes().begin() + ntdlib::krawall::kSamplePoints);
    file.push_back(0);
    for (uint32_t i = 0; i < ((sample.points + ntdlib::krawall::kNtrExtraPoints) & ~1u); i++)
    {
        file.push_back(TestPoint(i));
    }

    return file;
}

// Returns `data` packed as a music file packs its module (ntdlib::krawall::Unpack()): the 3-byte size, the stream's
// header, then the bytes one at a time and the end. The stream has no copies and no runs. A byte goes as its 8 bits,
// unless its top 4 bits are the escape code. Such a byte goes as the escape code, a length of 1 and the bits 1 and 0,
// the same escape code again, then the byte's low 4 bits. The end is the escape code, a length of 2 and the end code.
inline std::vector<uint8_t> PackModuleData(const std::vector<uint8_t>& data)
{
    // The stream's header: the escape code, its 4 bits, gamma codes of up to 5 bits, runs from 6, 7 bits of a long
    // copy's offset, and one frequent byte, 0. The end code is 2 * 6 - 1 = 11.
    constexpr uint32_t kEscape = 0xB;
    const auto size = uint32_t(data.size());
    std::vector<uint8_t> packed = {uint8_t(size), uint8_t(size >> 8), uint8_t(size >> 16), kEscape, 4, 5, 6, 7, 1, 0};

    // The stream's bits, the top bit of each byte first.
    uint32_t byte = 0;
    int filled = 0;
    const auto put = [&](uint32_t value, int bits)
    {
        for (int i = bits - 1; i >= 0; i--)
        {
            byte = byte << 1 | ((value >> i) & 1);
            if (++filled == 8)
            {
                packed.push_back(uint8_t(byte));
                byte = 0;
                filled = 0;
            }
        }
    };

    // A length of 1 is the gamma code 0, a length of 2 is 100, and the end code, 11, is 1110011.
    for (const uint8_t b : data)
    {
        if (uint32_t(b >> 4) == kEscape)
        {
            put(kEscape, 4);
            put(0b010, 3);
            put(kEscape, 4);
            put(b & 0xF, 4);
        }
        else
        {
            put(b, 8);
        }
    }

    put(kEscape, 4);
    put(0b100, 3);
    put(0b1110011, 7);
    if (filled > 0)
    {
        packed.push_back(uint8_t(byte << (8 - filled)));
    }

    return packed;
}

// Returns the cells of the DS test module: LoopingCells(), with channel 1's notes at C-5. The module then plays C-4 and
// C-5 alone. Their periods, 1712 and 856, are the same in the game's table as in WritePlayerTables()'s. The tables
// differ at E-4.
inline std::vector<Cell> NtrTestCells()
{
    std::vector<Cell> cells = LoopingCells();
    for (Cell& c : cells)
    {
        if (c.channel == 1 && c.note >= 0)
        {
            c.note = 61;
        }
    }

    return cells;
}

// Returns the DS test module's data before it's packed, laid out as a music file's module (ntdlib::krawall::MusicFile):
// the pattern of NtrTestCells() at offset 0, the header of kNtrTestChannels channels with instruments, the table of
// patterns with the pattern's offset, the two instruments, then the counts of the instruments and the patterns. Each
// instrument plays its sample of kNtrTestSamples at every note. PlaceModule() gives the address of the instruments.
inline std::vector<uint8_t> NtrTestModuleData()
{
    ImageBytes data(0);
    const uint32_t header = WritePattern(data, 0, {5, NtrTestCells()}, Build::kModified);
    const uint32_t instruments = WriteModuleHeader(data, header, kNtrTestChannels, {0}, Build::kModified);
    data.Put8(header + ntdlib::krawall::kModuleFlags, 1);
    for (uint32_t i = 0; i < 2; i++)
    {
        for (uint32_t note = 0; note < 96; note++)
        {
            data.Put16(instruments + ntdlib::krawall::kInstrumentSize * i + 2 * note, uint16_t(kNtrTestSamples[i]));
        }
    }

    const uint32_t counts = instruments + 2 * ntdlib::krawall::kInstrumentSize;
    data.Put8(counts, 2);
    data.Put8(counts + 1, 1);

    return data.Bytes();
}

// The DS test files: the music file, which lists kNtrTestSamples and contains the packed test module, and the file of
// each of those samples.
struct NtrTestFiles
{
    std::vector<uint8_t> music;
    std::vector<std::vector<uint8_t>> samples;
};

inline NtrTestFiles TestNtrFiles()
{
    NtrTestFiles files;
    files.music = {uint8_t(std::size(kNtrTestSamples))};
    for (const uint32_t number : kNtrTestSamples)
    {
        files.music.push_back(uint8_t(number));
    }

    files.music.resize((files.music.size() + 3) & ~size_t(3), 0);
    const std::vector<uint8_t> packed = PackModuleData(NtrTestModuleData());
    files.music.insert(files.music.end(), packed.begin(), packed.end());
    files.samples = {NtrSampleFile(kTestSamples[0]), NtrSampleFile(kTestSamples[1])};

    return files;
}

// Returns a cartridge image of the game of `game` that contains the DS test files and nothing else of the game. Its
// ARM9 binary contains the row's code words, a table of 32 samples' names ("0.sfx" to "31.sfx") with their count, and
// the player's tables (WritePlayerTables()). Its sound folder contains the test music file as kNtrTestMusic and the
// test samples' files. FindNtrGame() finds the row in it.
inline nds_files::Image NtrTestImage(const ntdlib::krawall::NtrGame& game)
{
    constexpr uint32_t kNames = 32;
    constexpr uint32_t kNameBytes = 8;
    ImageBytes arm9(0x02000000);
    for (const ntdlib::ntr::GameWord& w : game.words)
    {
        arm9.Put32(w.address, w.value);
    }

    ntdlib::krawall::PlayerInfo tables;
    tables.sine = game.sine;
    tables.ramp = game.ramp;
    tables.square = game.square;
    tables.random = game.random;
    tables.periods = game.periods;
    tables.fine_tunes = game.fine_tunes;
    tables.linear = game.linear;
    WritePlayerTables(arm9, tables);

    // The names follow their table.
    arm9.Put16(game.sample_count, uint16_t(kNames));
    const uint32_t strings = game.sample_names + 4 * kNames;
    for (uint32_t n = 0; n < kNames; n++)
    {
        const std::string name = std::to_string(n) + ".sfx";
        arm9.Put32(game.sample_names + 4 * n, strings + kNameBytes * n);
        for (uint32_t c = 0; c < name.size(); c++)
        {
            arm9.Put8(strings + kNameBytes * n + c, uint8_t(name[c]));
        }
    }
    arm9.Put8(strings + kNameBytes * kNames, 0);

    const NtrTestFiles files = TestNtrFiles();
    nds_files::Image spec;
    spec.game_code = game.code;
    spec.version = uint8_t(game.version);
    spec.arm9 = arm9.Bytes();
    spec.files = {{"Sound/" + std::string(kNtrTestMusic), files.music}};
    for (size_t i = 0; i < files.samples.size(); i++)
    {
        spec.files.push_back({"Sound/" + std::to_string(kNtrTestSamples[i]) + ".sfx", files.samples[i]});
    }

    return spec;
}

} // namespace ntdlib::testing::krawall_files
