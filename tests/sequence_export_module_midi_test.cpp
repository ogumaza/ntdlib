// SPDX-License-Identifier: MIT

// Tests of the reverb of a module's MIDI file (steps/module_midi.h): each channel's CC91 from ModuleReverb::sends, and
// the reverb times on the conductor track. A file without a ModuleReverb sends 0 and has no time.

#include <cstdint>
#include <utility>
#include <vector>

#include "seqlib/midi/encoder.h"
#include "seqlib/midi/reader.h"
#include "seqlib/midi/reverb.h"
#include "xsflib/testing/check.h"

#include "ntdlib/sequence_export/steps/module_midi.h"

namespace
{

namespace steps = ntdlib::sequence_export::steps;

// The meter, bars and tempos of a module of two rows of 96 ticks.
struct Timing
{
    steps::Meter meter = {.quarter_ticks = 48};
    std::vector<uint32_t> bars = {0};
    std::vector<std::pair<uint32_t, int>> tempos = {{0, 500000}};
};

// A file of two channels with a note each. The module loops over its second row.
std::vector<uint8_t> TwoChannels(const steps::ModuleReverb& reverb)
{
    const steps::ModulePlan plan = {.loops = true, .loop_start = 1, .loop_end = 2, .end = 2};
    const std::vector<uint32_t> rows = {0, 96, 192};
    const std::vector<uint32_t> ticks = {0, 96, 192};
    const steps::ModuleSound sound = {.left = 64, .right = 64};
    const steps::ModuleNote note = {.on = 0, .off = 1, .key = 60, .sounds = {sound}};
    const std::vector<std::vector<steps::ModuleNote>> notes = {{note}, {note}};

    return steps::ModuleMidiBytes("module", "test", plan, Timing(), rows, ticks, notes, {0, 1}, {}, nullptr, reverb);
}

// Returns the values of controller `cc` on MIDI channel `channel` of `midi`.
std::vector<int> ControllerValues(const std::vector<uint8_t>& midi, int channel, int cc)
{
    std::vector<int> values;
    for (const seqlib::midi::Event& e : seqlib::midi::Read(midi).Find(uint8_t(0xB0 | channel)))
    {
        if (e.bytes.size() == 3 && e.bytes[1] == cc)
        {
            values.push_back(e.bytes[2]);
        }
    }

    return values;
}

// Returns the system exclusive events of the conductor track, and the place of the loopStart marker among its events.
std::pair<std::vector<std::vector<uint8_t>>, size_t> ConductorSysEx(const std::vector<uint8_t>& midi)
{
    std::vector<std::vector<uint8_t>> sysex;
    size_t loop_start = 0;
    const std::vector<seqlib::midi::Event> events = seqlib::midi::Read(midi).tracks.at(0).events;
    for (size_t i = 0; i < events.size(); i++)
    {
        const std::vector<uint8_t>& bytes = events[i].bytes;
        if (bytes.at(0) == 0xF0)
        {
            sysex.push_back(bytes);
            XSFLIB_CHECK(loop_start == 0);
        }
        else if (bytes.at(0) == 0xFF && bytes.at(1) == 0x06 && bytes.size() > 3 && bytes.at(3) == 'l')
        {
            loop_start = loop_start == 0 ? i : loop_start;
        }
    }

    return {sysex, loop_start};
}

// The first channel sends 40, the second sends 0, and the time comes at tick 0, before the loop's markers.
void TestSendsAndTime()
{
    const steps::ModuleReverb reverb = {.sends = {40}, .times = {{.seconds = 1.0}}};

    const std::vector<uint8_t> midi = TwoChannels(reverb);
    const auto [sysex, loop_start] = ConductorSysEx(midi);

    XSFLIB_CHECK(ControllerValues(midi, 0, 91) == std::vector<int>({40}));
    XSFLIB_CHECK(ControllerValues(midi, 1, 91) == std::vector<int>({0}));
    XSFLIB_CHECK(sysex == std::vector<std::vector<uint8_t>>(
                              {seqlib::midi::SysExEvent(seqlib::midi::ReverbTypeMessage(seqlib::midi::kLargeHall)),
                               seqlib::midi::SysExEvent(seqlib::midi::ReverbTimeMessage(1.0))}));
    XSFLIB_CHECK(loop_start > 0);
}

// Without a reverb, every channel sends 0 and the conductor track has no time.
void TestNoReverb()
{
    const std::vector<uint8_t> midi = TwoChannels({});
    const auto [sysex, loop_start] = ConductorSysEx(midi);

    XSFLIB_CHECK(ControllerValues(midi, 0, 91) == std::vector<int>({0}));
    XSFLIB_CHECK(ControllerValues(midi, 1, 91) == std::vector<int>({0}));
    XSFLIB_CHECK(sysex.empty() && loop_start > 0);
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("sequence_export_module_midi",
                                    []
                                    {
                                        TestSendsAndTime();
                                        TestNoReverb();
                                    });
}
