// SPDX-License-Identifier: MIT

// Krawall's files for tests, on any console: the patterns of a module as Cells, the writers of a pattern and of a
// module's header, the values of the player's tables, and three test samples. LoopingCells returns the cells of a test
// module that loops every 5 rows. The writers write to an image under construction: any type with Put8(), Put16(),
// Put32() and Get16() at an address, such as a test's cartridge or an ImageBytes.

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "xsflib/bytes.h"
#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/build.h"
#include "ntdlib/krawall/effects.h"
#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/player.h"

namespace ntdlib::testing::krawall_files
{

using ntdlib::krawall::Build;

// Bytes from a base address, as the writers write them. The bytes grow to fit each write, with 0 in the gaps.
class ImageBytes
{
public:
    explicit ImageBytes(uint32_t base) : base_(base)
    {
    }

    void Put8(uint32_t a, uint8_t v)
    {
        Grow(a, 1);
        bytes_[a - base_] = v;
    }

    void Put16(uint32_t a, uint16_t v)
    {
        Grow(a, 2);
        xsflib::StoreLe16(&bytes_[a - base_], v);
    }

    void Put32(uint32_t a, uint32_t v)
    {
        Grow(a, 4);
        xsflib::StoreLe32(&bytes_[a - base_], v);
    }

    uint16_t Get16(uint32_t a) const
    {
        return xsflib::LoadLe16(&bytes_[a - base_]);
    }

    const std::vector<uint8_t>& Bytes() const
    {
        return bytes_;
    }

    xsflib::MappedBytes View() const
    {
        return xsflib::MappedBytes(bytes_, base_);
    }

private:
    void Grow(uint32_t a, uint32_t size)
    {
        if (bytes_.size() < a - base_ + size)
        {
            bytes_.resize(a - base_ + size, 0);
        }
    }

