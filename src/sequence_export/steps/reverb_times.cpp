// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/steps/reverb_times.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>

namespace ntdlib::sequence_export::steps
{

namespace
{

using ReverbTime = seqlib::midi::Performance::ReverbTime;

// The number of parts that a track can have.
constexpr std::size_t kParts = 256;

// The sends of one track (SendsOf).
void AddSends(const std::vector<seqlib::midi::TrackEvent>& events, const std::function<bool(uint32_t)>& counts,
              ReverbSends& sends)
{
    std::array<uint8_t, kParts> send{};
    for (const seqlib::midi::TrackEvent& e : events)
    {
        if (e.kind == seqlib::midi::EventKind::kReverb)
        {
            send[e.part] = e.value;
        }
        else if (e.kind == seqlib::midi::EventKind::kNoteOn && send[e.part] > 0 &&
                 (counts == nullptr || counts(e.note)))
        {
            sends.sum += send[e.part];
            sends.notes++;
        }
    }
}

// `seconds` in decimal, such as "0.24".
std::string TwoDecimals(double seconds)
{
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.2f", seconds);

    return text.data();
}

// The approximation of an effect that isn't a reverb.
std::string KindText(const ReverbEffect& effect)
{
    const char* decay = effect.kind == ReverbKind::kEcho ? ", with the decay of the repeats" : "";

    return effect.name + " as CC91, the synth's reverb" + decay;
}

} // namespace

ReverbSends SendsOf(const seqlib::midi::Performance& perf, const std::function<bool(uint32_t)>& counts)
{
    ReverbSends sends;
    for (const std::vector<seqlib::midi::TrackEvent>& events : perf.tracks)
    {
        AddSends(events, counts, sends);
    }

    return sends;
}

ReverbTimes ChooseReverbTimes(std::span<const ReverbEffect> effects, uint32_t last_event_tick)
{
    ReverbTimes out;

    const auto fewer_sends = [](const ReverbEffect& a, const ReverbEffect& b)
    {
        return a.sends.sum < b.sends.sum;
    };
    const auto chosen = std::ranges::max_element(effects, fewer_sends);
    if (chosen == effects.end() || chosen->sends.notes == 0)
    {
        return out;
    }

    for (const ReverbEffect& other : effects)
    {
        if (&other != &*chosen && other.sends.notes > 0)
        {
            out.approximations[other.name + " as the reverb of " + chosen->name] += other.sends.notes;
        }
    }

    const uint32_t notes = chosen->sends.notes;
    if (chosen->kind != ReverbKind::kReverb)
    {
        out.approximations[KindText(*chosen)] += notes;
    }
    if (chosen->times.empty())
    {
        out.approximations["reverb time of " + chosen->name + " (unknown: the synth's default)"] += notes;

        return out;
    }

    for (const ReverbTime& time : chosen->times)
    {
        // The first time counts from tick 0, whatever its tick (seqlib's reverb.h). A later time past the last event
        // would make the file longer.
        if (!out.times.empty() && time.tick > last_event_tick)
        {
            break;
        }

        out.times.push_back(time);
        if (!seqlib::midi::ReverbTimeFits(time.seconds))
        {
            out.approximations["reverb time of " + TwoDecimals(time.seconds) + " s (MIDI stores 0.37 s to 8.8 s)"] =
                notes;
        }
    }

    return out;
}

std::optional<double> EchoReverbTime(double delay, double gain)
{
    if (delay <= 0 || gain <= 0 || gain >= 1)
    {
        return std::nullopt;
    }

    return delay * 60.0 / (-20.0 * std::log10(gain));
}

std::string EightBitTail(std::string_view name)
{
    return "reverb time of " + std::string(name) + " without the console's 8-bit rounding, which ends its tail";
}

void AddEightBitTail(std::map<std::string, uint32_t>& approximations, std::string_view name, bool timed,
                     const ReverbSends& sends)
{
    if (timed && sends.notes > 0)
    {
        approximations[EightBitTail(name)] += sends.notes;
    }
}

std::string NameOnBusA(ReverbKind kind)
{
    switch (kind)
    {
    case ReverbKind::kChorus:
        return "the chorus on bus A";

    case ReverbKind::kEcho:
        return "the delay on bus A";

    default:
        return "the reverb on bus A";
    }
}

} // namespace ntdlib::sequence_export::steps
