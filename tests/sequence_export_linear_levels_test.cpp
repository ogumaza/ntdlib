// SPDX-License-Identifier: MIT

// Tests of the laws by which the conversions write a voice's levels on the two sides (ntdlib/sequence_export/
// linear_pan.h), and of ChannelWriter's levels (steps/channel_writer.h).
//
// The expected values come from two laws. The DS's sound unit plays a channel's left side at (128 - pan) / 128 of its
// volume and the right at pan / 128 (GBATEK, "DS Sound Channels"). CC11 scales the amplitude by (value / 127)^2: 40 ×
// log10(value / 127) dB (SoundFont 2.04, section 8.4.7, and General MIDI's level of CC7 and CC11). A voice at levels l
// and r out of the law's full level f then plays its left side at l / f and its right at r / f where CC10 = 128 × r /
// (l + r) and CC11 = 127 × √((l + r) / f).

#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

#include "seqlib/midi/builder.h"
#include "seqlib/midi/reader.h"
#include "xsflib/testing/check.h"

#include "ntdlib/sequence_export/linear_pan.h"
#include "ntdlib/sequence_export/steps/channel_writer.h"

namespace
{

namespace export_ = ntdlib::sequence_export;
namespace steps = ntdlib::sequence_export::steps;

// The sides that the DS's sound unit plays at CC10 `cc10` and CC11 `cc11`, as fractions of full scale.
struct Sides
{
    double left = 0;
    double right = 0;
};

Sides SidesOf(int cc10, int cc11)
{
    const double volume = std::pow(cc11 / 127.0, 2);

    return {volume * (128 - cc10) / 128, volume * cc10 / 128};
}

// A voice keeps its levels against the full level: at the centre, on one side alone, and between. The DS plays each
// side within 1 % of its level over the full level, the rounding of CC10 and CC11. The function returns the sum of the
// levels over the full level.
void TestLinearLevels()
{
    struct Case
    {
        double left;
        double right;
        double full;
    };

    for (const Case& c : {Case{64, 64, 256}, Case{128, 0, 256}, Case{0, 128, 256}, Case{96, 32, 256},
                          Case{128, 128, 256}, Case{40, 20, 128}})
    {
        int cc10 = 64;
        int cc11 = 0;
        const double level = export_::LinearLevelsToControllers(c.left, c.right, c.full, cc10, cc11);
        const Sides sides = SidesOf(cc10, cc11);

        XSFLIB_CHECK(std::abs(level - (c.left + c.right) / c.full) < 1e-12);
        XSFLIB_CHECK(std::abs(sides.left - c.left / c.full) < 0.01);
        XSFLIB_CHECK(std::abs(sides.right - c.right / c.full) < 0.01 + (cc10 == 127 ? 1.0 / 128 : 0));
    }
}

// Levels that add up to more than the full level play at full volume, at their balance, and the function returns their
// level above 1: 256 / 128 = 2. Both levels at 0 leave CC10 alone, set CC11 to 0 and return 0.
void TestPastFull()
{
    int cc10 = 64;
    int cc11 = 0;
    const double level = export_::LinearLevelsToControllers(192, 64, 128, cc10, cc11);
    int silent_cc10 = 30;
    int silent_cc11 = 99;
    const double silent = export_::LinearLevelsToControllers(0, 0, 128, silent_cc10, silent_cc11);

    XSFLIB_CHECK(level == 2.0);
    XSFLIB_CHECK(cc11 == 127);
    XSFLIB_CHECK(cc10 == 32);
    XSFLIB_CHECK(silent == 0.0);
    XSFLIB_CHECK(silent_cc10 == 30);
    XSFLIB_CHECK(silent_cc11 == 0);
}

// The pan of two levels is 128 × right / (left + right), at most 127. A level below 0 counts as 0, and two levels of 0
// give the centre.
void TestLinearPan()
{
    XSFLIB_CHECK(export_::LinearPan(64, 64) == 64);
    XSFLIB_CHECK(export_::LinearPan(96, 32) == 32);
    XSFLIB_CHECK(export_::LinearPan(128, 0) == 0);
    XSFLIB_CHECK(export_::LinearPan(0, 128) == 127);
    XSFLIB_CHECK(export_::LinearPan(-5, 10) == 127);
    XSFLIB_CHECK(export_::LinearPan(0, 0) == 64);
}

// The sin/cos law of LevelsToControllers gives seqlib's controllers, and returns a level of 0. The linear law returns
// the sum against its full level: 256 / 256 = 1.
void TestLawDispatch()
{
    int cc10 = 0;
    int cc11 = 0;
    const double level = export_::LevelsToControllers(128, 128, export_::LevelLaw{}, cc10, cc11);
    int expected10 = 0;
    int expected11 = 0;
    seqlib::midi::LevelsToControllers(128, 128, expected10, expected11);
    int linear10 = 0;
    int linear11 = 0;
    const double linear_level = export_::LevelsToControllers(128, 128, {.linear = true}, linear10, linear11);

    XSFLIB_CHECK(level == 0.0);
    XSFLIB_CHECK(cc10 == expected10 && cc11 == expected11);
    XSFLIB_CHECK(linear_level == 1.0);
    XSFLIB_CHECK(linear10 == 64 && linear11 == 127);
}

// The warning counts the levels, and IsFullLevelsWarning knows it from other warnings.
void TestWarning()
{
    XSFLIB_CHECK(export_::FullLevelsWarning(1) ==
                 "1 level is louder than one channel of a mixer that pans linearly can play, and plays at full scale");
    XSFLIB_CHECK(export_::FullLevelsWarning(3) ==
                 "3 levels are louder than one channel of a mixer that pans linearly can play, and play at full scale");
    XSFLIB_CHECK(export_::IsFullLevelsWarning(export_::FullLevelsWarning(1)));
    XSFLIB_CHECK(export_::IsFullLevelsWarning(export_::FullLevelsWarning(3)));
    XSFLIB_CHECK(!export_::IsFullLevelsWarning("2 notes are cut short"));
}

// A tally keeps the highest level and counts the levels above 1. The levels of a file keep the highest of each track
// by its place, with 0 for a track that took no level, and add up the counts.
void TestTallies()
{
    export_::LevelTally first;
    first.Add(0.5);
    first.Add(1.5);
    first.Add(1.0);
    export_::LevelTally second;
    second.Add(1.25);
    export_::TrackLevels levels;
    levels.Add(2, first);
    levels.Add(3, second);
    levels.Add(2, second);

    XSFLIB_CHECK(first.highest == 1.5 && first.full == 1);
    XSFLIB_CHECK(levels.highest == std::vector<double>({0.0, 0.0, 1.5, 1.25}));
    XSFLIB_CHECK(levels.full == 3);
}

// The values of the controller `number` on channel 0 of `midi`, in order.
std::vector<int> ControllerValues(std::span<const uint8_t> midi, int number)
{
    std::vector<int> values;
    for (const seqlib::midi::Event& event : seqlib::midi::Read(midi).Find(0xB0))
    {
        if (event.bytes.size() == 3 && event.bytes[1] == number)
        {
            values.push_back(event.bytes[2]);
        }
    }

    return values;
}

// ChannelWriter writes the levels by its law, and keeps their tally: the highest level, 384 / 256 = 1.5, and the one
// past the law's full level. The sin/cos law plays a side at level / 128 / kLoudestCentred, -29.42 cB against a driver
// that plays it at level / 128.
void TestChannelWriter()
{
    seqlib::midi::FileBuilder file(48);
    seqlib::midi::TrackBuilder& track = file.AddTrack();
    steps::ChannelWriter writer(track, 0, 0, {}, 0, 0, false, {.linear = true});
    writer.SetLevels(0, 128, 0);
    writer.Note(0, 48, 60);
    writer.SetLevels(48, 192, 192);
    writer.Note(48, 96, 60);
    const std::vector<uint8_t> midi = file.Encode();
    const std::vector<int> pans = ControllerValues(midi, 10);
    const std::vector<int> expressions = ControllerValues(midi, 11);

    XSFLIB_CHECK(writer.Levels().full == 1);
    XSFLIB_CHECK(writer.Levels().highest == 1.5);
    XSFLIB_CHECK(!pans.empty() && pans.back() == 64);
    XSFLIB_CHECK(expressions.size() >= 2);
    XSFLIB_CHECK(expressions.size() >= 2 && expressions[expressions.size() - 2] == 90);
    XSFLIB_CHECK(!expressions.empty() && expressions.back() == 127);
    XSFLIB_CHECK(std::abs(steps::ReferenceGain() - -29.42) < 0.01);
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("sequence_export_linear_levels",
                                    []
                                    {
                                        TestLinearLevels();
                                        TestPastFull();
                                        TestLinearPan();
                                        TestLawDispatch();
                                        TestWarning();
                                        TestTallies();
                                        TestChannelWriter();
                                    });
}