    uint32_t base_ = 0;
    std::vector<uint8_t> bytes_;
};

// The test samples: one that loops forwards, one that doesn't loop, and one that loops back and forth.
inline constexpr uint32_t kForwardPoints = 128, kForwardLoop = 32;
inline constexpr uint32_t kOneShotPoints = 1024;
inline constexpr uint32_t kBidiPoints = 64, kBidiLoop = 16;

// The effects that the test modules use.
inline constexpr uint8_t kSetSpeed = ntdlib::krawall::kSpeed;
inline constexpr uint8_t kJump = ntdlib::krawall::kPatternJump;
inline constexpr uint8_t kBreak = ntdlib::krawall::kPatternBreak;
inline constexpr uint8_t kVolumeSlide = ntdlib::krawall::kVolumeSlideS3m;
inline constexpr uint8_t kPortaUp = ntdlib::krawall::kPortaUpS3m;
inline constexpr uint8_t kOffset = ntdlib::krawall::kOffset;
inline constexpr uint8_t kPan = ntdlib::krawall::kPan;

// The ticks of a row and the mixer's samples of a tick in the test modules: speed 3, and tempo 125, whose ticks the
// sound timer makes 4 times 245760 / 3000 samples long.
inline constexpr int kSpeed = 3;
inline constexpr int kTempo = 125;
inline constexpr uint32_t kTickSamples = 4 * (245760 / 3000);

// The rate that the player plays C-4 at with no fine tune: 8363 Hz, from the clock over C-4's period, 1712.
inline constexpr uint32_t kC4Rate = uint32_t(ntdlib::krawall::kAmigaClock) / 1712;

// An event of a test pattern: a row, a channel, and the note, instrument, volume byte, effect and operand, with -1 for
// what the event leaves out.
struct Cell
{
    int row = 0;
    int channel = 0;
    int note = -1;
    int instrument = 0;
    int volume = -1;
    int effect = -1;
    int op = 0;
};

// A test pattern: its rows, and its events.
struct Pattern
{
    int rows = 0;
    std::vector<Cell> cells;
};

// Writes pattern `p` at `pattern`, as `build` lays it out: an index of every 4th row's data, the rows and the data,
// with the entries in the build's form.
// Returns the next word's address after it.
template <typename Image>
uint32_t WritePattern(Image& image, uint32_t pattern, const Pattern& p, Build build)
{
    std::vector<uint8_t> data;
    for (int row = 0; row < p.rows; row++)
    {
        if (row % 4 == 0)
        {
            image.Put16(pattern + 2 * uint32_t(row / 4), uint16_t(data.size()));
        }

        for (const Cell& c : p.cells)
        {
            if (c.row != row)
            {
                continue;
            }

            const uint8_t follow =
                uint8_t(c.channel | (c.note >= 0 ? 0x20 : 0) | (c.volume >= 0 ? 0x40 : 0) | (c.effect >= 0 ? 0x80 : 0));
            data.push_back(follow);
            // Up to 2003-09-01, the note goes in the top 7 bits and the instrument's 9th bit in the low bit. Later, the
            // note goes in the low 7 bits, and the top bit adds a byte for the instrument's top 8 bits.
            if (c.note >= 0 && build < Build::k2004_09_17)
            {
                data.push_back(uint8_t(c.note << 1 | (c.instrument >> 8)));
                data.push_back(uint8_t(c.instrument));
            }
            else if (c.note >= 0)
            {
                data.push_back(uint8_t(c.note | (c.instrument > 0xFF ? 0x80 : 0)));
                data.push_back(uint8_t(c.instrument));
                if (c.instrument > 0xFF)
                {
                    data.push_back(uint8_t(c.instrument >> 8));
                }
            }

            if (c.volume >= 0)
            {
                data.push_back(uint8_t(c.volume));
            }

            if (c.effect >= 0)
            {
                data.push_back(uint8_t(c.effect));
                data.push_back(uint8_t(c.op));
            }
        }
        data.push_back(0);
    }

    for (int i = (p.rows + 3) / 4; i < 16; i++)
    {
        image.Put16(pattern + 2 * uint32_t(i), image.Get16(pattern + 2 * uint32_t((p.rows - 1) / 4)));
    }

    if (build < Build::k2004_09_17)
    {
        image.Put8(pattern + ntdlib::krawall::kPatternRows, uint8_t(p.rows));
    }
    else
    {
        image.Put16(pattern + ntdlib::krawall::kPatternRows, uint16_t(p.rows));
    }

    const uint32_t start = ntdlib::krawall::PatternData(build, pattern);
    for (size_t i = 0; i < data.size(); i++)
    {
        image.Put8(start + uint32_t(i), data[i]);
    }

    return (start + uint32_t(data.size()) + 3) & ~3u;
}

// Writes the header of a module of `channels` channels at `header`, at the test modules' speed and tempo, whose orders
// play `patterns` in turn: an order for each pattern, the global volume, the speed, the tempo and the patterns'
// addresses, as `build` lays them out. Returns the address after the table of patterns.
template <typename Image>
uint32_t WriteModuleHeader(Image& image, uint32_t header, int channels, const std::vector<uint32_t>& patterns,
                           Build build)
{
    image.Put8(header + ntdlib::krawall::kModuleChannels, uint8_t(channels));
    image.Put8(header + ntdlib::krawall::kModuleOrderCount, uint8_t(patterns.size()));
    image.Put8(header + ntdlib::krawall::kModuleRestart, 0);
    for (uint32_t o = 0; o < 256; o++)
    {
        image.Put8(header + ntdlib::krawall::kModuleOrders + o,
                   o < patterns.size() ? uint8_t(o) : ntdlib::krawall::kOrderEnd);
    }

    image.Put8(header + ntdlib::krawall::kModuleGlobalVolume, 64);
    image.Put8(header + ntdlib::krawall::kModuleSpeed, uint8_t(kSpeed));
    image.Put8(header + ntdlib::krawall::kModuleTempo, uint8_t(kTempo));
    const uint32_t table = header + ntdlib::krawall::ModulePatterns(build);
    for (size_t i = 0; i < patterns.size(); i++)
    {
        image.Put32(table + 4 * uint32_t(i), patterns[i]);
    }

    return table + 4 * uint32_t(patterns.size());
}

// Writes the player's tables at the addresses of `at`: the waves of the vibrato, the periods of the notes from C-0,
// each octave's half the last's, the fine tunes and the linear frequencies. The first values of each are a game's,
// the ones that a search for the tables looks for first.
template <typename Image>
void WritePlayerTables(Image& image, const ntdlib::krawall::PlayerInfo& at)
{
    const double kPi = std::acos(-1.0);
    const int16_t kRandom[16] = {-28, 185, 162, -32, -161, 170, -222, -186, -177, -193, -2, 232, -252, -133, 121, -127};
    for (uint32_t i = 0; i < 64; i++)
    {
        image.Put16(at.sine + 2 * i, uint16_t(int16_t(std::lround(255 * std::sin(2 * kPi * i / 64)))));
        image.Put16(at.ramp + 2 * i, uint16_t(int16_t(i < 32 ? 8 * i : 8 * (int(i) - 64))));
        image.Put16(at.square + 2 * i, uint16_t(int16_t(i < 32 ? 255 : -255)));
        image.Put16(at.random + 2 * i, uint16_t(i < 16 ? kRandom[i] : int16_t(i * 7)));
    }

    const uint16_t kPeriods[12] = {27392, 25855, 24403, 23034, 21741, 20521, 19369, 18282, 17256, 16287, 15373, 14510};
    for (uint32_t n = 0; n < 120; n++)
    {
        image.Put16(at.periods + 2 * n, uint16_t(kPeriods[n % 12] >> (n / 12)));
    }

    const uint16_t kFineTunes[8] = {34716, 34654, 34591, 34529, 34467, 34405, 34343, 34281};
    for (uint32_t i = 0; i < 64; i++)
    {
        image.Put16(at.fine_tunes + 2 * i,
                    i < 8 ? kFineTunes[i] : uint16_t(std::lround(32768 * std::pow(2.0, (32.0 - i) / 32 / 12))));
    }

    const uint32_t kLinear[6] = {1096155136, 1097144902, 1098135561, 1099127114, 1100119563, 1101112908};
    for (uint32_t i = 0; i < 768; i++)
    {
        image.Put32(at.linear + 4 * i,
                    i < 6 ? kLinear[i] : uint32_t(std::lround(1096155136 * std::pow(2.0, i / 768.0))));
    }
}

// A test sample: its points, its loop's length and kind (0 none, 1 forwards, 2 back and forth), and its volume.
struct TestSample
{
    uint32_t points;
    uint32_t loop_length;
    uint8_t loop;
    uint8_t volume;
};

// The three test samples: one that loops forwards, one that doesn't loop, and one that loops back and forth.
inline constexpr TestSample kTestSamples[3] = {
    {kForwardPoints, kForwardLoop, 1, 64}, {kOneShotPoints, 0, 0, 48}, {kBidiPoints, kBidiLoop, 2, 40}};

// Returns point `i` of a test sample: a sine of 16 points, unsigned, with 128 as silence.
inline uint8_t TestPoint(uint32_t i)
{
    const double kPi = std::acos(-1.0);
    return uint8_t(128 + 100 * std::sin(2 * kPi * i / 16));
}

// Writes `sample` at `at`: its header gives its loop's length, its end, its rate at C-4, fine tune, relative note,
// volume, pan, loop and interpolation, then its points (TestPoint()). The modified build's header gives the points'
// count in place of the end. Returns the next multiple of 4 after the points.
template <typename Image>
uint32_t WriteTestSample(Image& image, uint32_t at, const TestSample& sample, Build build)
{
    image.Put32(at + ntdlib::krawall::kSampleLoopLength, sample.loop_length);
    image.Put32(at + ntdlib::krawall::kSampleEnd,
                build == Build::kModified ? sample.points : at + ntdlib::krawall::kSamplePoints + sample.points);
    image.Put32(at + 8, kC4Rate);
    image.Put8(at + ntdlib::krawall::kSampleVolume, sample.volume);
    image.Put8(at + ntdlib::krawall::kSampleLoop, sample.loop);
    for (uint32_t i = 0; i < sample.points; i++)
    {
        image.Put8(at + ntdlib::krawall::kSamplePoints + i, TestPoint(i));
    }

    return (at + ntdlib::krawall::kSamplePoints + sample.points + 3) & ~3u;
}

// Writes the three test samples (WriteTestSample()) from `data` on, each on a multiple of 4, and a word for each in the
// table at `table`.
template <typename Image>
void WriteTestSamples(Image& image, uint32_t table, uint32_t data, Build build)
{
    uint32_t at = data;
    for (uint32_t s = 0; s < 3; s++)
    {
        image.Put32(table + 4 * s, at);
        at = WriteTestSample(image, at, kTestSamples[s], build);
    }
}

// The test module: a note on each channel, a volume slide, a note from a point within its sample, a portamento, and a
// jump back to the start. The jump loops the module every 5 rows.
inline std::vector<Cell> LoopingCells()
{
    return {
        {0, 0, 49, 1, 0x50, -1, 0},       {0, 1, 53, 2, -1, kPan, 0x20},     {1, 0, -1, 0, -1, kVolumeSlide, 0x04},
        {2, 1, 53, 2, -1, kOffset, 0x01}, {3, 0, -1, 0, -1, kPortaUp, 0x10}, {4, 0, -1, 0, -1, kJump, 0x00},
    };
}

} // namespace ntdlib::testing::krawall_files
