// SPDX-License-Identifier: MIT

// Tests of the conversion of Krawall's music on the DS (ntdlib/sequence_export/krawall/ntr.h) on the DS test image
// (testing/krawall_ntr_files.h). The game's values come from its code: M&M's Break 'Em (USA, versions 0 and 1) plays the
// test files on ntr::Machine, and the model matches every tick of it (see krawall_ntr_test.cpp). Each tick is 324 samples. Mixer channel 0 plays C-4 of sample 30 at step 33452, with both
// sides at 32, then at 30 from tick 4 and 28 from tick 5. Mixer channel 1 plays C-5 of sample 31 at step 66904, with
// the sides 36 and 12, to tick 4, then with both at 24 from tick 6 to tick 9. The mixer interpolates every note. The
// DS plays the mix at 16,756,991 / 1024 Hz: channels 1 and 3 of the sound unit, at a timer of 0x400 at half the
// system clock (the game's code on ntr::Machine, and GBATEK). The expected values are worked out by hand from those.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "seqlib/midi/reader.h"
#include "seqlib/sf2/reader.h"
#include "xsflib/bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/krawall/ntr.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/sequence_export/krawall/ntr.h"
#include "ntdlib/sequence_export/performance_base.h"
#include "ntdlib/testing/fnv1a.h"
#include "ntdlib/testing/krawall_ntr_files.h"
#include "ntdlib/testing/nds_files.h"

