// SPDX-License-Identifier: MIT

// The reverb times of a conversion's MIDI files: the sends that a piece's notes make, the time of an effect from a run
// of its model, and the choice of the effect whose time the file gets. General MIDI 2 has one reverb for a file.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "seqlib/midi/performance.h"
#include "seqlib/midi/reverb.h"

namespace ntdlib::sequence_export::steps
{

// The sends of a piece's notes to an effect.
struct ReverbSends
{
    double sum = 0;     // of the sends, each at the start of its note
    uint32_t notes = 0; // the notes with a send
};

// Returns the sends that `perf` writes as CC91: for each note, the value of its part as the note starts. A part that
// hasn't sent CC91 sends nothing. Only the notes whose IDs `counts` accepts count, where the caller gives it.
ReverbSends SendsOf(const seqlib::midi::Performance& perf, const std::function<bool(uint32_t)>& counts = nullptr);

// The kind of an effect, for the approximations.
enum class ReverbKind
{
    kReverb,
    kEcho,   // a delay or an echo line, with the decay of the repeats
    kChorus, // a chorus or a flange: a delay line
};

// An effect that a piece's notes send to through CC91.
struct ReverbEffect
{
    std::string name; // for the approximations, such as "the reverb on bus B"
    ReverbKind kind = ReverbKind::kReverb;
    ReverbSends sends;

    // The effect's time and its changes, in order of tick. Empty if no model gives the time: the effect isn't known, or
    // its response gives none (MeasureEffect).
    std::vector<seqlib::midi::Performance::ReverbTime> times;
};

// The reverb times that a piece gets, and the approximations, each with the number of notes.
struct ReverbTimes
{
    std::vector<seqlib::midi::Performance::ReverbTime> times;
    std::map<std::string, uint32_t> approximations;
};

// Returns the times of the effect of `effects` with the largest sum of sends, the first of equal ones. Without a send,
// or without a time of that effect, there are none. A time after the last event, at `last_event_tick`, is dropped. The
// first time of all counts from tick 0 and stays. The file therefore keeps its length.
//
// The approximations list each other effect with a send, a time that MIDI can't store, an effect that isn't a reverb,
// and an effect without a time. Each counts the notes that send to the effect.
ReverbTimes ChooseReverbTimes(std::span<const ReverbEffect> effects, uint32_t last_event_tick);

// Sets the reverb times of `perf`, a performance of sequence_export, to those of `effects` (ChooseReverbTimes).
template <typename Performance>
void SetReverbTimes(Performance& perf, std::span<const ReverbEffect> effects)
{
    const ReverbTimes chosen = ChooseReverbTimes(effects, perf.LastEventTick());
    perf.reverb_times = chosen.times;
    for (const auto& [what, notes] : chosen.approximations)
    {
        perf.approximations[what] += notes;
    }
}

// Returns the reverb time of an echo whose repeats come `delay` seconds apart, each `gain` times the one before: the
// time in which the repeats fall by 60 dB. None where the repeats don't fall: a gain of 0 or less, or of 1 or more.
std::optional<double> EchoReverbTime(double delay, double gain);

// Returns the approximation of the time of the echo `name` where the console rounds each repeat to its 8-bit points.
// The time leaves the rounding out, and the console's tail ends sooner.
std::string EightBitTail(std::string_view name);

// Adds EightBitTail(name) to `approximations`, counted by the notes of `sends`, where the file has a time from the echo
// (`timed`) and a note sends to it.
void AddEightBitTail(std::map<std::string, uint32_t>& approximations, std::string_view name, bool timed,
                     const ReverbSends& sends);

// The seconds of the first run and of the longest run of MeasureEffect. Ten seconds contain every time that MIDI
// stores, and ten repeats of a delay of up to a second.
inline constexpr double kFirstReverbRun = 10.0;
inline constexpr double kLongestReverbRun = 80.0;

// Returns the reverb time of an effect (seqlib::midi::MeasureReverbTime), or no value where no run gives one.
// `respond(seconds)` runs the effect's model for that long and returns the samples of each channel of its output at
// `sample_rate`. Each run lasts twice as long as the one before.
//
// The input is one impulse, the same on the left and the right, as a note at the centre sends it. The output doesn't
// contain the direct sound. An integer model gets an impulse near full scale.
template <typename Respond>
std::optional<double> MeasureEffect(const Respond& respond, double sample_rate)
{
    std::optional<double> time;
    for (double seconds = kFirstReverbRun; !time && seconds <= kLongestReverbRun; seconds *= 2)
    {
        const std::vector<std::vector<double>> channels = respond(seconds);
        time = seqlib::midi::MeasureReverbTime(channels, sample_rate);
    }

    return time;
}

// The left and right output of an effect on one impulse, for MeasureEffect's `respond`. `Frame` is a frame of the
// effect's bus: `channels`, an array of channels of one frame's samples, left first, then right. The run lasts
// `seconds` at `sample_rate` and one frame more. Its first frame runs empty, before the impulse: an effect may leave
// its first frame after its start-up alone. `impulse` is the first sample of the left and the right in the second
// frame. `process(frame)` runs one frame of the effect in place.
template <typename Frame, typename Process>
std::vector<std::vector<double>> ImpulseResponse(double seconds, double sample_rate, int32_t impulse,
                                                 const Process& process)
{
    const std::size_t frame_samples = Frame{}.channels[0].size();
    const auto frames = static_cast<int>(seconds * sample_rate / static_cast<double>(frame_samples)) + 1;
    std::vector<std::vector<double>> output(2);
    for (int f = 0; f <= frames; f++)
    {
        Frame frame{};
        if (f == 1)
        {
            frame.channels[0][0] = impulse;
            frame.channels[1][0] = impulse;
        }

        process(frame);
        if (f >= 1)
        {
            for (std::size_t c = 0; c < output.size(); c++)
            {
                output[c].insert(output[c].end(), frame.channels[c].begin(), frame.channels[c].end());
            }
        }
    }

    return output;
}

// The name of an effect on bus A whose kind isn't known, for the approximations.
inline constexpr char kEffectOnBusA[] = "the effect on bus A";

// The name of an effect of the kind `kind` on bus A, for the approximations: "the reverb on bus A", "the delay on bus
// A" or "the chorus on bus A".
std::string NameOnBusA(ReverbKind kind);

// The reverb times of the effects measured so far (MeasureEffect), by a key that names each effect's model and
// parameters. The first measure of each key is kept for later calls. Any thread may call Time.
template <typename Key>
class EffectTimes
{
public:
    // The time of the effect `key`. `respond` runs its model as MeasureEffect's does. It returns no channels where the
    // effect doesn't start, and the effect then has no time.
    template <typename Respond>
    std::optional<double> Time(const Key& key, const Respond& respond, double sample_rate)
    {
        {
            const std::scoped_lock lock(mutex_);
            const auto known = times_.find(key);
            if (known != times_.end())
            {
                return known->second;
            }
        }

        std::optional<double> time;
        if (!respond(0.0).empty())
        {
            time = MeasureEffect(respond, sample_rate);
        }

        const std::scoped_lock lock(mutex_);
        times_.emplace(key, time);

        return time;
    }

private:
    std::mutex mutex_;
    std::map<Key, std::optional<double>> times_;
};

} // namespace ntdlib::sequence_export::steps
