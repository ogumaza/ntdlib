// SPDX-License-Identifier: MIT

// Tests of the reverb times of a conversion's MIDI files (steps/reverb_times.h).
//
// The expected values come from General MIDI 2. A file has one reverb, Reverb Time stores 0.37 s to 8.8 s, and a time
// is that in which the reverb falls by 60 dB. A decay of a known time therefore measures as that time.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

#include "seqlib/midi/performance_writer.h"
#include "seqlib/midi/reader.h"
#include "xsflib/testing/check.h"

#include "ntdlib/sequence_export/performance_base.h"
#include "ntdlib/sequence_export/steps/reverb_times.h"

namespace
{

namespace steps = ntdlib::sequence_export::steps;

using ntdlib::sequence_export::PerformanceBase;
using seqlib::midi::EventKind;
using seqlib::midi::TrackEvent;
using Approximations = std::map<std::string, uint32_t>;

constexpr uint32_t kLastEvent = 100; // the tick of the last event of OneNote

TrackEvent Send(uint32_t tick, uint8_t value, uint8_t part = 0)
{
    return {.tick = tick, .kind = EventKind::kReverb, .value = value, .part = part};
}

TrackEvent Note(uint32_t tick, uint32_t note, uint8_t part = 0)
{
    return {.tick = tick, .kind = EventKind::kNoteOn, .key = 60, .value = 100, .note = note, .part = part};
}

// A performance of one note with a send of 64.
PerformanceBase OneNote()
{
    PerformanceBase perf;
    perf.tracks[0] = {Send(0, 64), Note(0, 1), {.tick = kLastEvent, .kind = EventKind::kNoteOff, .key = 60, .note = 1}};
    perf.end_tick = kLastEvent;

    return perf;
}

// A reverb with `sends` of one note each and the time `seconds`.
steps::ReverbEffect Reverb(const std::string& name, double send, double seconds)
{
    return {.name = name, .sends = {.sum = send, .notes = send > 0 ? 1U : 0U}, .times = {{0, seconds}}};
}

// The bytes of the performance's MIDI file.
std::vector<uint8_t> FileOf(const PerformanceBase& perf)
{
    seqlib::midi::MidiReport report;

    return seqlib::midi::WriteMidi(perf, "T", report);
}

// A note sends what its part's CC91 is as it starts. A later value, another part's value and another track's value
// don't count. A part without CC91 sends nothing.
void TestSends()
{
    PerformanceBase perf;
    perf.tracks[0] = {Note(0, 1), Send(0, 40), Note(0, 2),     Send(1, 0), Note(2, 3),
                      Send(3, 7), Note(4, 4),  Send(4, 99, 1), Note(5, 5), Note(6, 6, 1)};
    perf.tracks[1] = {Note(0, 1)};

    const steps::ReverbSends sends = steps::SendsOf(perf);
    XSFLIB_CHECK(sends.sum == 40 + 7 + 7 + 99);
    XSFLIB_CHECK(sends.notes == 4);

    const steps::ReverbSends odd = steps::SendsOf(perf, [](uint32_t note) { return note % 2 == 1; });
    XSFLIB_CHECK(odd.sum == 7);
    XSFLIB_CHECK(odd.notes == 1);
}

// The file gets the time of the effect with the larger sum, and the approximations name the other.
void TestLargestSum()
{
    PerformanceBase perf = OneNote();
    steps::SetReverbTimes(perf, std::vector{Reverb("A", 10, 1.0), Reverb("B", 30, 2.0), Reverb("C", 20, 3.0),
                                            Reverb("D", 0, 4.0), Reverb("E", 30, 5.0)});
    XSFLIB_CHECK(perf.reverb_times.size() == 1);
    XSFLIB_CHECK(perf.reverb_times.front().seconds == 2.0);
    const Approximations others = {
        {"A as the reverb of B", 1}, {"C as the reverb of B", 1}, {"E as the reverb of B", 1}};
    XSFLIB_CHECK(perf.approximations == others);
}

// A piece without a send gets no time, and loses one that it had. So does a piece without an effect.
void TestNoSend()
{
    for (const std::vector<steps::ReverbEffect>& effects :
         {std::vector{Reverb("A", 0, 1.0)}, std::vector<steps::ReverbEffect>{}})
    {
        PerformanceBase perf = OneNote();
        perf.reverb_times = {{0, 1.0}};
        steps::SetReverbTimes(perf, effects);
        XSFLIB_CHECK(perf.reverb_times.empty());
        XSFLIB_CHECK(perf.approximations.empty());
    }
}

// An effect without a time gets none, and the approximations say so, with the notes that send.
void TestUnknownTime()
{
    PerformanceBase perf = OneNote();
    steps::ReverbEffect effect = Reverb("the reverb", 10, 1.0);
    effect.sends.notes = 3;
    effect.times.clear();
    steps::SetReverbTimes(perf, std::vector{effect});
    XSFLIB_CHECK(perf.reverb_times.empty());
    const Approximations unknown = {{"reverb time of the reverb (unknown: the synth's default)", 3}};
    XSFLIB_CHECK(perf.approximations == unknown);
}

// The approximations name an effect by its kind, and a time outside the range of Reverb Time. The time stays as it is.
void TestApproximations()
{
    const auto approximations = [](steps::ReverbKind kind, double seconds)
    {
        PerformanceBase perf = OneNote();
        steps::ReverbEffect effect = Reverb("effect", 10, seconds);
        effect.kind = kind;
        steps::SetReverbTimes(perf, std::vector{effect});
        XSFLIB_CHECK(perf.reverb_times.size() == 1);
        XSFLIB_CHECK(perf.reverb_times.front().seconds == seconds);

        return perf.approximations;
    };

    using enum steps::ReverbKind;
    XSFLIB_CHECK(approximations(kReverb, 1.0).empty());
    XSFLIB_CHECK(approximations(kEcho, 1.0) ==
                 (Approximations{{"effect as CC91, the synth's reverb, with the decay of the repeats", 1}}));
    XSFLIB_CHECK(approximations(kChorus, 1.0) == (Approximations{{"effect as CC91, the synth's reverb", 1}}));
    XSFLIB_CHECK(approximations(kReverb, 0.0) ==
                 (Approximations{{"reverb time of 0.00 s (MIDI stores 0.37 s to 8.8 s)", 1}}));
    XSFLIB_CHECK(approximations(kReverb, 9.5) ==
                 (Approximations{{"reverb time of 9.50 s (MIDI stores 0.37 s to 8.8 s)", 1}}));
}

// A time after the last event is dropped, and one on it stays. The file then ends where it ends without times. A first
// time after the last event counts from tick 0.
void TestLateTimes()
{
    PerformanceBase perf = OneNote();
    steps::ReverbEffect effect = Reverb("A", 10, 1.0);
    effect.times = {{0, 1.0}, {50, 2.0}, {kLastEvent, 3.0}, {kLastEvent + 1, 4.0}, {5000, 5.0}};
    steps::SetReverbTimes(perf, std::vector{effect});
    XSFLIB_CHECK(perf.reverb_times.size() == 3);
    XSFLIB_CHECK(perf.reverb_times.back().seconds == 3.0);

    // The last tick of the file's tracks: the same as in the file without times.
    const auto end_of_tracks = [](const PerformanceBase& written)
    {
        uint64_t last = 0;
        for (const seqlib::midi::Track& track : seqlib::midi::Read(FileOf(written)).tracks)
        {
            last = std::max(last, track.end_tick);
        }

        return last;
    };
    XSFLIB_CHECK(end_of_tracks(perf) == end_of_tracks(OneNote()));
    XSFLIB_CHECK(FileOf(perf) != FileOf(OneNote()));

    PerformanceBase late = OneNote();
    effect.times = {{5000, 5.0}};
    steps::SetReverbTimes(late, std::vector{effect});
    XSFLIB_CHECK(late.reverb_times.size() == 1);
    XSFLIB_CHECK(end_of_tracks(late) == end_of_tracks(OneNote()));
}

// A run that contains too little of the decay is made again at twice the length, up to the longest run. A decay without
// an end has no time.
void TestMeasureEffect()
{
    constexpr double kRate = 4000.0;

    // Runs MeasureEffect on a tone at 250 Hz that falls by 60 dB in `rt` seconds.
    std::vector<double> runs;
    const auto measure = [&runs](double rt)
    {
        const auto respond = [&runs, rt](double seconds)
        {
            runs.push_back(seconds);
            std::vector<double> samples;
            for (std::size_t i = 0; i < static_cast<std::size_t>(seconds * kRate); i++)
            {
                const double t = static_cast<double>(i) / kRate;
                samples.push_back(std::pow(10.0, -3.0 * t / rt) * std::sin(2.0 * std::numbers::pi * 250.0 * t));
            }

            return std::vector{samples, samples};
        };
        runs.clear();

        return steps::MeasureEffect(respond, kRate);
    };

    const std::optional<double> near = measure(2.0);
    XSFLIB_CHECK(near && std::abs(*near / 2.0 - 1.0) < 0.01);
    XSFLIB_CHECK(runs == std::vector{10.0});

    // The last tenth of a run of 20 s contains -36 dB of this decay, and that of 40 s -72 dB.
    const std::optional<double> slow = measure(30.0);
    XSFLIB_CHECK(slow && std::abs(*slow / 30.0 - 1.0) < 0.01);
    XSFLIB_CHECK(runs == (std::vector{10.0, 20.0, 40.0}));

    XSFLIB_CHECK(!measure(1e6));
    XSFLIB_CHECK(runs == (std::vector{10.0, 20.0, 40.0, 80.0}));
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("sequence_export_reverb_times",
                                    []
                                    {
                                        TestSends();
                                        TestLargestSum();
                                        TestNoSend();
                                        TestUnknownTime();
                                        TestApproximations();
                                        TestLateTimes();
                                        TestMeasureEffect();
                                    });
}