namespace
{

namespace krs = ntdlib::sequence_export::krawall;
namespace krawall_files = ntdlib::testing::krawall_files;
namespace nds_files = ntdlib::testing::nds_files;

using Bytes = std::vector<uint8_t>;

// The rate of the DS's output. A tick of the test module is krawall_files::kTickSamples, 324 samples.
constexpr double kOutputRate = 16756991.0 / 1024;

Bytes TestImage()
{
    return nds_files::BuildImage(krawall_files::NtrTestImage(ntdlib::krawall::NtrGames()[0])).first;
}

// Returns the conversion of the test image's music file, with `loops` passes of its loop.
krs::NtrConversion ConvertTestPiece(int loops)
{
    const Bytes image = TestImage();
    const ntdlib::ntr::Rom rom = ntdlib::ntr::Rom::Parse(image);
    std::vector<std::string> warnings;
    const std::optional<krs::NtrPieces> pieces = krs::FindNtrPieces(rom, warnings);
    if (!pieces)
    {
        throw std::runtime_error("the test image has no pieces");
    }

    return krs::ConvertNtrPiece(rom, *pieces, 0, loops, "xyz2midi");
}

// Returns the value of controller `controller` of each event at `tick` on `channel`, in their order.
std::vector<int> Controllers(const seqlib::midi::File& file, int channel, uint64_t tick, int controller)
{
    std::vector<int> values;
    for (const seqlib::midi::Event& e : file.Find(uint8_t(0xB0 | channel)))
    {
        if (e.tick == tick && e.bytes[1] == controller)
        {
            values.push_back(e.bytes[2]);
        }
    }

    return values;
}

// FindNtrPieces finds the music files of an image of a game with a row, and nothing in an image of another game.
void TestFindPieces()
{
    const Bytes image = TestImage();
    const Bytes other = nds_files::BuildImage(nds_files::Image{}).first;
    std::vector<std::string> warnings;

    const std::optional<krs::NtrPieces> pieces = krs::FindNtrPieces(ntdlib::ntr::Rom::Parse(image), warnings);
    const std::optional<krs::NtrPieces> none = krs::FindNtrPieces(ntdlib::ntr::Rom::Parse(other), warnings);

    XSFLIB_REQUIRE(pieces && pieces->files.size() == 1);
    XSFLIB_CHECK(pieces->files[0].name == "1_Menu" && pieces->game.version == 0 && warnings.empty());
    XSFLIB_CHECK(!none);
}

// The conversion of the test module with one pass of its loop.
//
// - The SoundFont's samples play C-4 at 33452 / 65536 of a point a sample at the DS's rate: 8352.9 Hz, 8353 to the
//   nearest Hz, on key 60. At the library's rate of 16384 Hz, they would play at 8363 Hz.
// - The MIDI file gives a tick of the module a MIDI tick, and a quarter note 24 of them: 24 * 324 samples at the
//   DS's rate, 475,182 microseconds. At 16384 Hz, a quarter note would last 474,609. The loop is the module's 15 ticks.
// - Channel 0's note is key 60, with both levels at 32 / 2 = 16 of 128: CC10 64, and CC11 127 * sqrt(hypot(16, 16) /
//   (sqrt(2) * 127)) = 45. The levels 15 and 14 from ticks 4 and 5 give CC11 44 and 42.
// - Channel 1's note is key 72 with the levels 18 and 6: CC10 127 * atan(6 / 18) / (pi / 2) = 26, and CC11 127 *
//   sqrt(hypot(18, 6) / (sqrt(2) * 127)) = 41. Its second note, from point 256 of the sample, is a preset of its own.
// - The game's records of channel 1 stop after ticks 3 and 8, so its notes end at ticks 4 and 9. Channel 0 has a
//   record after each of the loop's 15 ticks, so its note ends at the loop's end, tick 15.
// - The 3 notes are interpolated.
void TestConversion()
{
    const krs::NtrConversion c = ConvertTestPiece(1);

    // The SoundFont.
    const seqlib::sf2::Records sf2 = seqlib::sf2::Read(c.sf2);
    XSFLIB_REQUIRE(sf2.Count("shdr", seqlib::sf2::kSampleHeaderSize) == 3);
    XSFLIB_CHECK(std::lround(33452 * kOutputRate / 65536) == 8353);
    for (size_t s = 0; s < 2; s++)
    {
        const uint8_t* header = sf2.Record("shdr", seqlib::sf2::kSampleHeaderSize, s);
        XSFLIB_CHECK(xsflib::LoadLe32(header + 36) == 8353 && header[40] == 60);
    }

    // The tempo and the loop.
    const seqlib::midi::File midi = seqlib::midi::Read(c.midi);
    XSFLIB_CHECK(midi.division == 24);
    XSFLIB_CHECK(std::lround(24 * krawall_files::kTickSamples / kOutputRate * 1e6) == 475182);
    const std::vector<seqlib::midi::Event> meta = midi.Find(0xFF);
    bool tempo = false;
    for (const seqlib::midi::Event& e : meta)
    {
        tempo = tempo ||
                (e.bytes[1] == 0x51 && e.tick == 0 && e.bytes[3] == 0x07 && e.bytes[4] == 0x40 && e.bytes[5] == 0x2E);
    }
    XSFLIB_CHECK(tempo);
    XSFLIB_CHECK(c.performance.loop && c.performance.loop->start == 0 && c.performance.loop->end == 15);
    XSFLIB_CHECK(c.performance.end_tick == 15 && c.performance.loops == 1);
    XSFLIB_CHECK(std::fabs(c.performance.seconds - 15 * krawall_files::kTickSamples / kOutputRate) < 1e-9);

    // The notes and their levels.
    const std::vector<seqlib::midi::Event> on_0 = midi.Find(0x90);
    const std::vector<seqlib::midi::Event> on_1 = midi.Find(0x91);
    XSFLIB_REQUIRE(on_0.size() == 1 && on_1.size() == 2);
    XSFLIB_CHECK(on_0[0].tick == 0 && on_0[0].bytes[1] == 60 && on_1[0].tick == 0 && on_1[0].bytes[1] == 72);
    XSFLIB_CHECK(on_1[1].tick == 6 && on_1[1].bytes[1] == 72);
    const std::vector<seqlib::midi::Event> off_0 = midi.Find(0x80);
    const std::vector<seqlib::midi::Event> off_1 = midi.Find(0x81);
    XSFLIB_REQUIRE(off_0.size() == 1 && off_1.size() == 2);
    XSFLIB_CHECK(off_0[0].tick == 15 && off_1[0].tick == 4 && off_1[1].tick == 9);
    XSFLIB_CHECK(Controllers(midi, 0, 0, 10) == std::vector<int>{64});
    XSFLIB_CHECK(Controllers(midi, 0, 0, 11).back() == 45);
    XSFLIB_CHECK(Controllers(midi, 0, 4, 11) == std::vector<int>{44} &&
                 Controllers(midi, 0, 5, 11) == std::vector<int>{42});
    XSFLIB_CHECK(Controllers(midi, 1, 0, 10).back() == 26 && Controllers(midi, 1, 0, 11).back() == 41);
    XSFLIB_CHECK(Controllers(midi, 1, 6, 10) == std::vector<int>{64});

    // The report.
    XSFLIB_CHECK((c.performance.presets == std::vector<int>{30, 31, 31}));
    XSFLIB_CHECK(c.samples == 2 && c.channels == 2 && c.warnings.empty() && c.sfz.files.empty());
    XSFLIB_CHECK(c.performance.approximations.size() == 1 &&
                 c.performance.approximations.at(ntdlib::sequence_export::kLinearInterpolation) == 3);
}

// The record of the conversion's files with two passes of the loop: their FNV-1a hash. The other tests check the
// values that the game's code gives.
void TestRecord()
{
    const krs::NtrConversion c = ConvertTestPiece(2);

    ntdlib::testing::Fnv1a hash;
    for (const Bytes* file : {&c.midi, &c.sf2})
    {
        hash.Add(file->size(), 8);
        for (const uint8_t b : *file)
        {
            hash.Add(b, 1);
        }
    }

    XSFLIB_CHECK(hash.Value() == 0x70E59B73D6430574);
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("sequence_export_krawall_ntr",
                                    []
                                    {
                                        TestFindPieces();
                                        TestConversion();
                                        TestRecord();
                                    });
}
