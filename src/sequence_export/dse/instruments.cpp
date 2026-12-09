// SPDX-License-Identifier: MIT

// DSE's instruments (see instruments.h).

#include "ntdlib/sequence_export/dse/instruments.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "seqlib/sf2/soundfont.h"
#include "seqlib/sf2/sources.h"
#include "seqlib/sf2/units.h"
#include "seqlib/sfz/opcodes.h"
#include "xsflib/bytes.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/dse/player.h"
#include "ntdlib/linear_system.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/rvl/ax/pb.h"
#include "ntdlib/sdat/decode.h"
#include "ntdlib/sequence_export/dse/performance.h"
#include "ntdlib/sequence_export/linear_pan.h"
#include "ntdlib/sequence_export/psg_samples.h"
#include "ntdlib/sequence_export/sf2_limits.h"
#include "ntdlib/wave/adpcm.h"
#include "sequence_export/key_runs.h"

namespace ntdlib::sequence_export::dse
{
namespace
{

using ntdlib::dse::EnvelopeValues;
using ntdlib::dse::SplitView;

// The ticks of an envelope that the fits read: 200 s of ticks of the nominal length, and at least 20,000 ticks.
// SoundFont's slowest decay takes about 102 s.
constexpr int kEnvelopeTicks = 20000;
constexpr int64_t kEnvelopeMicroseconds = 200'000'000;

// The most samples that a fit sums. A longer stretch of levels takes every nth.
constexpr std::size_t kFitSamples = 2000;

// The formats of a wave's byte 0x13 that play the PSG and the noise.
constexpr uint8_t kPsgFormat = 3;
constexpr uint8_t kNoiseFormat = 4;

// The rate of a SoundFont's sample whose wave gives a rate of 0. A SoundFont's sample requires a rate.
constexpr uint32_t kDefaultSampleRate = 32728;

// The minimum of `error` between `low` and `high`, by a scan and a search of golden sections.
double Minimum(const std::function<double(double)>& error, double low, double high)
{
    // A fit's error can stay flat over part of the range, such as a fall that ends before the first tick. A scan finds
    // the stretch of the lowest error, and a golden-section search narrows it.
    constexpr int kScan = 64;
    const double step = (high - low) / kScan;
    int best = 0;
    double best_error = error(low);
    for (int i = 1; i <= kScan; i++)
    {
        if (const double e = error(low + step * i); e < best_error)
        {
            best = i;
            best_error = e;
        }
    }

    const double full_low = low;
    const double full_high = high;
    low = std::max(full_low, full_low + step * (best - 1));
    high = std::min(full_high, full_low + step * (best + 1));

    constexpr double kRatio = 0.6180339887498949;
    double a = high - kRatio * (high - low);
    double b = low + kRatio * (high - low);
    double error_a = error(a);
    double error_b = error(b);
    for (int i = 0; i < 80; i++)
    {
        if (error_a <= error_b)
        {
            high = b;
            b = a;
            error_b = error_a;
            a = high - kRatio * (high - low);
            error_a = error(a);
        }
        else
        {
            low = a;
            a = b;
            error_a = error_b;
            b = low + kRatio * (high - low);
            error_b = error(b);
        }
    }

    return (low + high) / 2.0;
}

// The attenuation of an amplitude in centibels, up to 1440.
double Centibels(double amplitude)
{
    return amplitude > 0.0 ? std::min<double>(-200.0 * std::log10(amplitude), seqlib::sf2::kMaxCentibels)
                           : double{seqlib::sf2::kMaxCentibels};
}

// The time of SoundFont's linear ramp whose amplitudes come closest to `levels`, tick by tick, in the least squares.
// The ramp ends within the levels. A tick takes `tick_ms`.
double FitRamp(std::span<const uint8_t> levels, double tick_ms)
{
    const double full_ms = static_cast<double>(levels.size()) * tick_ms;
    const auto error = [&](double ramp_ms)
    {
        double sum = 0.0;
        for (std::size_t k = 0; k < levels.size(); k++)
        {
            const double t = (static_cast<double>(k) + 0.5) * tick_ms;
            const double d = LevelAmplitude(levels[k]) - std::min(1.0, t / ramp_ms);
            sum += d * d;
        }

        return sum;
    };
    return Minimum(error, 0.001, full_ms);
}

// The time of a fall of 100 dB that comes closest to `levels`, tick by tick, in amplitude in the least squares. The
// fall starts from full level and stops at `sustain_cb`. A tick takes `tick_ms`.
double FitFall(std::span<const uint8_t> levels, double sustain_cb, double tick_ms)
{
    const std::size_t step = std::max<std::size_t>(levels.size() / kFitSamples, 1);
    const double floor_db = -sustain_cb / 10.0;
    const auto error = [&](double log_ms)
    {
        const double fall_ms = std::exp(log_ms);
        double sum = 0.0;
        for (std::size_t k = 0; k < levels.size(); k += step)
        {
            const double t = (static_cast<double>(k) + 0.5) * tick_ms;
            const double db = std::max(-seqlib::sf2::kEnvelopeFallDb * t / fall_ms, floor_db);
            const double d = LevelAmplitude(levels[k]) - std::pow(10.0, db / 20.0);
            sum += d * d;
        }

        return sum;
    };
    return std::exp(Minimum(error, std::log(0.001), std::log(kSlowestSf2DecayMs)));
}

// The release's time of a fall of 100 dB for a release that takes `ticks` of `tick_ms`. The driver's release falls
// linearly in level from where it starts to 0, in the same time from any level. Its shape relative to its start is
// therefore the same from any level, and so is its fit.
double FitRelease(int32_t ticks, double tick_ms)
{
    // The fit of a release from full level over 1,000 ticks, for each length of a tick. Conversions on several threads
    // share the fits, under the lock.
    static std::mutex mutex;
    static std::map<double, double> ratios;
    double ratio = 0.0;
    {
        const std::lock_guard lock(mutex);
        auto found = ratios.find(tick_ms);
        if (found == ratios.end())
        {
            std::vector<uint8_t> levels(2000, 0);
            for (std::size_t k = 0; k < 1000; k++)
            {
                levels[k] = static_cast<uint8_t>(std::lround(127.0 * (1.0 - (static_cast<double>(k) + 1.0) / 1000.0)));
            }
            found = ratios.emplace(tick_ms, FitFall(levels, seqlib::sf2::kMaxCentibels, tick_ms) / (1000.0 * tick_ms))
                        .first;
        }
        ratio = found->second;
    }

    return ratio * ticks * tick_ms;
}

// Fits the driver's envelope of `e`. The levels before the release start at the attack's start level, rise to their
// peak, hold it, then fall to a level that they keep or to 0. The ramp fits the rise. The hold takes the rest of the
// rise and the ticks at the peak. The decay fits the fall to a sustain at the level that the envelope keeps, or to
// silence. A fall can start in the first tick or in the tick that ends the attack. The peak is then a step below full
// level. An envelope that stays at a peak below full level keeps it as its sustain. The driver's ticks take
// `tick_microseconds` in the game's settings.
EnvelopeFit FitEnvelope(const EnvelopeValues& e, int tick_microseconds)
{
    const double tick_ms = ntdlib::dse::TickMs(tick_microseconds);
    const int ticks = std::max(
        kEnvelopeTicks, static_cast<int>((kEnvelopeMicroseconds + tick_microseconds - 1) / tick_microseconds));
    const std::vector<uint8_t> levels = ntdlib::dse::EnvelopeLevels(e, tick_microseconds, ticks);
    EnvelopeFit fit;
    if (const std::optional<int32_t> release =
            ntdlib::dse::EnvelopeTicks(e.multiplier, e.release_time, tick_microseconds))
    {
        fit.release_ms = FitRelease(std::max(*release, 1), tick_ms);
    }
    else
    {
        fit.release_ms = kSlowestSf2DecayMs;
    }

    const auto peak_at = std::ranges::max_element(levels);
    const int peak = *peak_at;
    const auto fall = std::find_if(peak_at, levels.end(), [peak](uint8_t level) { return level != peak; });
    if (peak < 127 && fall == levels.end())
    {
        fit.sustain_cb = Centibels(LevelAmplitude(levels.back()));
        return fit;
    }

    const auto rise = static_cast<std::size_t>(peak_at - levels.begin());
    if (rise > 0)
    {
        fit.ramp_ms = FitRamp(std::span(levels).first(rise + 1), tick_ms);
    }
    fit.hold_ms = static_cast<double>(fall - levels.begin()) * tick_ms - fit.ramp_ms;

    if (fall == levels.end())
    {
        return fit;
    }

    // The level that the envelope keeps: its last, where it holds it for the last tenth of the ticks.
    const uint8_t last = levels.back();
    const bool keeps =
        std::all_of(levels.end() - ticks / 10, levels.end(), [last](uint8_t level) { return level == last; });
    fit.sustain_cb = keeps ? Centibels(LevelAmplitude(last)) : double{seqlib::sf2::kMaxCentibels};

    // The fit reads the fall and as many ticks again after it settles, or the rest of the ticks.
    auto end = levels.end();
    if (keeps)
    {
        const auto settled =
            std::find_if(levels.rbegin(), levels.rend(), [last](uint8_t level) { return level != last; }).base();
        end = settled + std::min(settled - fall + 1, levels.end() - settled);
    }
    const std::span<const uint8_t> falling(fall - 1, end);
    fit.decay_ms = falling.size() > 1 ? FitFall(falling, fit.sustain_cb, tick_ms) : 0.0;

    return fit;
}

// The key of the caches of envelopes: the tick and the envelope's values.
using EnvelopeKey = std::pair<int, std::array<uint8_t, 8>>;
EnvelopeKey KeyOf(const EnvelopeValues& e, int tick_microseconds)
{
    return {tick_microseconds,
            {e.multiplier, e.attack_begin, e.attack_time, e.decay_time, e.sustain_level, e.hold_time, e.sustain_time,
             e.release_time}};
}

// A cache of a value of each key, made on first use. Conversions on several threads share a cache, under its lock. The
// entries never move or change.
template <typename Key, typename T>
class Cache
{
public:
    // The value of `key`: `make`'s, the first time.
    template <typename Make>
    const T& Get(const Key& key, Make make)
    {
        const std::lock_guard lock(mutex_);
        if (const auto found = values_.find(key); found != values_.end())
        {
            return found->second;
        }

        return values_.emplace(key, make()).first->second;
    }

private:
    std::mutex mutex_;
    std::map<Key, T> values_;
};

// Returns the fit of `e` with a tick of `tick_microseconds`, from a cache of the envelopes fitted so far.
const EnvelopeFit& FitOf(const EnvelopeValues& e, int tick_microseconds)
{
    static Cache<EnvelopeKey, EnvelopeFit> fits;
    return fits.Get(KeyOf(e, tick_microseconds), [&] { return FitEnvelope(e, tick_microseconds); });
}

// The split's value, or the channel's where the channel sets one.
uint8_t Pick(uint8_t channel, uint8_t split)
{
    return channel <= 0x7F ? channel : split;
}

// The rate of the sound unit's timers: half the system clock.
constexpr double kTimerHz = ntdlib::ntr::kSystemClockHz / 2.0;

// AX's rate on the Wii, and the ratio of a voice that plays its wave at that rate (16.16).
constexpr double kAxRate = ntdlib::rvl::ax::kSampleRate;
constexpr double kAxRatioOne = 65536.0;

// The cents above `sample_rate` at which a voice of a wave of `format` plays at `pitch`, in 256ths of a semitone, in
// `build`, or nothing where the timer gives no rate. The driver's commands give the channel the timer's low 16 bits.
// The PSG's lowest keys pass 0xFFFF and play higher. In the revolution build, AX plays the voice at 32,000 Hz times
// the ratio of SSD's frequency at `pitch` (dse::RevolutionRatio), and the wave's format and rate don't enter.
std::optional<double> PitchCents(ntdlib::dse::Build build, uint8_t format, uint32_t sample_rate, uint16_t pitch)
{
    if (build == ntdlib::dse::Build::kRevolution)
    {
        const uint32_t ratio = ntdlib::dse::RevolutionRatio(ntdlib::dse::RevolutionFrequency(pitch));
        if (ratio == 0 || sample_rate == 0)
        {
            return std::nullopt;
        }

        return 1200.0 * std::log2(kAxRate * ratio / kAxRatioOne / sample_rate);
    }

    const int32_t timer = ntdlib::dse::VoiceTimer(pitch, format) & 0xFFFF;
    if (timer == 0 || sample_rate == 0)
    {
        return std::nullopt;
    }

    // The PSG's and the noise's timers step them once a period, kPsgStepSamples samples of their waves.
    const double rate = kTimerHz / timer * (format >= kPsgFormat ? ntdlib::sequence_export::kPsgStepSamples : 1);
    return 1200.0 * std::log2(rate / sample_rate);
}

// PitchCents for key `key` of `zone` without a bend.
std::optional<double> KeyCents(const PresetZone& zone, uint32_t sample_rate, int key)
{
    return PitchCents(zone.build, zone.format, sample_rate, static_cast<uint16_t>(zone.tuning + (key << 8)));
}

// The volume LFOs of `shapes` at note level `level` (VolumeLfosAt).
VolumeSwing VolumeLfosAtLevel(const std::vector<LfoShape>& shapes, double level)
{
    VolumeSwing sum;
    bool first = true;
    for (const LfoShape& shape : shapes)
    {
        if (shape.output != kVolumeOutput)
        {
            continue;
        }

        const VolumeSwing swing = VolumeSwingAt(shape, level);
        sum.shift += swing.shift;
        sum.power_mean += swing.power_mean;
        if (first)
        {
            sum.swing = swing.swing;
            first = false;
        }
    }

    return sum;
}

// The values of the four modulators of VelocityAmounts at `velocity`, for amounts of 1: SoundFont's negative linear and
// negative concave sources of the velocity, as players read them (section 8.2.1).
std::array<double, 4> VelocityTerms(int velocity)
{
    const double l = seqlib::sf2::SourceValueAt(seqlib::sf2::kSrcVelocityLinearNegative, velocity);
    const double c = seqlib::sf2::SourceValueAt(seqlib::sf2::kSrcVelocityConcaveNegative, velocity);
    return {l, c, l * c, c * c};
}

// The amounts that fit `changes` at `velocities` best by least squares, from the normal equations. A term that the
// velocities can't tell apart from the others takes no amount.
VelocityAmounts FitVelocities(const std::vector<int>& velocities, const std::vector<double>& changes)
{
    constexpr std::size_t kTerms = 4;
    std::vector<std::vector<double>> m(kTerms, std::vector<double>(kTerms));
    std::vector<double> v(kTerms);
    for (std::size_t i = 0; i < velocities.size(); i++)
    {
        const std::array<double, kTerms> terms = VelocityTerms(velocities[i]);
        for (std::size_t r = 0; r < kTerms; r++)
        {
            for (std::size_t c = 0; c < kTerms; c++)
            {
                m[r][c] += terms[r] * terms[c];
            }
            v[r] += terms[r] * changes[i];
        }
    }

    const std::vector<double> x = SolveLinearSystem(std::move(m), std::move(v));
    return {.linear = x[0], .concave = x[1], .linear_concave = x[2], .concave_squared = x[3]};
}

// The value of `amounts` at `velocity`.
double AmountAt(const VelocityAmounts& amounts, int velocity)
{
    const std::array<double, 4> terms = VelocityTerms(velocity);
    return amounts.linear * terms[0] + amounts.concave * terms[1] + amounts.linear_concave * terms[2] +
           amounts.concave_squared * terms[3];
}

// The velocities of `zone` that sound: a velocity of 0 is a note-off.
std::pair<int, int> SoundingVelocities(const PresetZone& zone)
{
    return {std::max<int>(zone.low_velocity, 1), zone.high_velocity};
}

// The key of the caches of a zone's volume LFOs: each one's waveform, offset and depth, the zone's volume and
// velocities, the most that the zone can play above its level, and the most ranges of its velocities.
using VolumeLfoKey = std::tuple<std::vector<std::array<double, 3>>, std::array<uint8_t, 3>, std::array<double, 2>>;
VolumeLfoKey VolumeKeyOf(const std::vector<LfoShape>& shapes, const PresetZone& zone, double most_db = 0.0,
                         std::size_t most_ranges = 0)
{
    VolumeLfoKey key{
        {}, {zone.volume, zone.low_velocity, zone.high_velocity}, {most_db, static_cast<double>(most_ranges)}};
    for (const LfoShape& shape : shapes)
    {
        if (shape.output == kVolumeOutput)
        {
            std::get<0>(key).push_back({static_cast<double>(shape.waveform), shape.offset, shape.depth});
        }
    }

    return key;
}

// VolumeLfoVelocityOf's fit, made once for each zone's volume LFOs.
VolumeLfoVelocity FitVolumeLfoVelocity(const std::vector<LfoShape>& shapes, const PresetZone& zone)
{
    // The velocities at which no volume LFO takes the note's level to 0.
    const auto [low, high] = SoundingVelocities(zone);
    const auto sounds = [&](int velocity)
    {
        const double level = velocity * zone.volume / 127.0;
        return std::ranges::all_of(shapes, [level](const LfoShape& s)
                                   { return s.output != kVolumeOutput || level + s.offset - std::abs(s.depth) > 0.0; });
    };
    std::vector<int> velocities;
    for (int velocity = low; velocity <= high; velocity++)
    {
        if (sounds(velocity))
        {
            velocities.push_back(velocity);
        }
    }
    if (velocities.size() < 4)
    {
        velocities.clear();
        for (int velocity = low; velocity <= high; velocity++)
        {
            velocities.push_back(velocity);
        }
    }

    const VolumeSwing full = VolumeLfosAt(shapes, zone, 127);
    std::vector<double> attenuation;
    std::vector<double> swing;
    for (const int velocity : velocities)
    {
        const VolumeSwing at = VolumeLfosAt(shapes, zone, velocity);
        attenuation.push_back(-10.0 * (at.shift - full.shift));
        swing.push_back(10.0 * (at.swing - full.swing));
    }

    return {.attenuation = FitVelocities(velocities, attenuation), .swing = FitVelocities(velocities, swing)};
}

// MeanPowerRanges's ranges, made once for each zone's volume LFOs.
std::vector<MeanPowerRange> MakeMeanPowerRanges(const std::vector<LfoShape>& shapes, const PresetZone& zone,
                                                double most_db, std::size_t most_ranges)
{
    const auto [low, high] = SoundingVelocities(zone);
    const auto power = [&](int velocity)
    {
        return std::min(VolumeLfosAt(shapes, zone, velocity).power_mean, most_db);
    };
    std::vector<MeanPowerRange> ranges;
    int top = high;
    while (top >= low)
    {
        // The first range plays its highest velocity's mean power, and grows down while the others stay within
        // kMeanPowerRangeDb of it. Each other range grows down while its mean powers span at most twice
        // kMeanPowerRangeDb, and plays their middle.
        const bool first = ranges.empty();
        const bool last = ranges.size() + 1 >= most_ranges;
        double lowest = power(top);
        double highest = lowest;
        int bottom = top;
        while (bottom > low)
        {
            const double next = power(bottom - 1);
            const double span = first ? std::abs(next - power(top)) : std::max(highest, next) - std::min(lowest, next);
            if (!last && span > (first ? 1.0 : 2.0) * kMeanPowerRangeDb)
            {
                break;
            }

            lowest = std::min(lowest, next);
            highest = std::max(highest, next);
            bottom--;
        }

        ranges.push_back({.low_velocity = static_cast<uint8_t>(bottom),
                          .high_velocity = static_cast<uint8_t>(top),
                          .power_mean = first ? power(top) : (lowest + highest) / 2.0});
        top = bottom - 1;
    }

    std::ranges::reverse(ranges);
    if (!ranges.empty())
    {
        ranges.front().low_velocity = zone.low_velocity;
    }

    return ranges;
}

// The DSP ADPCM wave whose header is at `position` of `samples` (dse::DspWaveHeader), at `sample_rate`, or nothing
// where the header doesn't fit. AX decodes the wave from its first frame with the header's history, and a repeat of a
// loop from the loop's (wave::AddDspAdpcmRepeat). A one-shot wave ends at its last sample, and a loop at the address
// of the header's end. Each problem gives a line in `warnings`, named `name`.
std::optional<Pcm> DecodeDspWave(std::span<const uint8_t> samples, uint32_t position, uint32_t sample_rate,
                                 const std::string& name, std::vector<std::string>& warnings)
{
    const std::optional<ntdlib::dse::DspWaveHeader> header = ntdlib::dse::DspWaveHeaderAt(samples, position);
    if (!header)
    {
        warnings.push_back(name + ": the wave's DSP ADPCM header runs past its samples' end");
        return std::nullopt;
    }

    const std::span<const uint8_t> data = samples.subspan(position + ntdlib::dse::DspWaveHeader::kSize);
    const uint32_t loop_start = ntdlib::wave::DspAdpcmSampleAt(header->loop_start);
    const uint32_t loop_end = ntdlib::wave::DspAdpcmSampleAt(header->end) + 1;
    const bool loops = header->loops && loop_start < loop_end;
    const uint32_t length = loops ? loop_end : header->samples;

    Pcm pcm;
    pcm.sample_rate = sample_rate;
    std::vector<int16_t>& decoded = pcm.channels.emplace_back(ntdlib::wave::DecodeDspAdpcm(
        data, length, header->coefs, header->hist1, header->hist2, ntdlib::wave::DspAdpcmSum::kAccelerator));
    if (decoded.size() < length)
    {
        warnings.push_back(name + ": the wave runs past its samples' end (played with zeros)");
        decoded.resize(length, 0);
    }

    if (loops)
    {
        pcm.loop = true;
        pcm.loop_start = ntdlib::wave::AddDspAdpcmRepeat(
            decoded, data, loop_start, header->coefs, {header->loop_pred_scale, header->loop_hist1, header->loop_hist2},
            ntdlib::wave::DspAdpcmSum::kAccelerator);
        pcm.loop_end = static_cast<uint32_t>(decoded.size());
    }

    return pcm;
}

// The levels of the two sides that SSD's table of mix levels gives a voice at full level at `pan` (dse::RevolutionMix).
std::array<uint16_t, 2> RevolutionPanLevels(int pan)
{
    return ntdlib::dse::RevolutionMix(0x8000, static_cast<uint8_t>(std::clamp(pan, 0, 127)));
}

} // namespace

std::vector<PresetZone> PresetZones(const ntdlib::dse::WaveBank& bank, const PresetKey& key)
{
    const auto count = static_cast<int16_t>(xsflib::LoadLe16(&bank.header[0x48]));
    if (!bank.instruments || static_cast<int16_t>(key.program) >= count ||
        key.program >= bank.instruments->programs.size() || !bank.instruments->programs[key.program])
    {
        return {};
    }

    // The driver's search for a note's splits (0x0206D5C8): the splits from 0x60 on, up to the one whose index is the
    // last of the program's count.
    const std::vector<uint8_t> program = bank.instruments->programs[key.program]->Bytes();
    const auto wave_count = static_cast<int16_t>(xsflib::LoadLe16(&bank.header[0x46]));
    std::vector<PresetZone> zones;
    for (std::size_t at = 0x60; program[2] != 0 && at + SplitView::kSize <= program.size(); at += SplitView::kSize)
    {
        const SplitView split(std::span(program).subspan(at).first<SplitView::kSize>());
        const auto wave = static_cast<int16_t>(split.Wave());
        if (wave >= 0 && wave < wave_count && static_cast<std::size_t>(wave) < bank.waves.size() &&
            bank.waves[static_cast<std::size_t>(wave)] && split.LowKey() <= split.HighKey() &&
            split.LowVelocity() <= split.HighVelocity())
        {
            PresetZone zone;
            zone.low_key = std::min<uint8_t>(split.LowKey(), 127);
            zone.high_key = std::min<uint8_t>(split.HighKey(), 127);
            zone.low_velocity = std::min<uint8_t>(split.LowVelocity(), 127);
            zone.high_velocity = std::min<uint8_t>(split.HighVelocity(), 127);
            zone.wave = static_cast<uint16_t>(wave);
            zone.format = bank.waves[static_cast<std::size_t>(wave)]->bytes[0x13];
            zone.tuning = static_cast<int16_t>(split.Tuning() + (split.CoarseTuning() << 8));
            zone.volume = static_cast<uint8_t>(program[4] * split.Volume() / 127);
            zone.pan = split.Pan();
            zone.build = key.build;
            zone.channel_pan = key.channel_pan;

            // The oldest build plays a split's multiplier of 16 or more as 1 (0x020C44B4 in Luminous Arc's ARM9
            // binary).
            const EnvelopeValues& c = key.envelope;
            const uint8_t multiplier =
                ntdlib::dse::RulesOf(key.build) == ntdlib::dse::Build::kOldest && split.EnvelopeMultiplier() >= 0x10
                    ? 1
                    : split.EnvelopeMultiplier();
            zone.envelope = {.multiplier = Pick(c.multiplier, multiplier),
                             .attack_begin = Pick(c.attack_begin, split.AttackBegin()),
                             .attack_time = Pick(c.attack_time, split.AttackTime()),
                             .decay_time = Pick(c.decay_time, split.DecayTime()),
                             .sustain_level = Pick(c.sustain_level, split.SustainLevel()),
                             .hold_time = Pick(c.hold_time, split.HoldTime()),
                             .sustain_time = Pick(c.sustain_time, split.SustainTime()),
                             .release_time = Pick(c.release_time, split.ReleaseTime())};

            // The driver takes the limits of key group 0 for a group past the bank's count (0x02073EDC). Group 0
            // allows any number of voices.
            const std::size_t group = split.KeyGroup() < bank.header[0x4A] ? split.KeyGroup() : 0;
            if (group < bank.instruments->key_groups.size() && bank.instruments->key_groups[group][0] != 0 &&
                bank.instruments->key_groups[group][2] == 1)
            {
                zone.exclusive_class = split.KeyGroup();
            }

            zones.push_back(zone);
        }

        if (split.Index() >= program[2] - 1)
        {
            break;
        }
    }

    return zones;
}

double PanPositionOf(ntdlib::dse::Build build, int pan)
{
    if (build != ntdlib::dse::Build::kRevolution)
    {
        return PanPosition(pan);
    }

    const std::array<uint16_t, 2> mix = RevolutionPanLevels(pan);
    return SidesPanPosition(mix[0], mix[1]);
}

double PanGainOf(ntdlib::dse::Build build, int pan)
{
    if (build != ntdlib::dse::Build::kRevolution)
    {
        return PanGain(pan);
    }

    const std::array<uint16_t, 2> mix = RevolutionPanLevels(pan);
    return SidesPanGain(mix[0], mix[1], 0x8000);
}

uint8_t PanControllerOf(ntdlib::dse::Build build, int pan)
{
    if (build != ntdlib::dse::Build::kRevolution)
    {
        return PanController(pan);
    }

    const std::array<uint16_t, 2> mix = RevolutionPanLevels(pan);
    return SidesPanController(mix[0], mix[1]);
}

double PanCutOf(ntdlib::dse::Build build)
{
    if (build != ntdlib::dse::Build::kRevolution)
    {
        return PanCut();
    }

    double loudest = 0.0;
    for (int pan = 0; pan < 128; pan++)
    {
        loudest = std::max(loudest, PanGainOf(build, pan));
    }

    return 200.0 * std::log10(loudest / PanGainOf(build, 64));
}

Sf2Envelope ConvertEnvelope(const EnvelopeValues& e, int tick_microseconds)
{
    using seqlib::sf2::ToTimecents;
    const EnvelopeFit& fit = FitOf(e, tick_microseconds);

    Sf2Envelope out;
    out.attack = ToTimecents(fit.ramp_ms, seqlib::sf2::kShortestTimecents, seqlib::sf2::kLongestTimecents);
    out.hold = ToTimecents(fit.hold_ms, seqlib::sf2::kShortestTimecents, seqlib::sf2::kLongestHoldTimecents);
    out.decay = ToTimecents(fit.decay_ms, seqlib::sf2::kShortestTimecents, seqlib::sf2::kLongestTimecents);
    out.sustain = static_cast<int>(std::lround(std::clamp<double>(fit.sustain_cb, 0.0, seqlib::sf2::kMaxCentibels)));
    out.release = ToTimecents(fit.release_ms, seqlib::sf2::kShortestTimecents, seqlib::sf2::kLongestTimecents);

    return out;
}

SfzEnvelope ConvertEnvelopeForSfz(const EnvelopeValues& e, int tick_microseconds)
{
    const EnvelopeFit& fit = FitOf(e, tick_microseconds);

    SfzEnvelope out;
    out.attack = fit.ramp_ms / 1000.0;
    out.hold = fit.hold_ms / 1000.0;
    out.decay = fit.decay_ms * seqlib::sfz::kEnvelopeFallDb / seqlib::sf2::kEnvelopeFallDb / 1000.0;
    out.sustain = 100.0 * std::pow(10.0, -fit.sustain_cb / 200.0);
    out.release = fit.release_ms * seqlib::sfz::kEnvelopeFallDb / seqlib::sf2::kEnvelopeFallDb / 1000.0;

    return out;
}

double LevelAmplitude(int level)
{
    const double v = level / 127.0;
    return v * v;
}

double EnvelopeFit::Held(double ms) const
{
    if (ms < ramp_ms)
    {
        return ms / ramp_ms;
    }

    const double fall_ms = ms - ramp_ms - hold_ms;
    if (fall_ms <= 0.0)
    {
        return 1.0;
    }

    const double floor_db = -sustain_cb / 10.0;
    const double db =
        decay_ms > 0.0 ? std::max(-seqlib::sf2::kEnvelopeFallDb * fall_ms / decay_ms, floor_db) : floor_db;
    return std::pow(10.0, db / 20.0);
}

double EnvelopeFit::Released(double ms) const
{
    return std::pow(10.0, -seqlib::sf2::kEnvelopeFallDb * std::max(ms, 0.0) / release_ms / 20.0);
}

EnvelopeFit EnvelopeFitOf(const EnvelopeValues& e, int tick_microseconds)
{
    return FitOf(e, tick_microseconds);
}

std::vector<LfoShape> PresetLfos(const PresetKey& key, int tick_microseconds)
{
    // A voice's LFOs (0x020752F8): the waveform's value over 256 times the LFO's level. The fade raises the level to
    // full for an LFO of type 1, and event 0xBE sets it for the others. The waveforms (0x020753AC to 0x020755B8) swing
    // over the LFO's amplitude times 1,024 in each phase of `phase_ms`. Waveform 3 rises to half of it in half a phase,
    // then swings between its two halves. Waveform 1 jumps between the full amplitude above and below 0. Waveform 6
    // holds random values from 0 up to half of it, and waveform 7 random values within half of it around 0. The others
    // swing between 0 and the full amplitude. Waveforms 4 to 7 take a phase for a cycle, the others two. A phase lasts
    // phase_ms * 1000 / tick whole ticks, at least one (0x020750B4).
    std::vector<LfoShape> shapes;
    for (const ntdlib::dse::LfoValues& lfo : key.lfos)
    {
        if (lfo.type == 0 || lfo.output < kPitchOutput || lfo.output > kPanOutput || lfo.phase_ms == 0 ||
            lfo.amplitude == 0 || lfo.waveform > 7)
        {
            continue;
        }

        const double level = lfo.type == 1 ? 1.0 : std::trunc(key.lfo_level * 256.0 / 127.0) / 256.0;
        // The oldest build's waveform 3 swings between 0 and twice the amplitude, in four phases after its first
        // cycle (0x020C572C in Luminous Arc's ARM9 binary). SoundFont's LFO keeps the swing around 0, and `offset`
        // keeps the rest.
        const bool oldest_triangle =
            ntdlib::dse::RulesOf(key.build) == ntdlib::dse::Build::kOldest && lfo.waveform == 3;
        const double swing = lfo.waveform == 1 || oldest_triangle ? 4.0 : lfo.waveform == 6 ? 1.0 : 2.0;
        double depth = swing * lfo.amplitude * level;
        switch (lfo.output)
        {
        case kPitchOutput:
            depth *= 100.0 / 256.0; // cents
            break;
        default:
            depth /= 64.0; // steps of the level or the pan
            break;
        }
        if (depth == 0.0)
        {
            continue;
        }

        LfoShape shape;
        shape.output = lfo.output;
        shape.waveform = lfo.waveform;
        const int phase_ticks = std::max(lfo.phase_ms * 1000 / std::max(tick_microseconds, 1), 1);
        const double phase_ms = phase_ticks * tick_microseconds / 1000.0;
        shape.hz = 1000.0 / (lfo.waveform >= 4 ? phase_ms : (oldest_triangle ? 4.0 : 2.0) * phase_ms);
        shape.delay = lfo.type == 1 ? lfo.delay_ms / 1000.0 : 0.0;
        shape.fade = lfo.type == 1 ? lfo.envelope_ms / 1000.0 : 0.0;
        shape.depth = depth;
        // Waveforms 1, 3 and 7 swing around 0. In the oldest build, waveform 3 swings from 0 to twice the amplitude,
        // and waveform 7 takes its values from the whole amplitude below 0 (0x020C5808). The others swing from 0 to
        // the side of the amplitude.
        const bool oldest = ntdlib::dse::RulesOf(key.build) == ntdlib::dse::Build::kOldest;
        if (lfo.waveform == 7)
        {
            shape.offset = oldest ? -depth : 0.0;
        }
        else if (lfo.waveform != 1 && (lfo.waveform != 3 || oldest_triangle))
        {
            shape.offset = depth;
        }
        shape.triangle = lfo.waveform == 3;
        shapes.push_back(shape);
    }

    return shapes;
}

double LfoCentre(const std::vector<LfoShape>& shapes, uint8_t output, bool from_start)
{
    double centre = 0.0;
    for (const LfoShape& shape : shapes)
    {
        if (shape.output == output && (!from_start || (shape.delay == 0.0 && shape.fade == 0.0)))
        {
            centre += shape.offset;
        }
    }

    return centre;
}

PresetZone CentredZone(const PresetZone& zone, const std::vector<LfoShape>& shapes, bool from_start)
{
    PresetZone centred = zone;
    const double cents = LfoCentre(shapes, kPitchOutput, from_start);
    centred.tuning =
        static_cast<int16_t>(std::clamp<long>(zone.tuning + std::lround(cents * 256.0 / 100.0), INT16_MIN, INT16_MAX));
    centred.pan = static_cast<uint8_t>(
        std::clamp<long>(zone.pan + std::lround(LfoCentre(shapes, kPanOutput, from_start)), 0, 127));

    return centred;
}

VolumeSwing VolumeSwingAt(const LfoShape& lfo, double level)
{
    // The driver's level over the swing is v + offset + depth * w for w from -1 to 1, held from 0 to 127 and squared.
    // A held level stays at 127 or 0 for part of each cycle. The shift and the swing are the straight line in dB over w
    // that fits the driver's level best, by least squares, with each value of w weighted by the driver's power there.
    // A listener and the windows of a measure follow the power. A line fitted in mean dB follows the quiet part of a
    // wide swing, and its peak and its mean power come out louder than the driver's. The waveforms other than the
    // squares take every w from -1 to 1. A level of 0 is silent and weighs nothing. The fit counts a level more than 40
    // dB below the zone's at 40 dB below. The mean power takes the same values of w as the fit.
    //
    // Waveforms 0 and 1 are squares (0x020753AC). The level sits at w = -1 and at w = 1 for half a cycle each, and the
    // line runs through both levels whatever their power. A silent half then plays 40 dB below the zone's level, and
    // the swing keeps the square's gate. The driver holds both levels at 127 at most, and the cap below never applies.
    constexpr int kPoints = 256;
    constexpr double kLowestDb = -40.0;
    const bool square = lfo.waveform == 0 || lfo.waveform == 1;
    const int points = square ? 2 : kPoints;
    level = std::clamp(level, 1.0, 127.0);

    std::vector<double> ws;
    std::vector<double> dbs;
    std::vector<double> powers;
    for (int i = 0; i < points; i++)
    {
        const double w = square ? (i == 0 ? -1.0 : 1.0) : (2.0 * i + 1.0) / points - 1.0;
        const double held = std::clamp(level + lfo.offset + lfo.depth * w, 0.0, 127.0);
        ws.push_back(w);
        dbs.push_back(held > 0.0 ? std::max(40.0 * std::log10(held / level), kLowestDb) : kLowestDb);
        powers.push_back(std::pow(held / level, 4.0));
    }

    double sum_p = 0.0;
    double sum_pw = 0.0;
    double sum_pww = 0.0;
    double sum_pd = 0.0;
    double sum_pdw = 0.0;
    for (std::size_t i = 0; i < ws.size(); i++)
    {
        sum_p += powers[i];
        sum_pw += powers[i] * ws[i];
        sum_pww += powers[i] * ws[i] * ws[i];
        sum_pd += powers[i] * dbs[i];
        sum_pdw += powers[i] * dbs[i] * ws[i];
    }

    VolumeSwing out;
    out.power_mean = sum_p > 0.0 ? 10.0 * std::log10(sum_p / points) : kLowestDb;
    if (square)
    {
        out.shift = (dbs[0] + dbs[1]) / 2.0;
        out.swing = (dbs[1] - dbs[0]) / 2.0;
        return out;
    }

    const double determinant = sum_p * sum_pww - sum_pw * sum_pw;
    if (sum_p <= 0.0)
    {
        out.shift = kLowestDb;
    }
    else if (determinant <= 0.0)
    {
        out.shift = sum_pd / sum_p;
    }
    else
    {
        out.shift = (sum_pd * sum_pww - sum_pdw * sum_pw) / determinant;
        out.swing = (sum_p * sum_pdw - sum_pw * sum_pd) / determinant;
    }

    // The line's peak can pass the level of 127 that holds the driver's. The line then runs through the held level at
    // the peak's end of the swing (w = peak), and its slope fits the rest by least squares, weighted by the power.
    const double cap = 40.0 * std::log10(127.0 / level);
    if (out.shift + std::abs(out.swing) > cap)
    {
        const double peak = out.swing > 0.0 ? 1.0 : -1.0;
        double sum_dw = 0.0;
        double sum_ww_peak = 0.0;
        for (std::size_t i = 0; i < ws.size(); i++)
        {
            sum_dw += powers[i] * (dbs[i] - cap) * (ws[i] - peak);
            sum_ww_peak += powers[i] * (ws[i] - peak) * (ws[i] - peak);
        }
        const double swing = sum_ww_peak > 0.0 ? sum_dw / sum_ww_peak : 0.0;
        out.swing = swing * peak > 0.0 ? swing : 0.0;
        out.shift = cap - peak * out.swing;
    }

    return out;
}

VolumeSwing VolumeSwingOf(const LfoShape& lfo, const PresetZone& zone)
{
    return VolumeSwingAt(lfo, zone.volume);
}

double VolumeLfoDb(double depth, const PresetZone& zone)
{
    const double level = std::max<double>(zone.volume, 1.0);
    const double high = std::min(level + std::abs(depth), 127.0);
    const double low = std::max(level - std::abs(depth), 1.0);
    const double db = 20.0 * std::log10(high / low);
    return depth < 0.0 ? -db : db;
}

double VolumeShiftDb(const std::vector<LfoShape>& shapes, const PresetZone& zone)
{
    return VolumeLfosAtLevel(shapes, zone.volume).shift;
}

double VolumeMeanDb(const std::vector<LfoShape>& shapes, const PresetZone& zone)
{
    return VolumeLfosAtLevel(shapes, zone.volume).power_mean;
}

VolumeSwing VolumeLfosAt(const std::vector<LfoShape>& shapes, const PresetZone& zone, int velocity)
{
    return VolumeLfosAtLevel(shapes, velocity * zone.volume / 127.0);
}

VolumeLfoVelocity VolumeLfoVelocityOf(const std::vector<LfoShape>& shapes, const PresetZone& zone)
{
    static Cache<VolumeLfoKey, VolumeLfoVelocity> fits;
    return fits.Get(VolumeKeyOf(shapes, zone), [&] { return FitVolumeLfoVelocity(shapes, zone); });
}

double VolumeLfoDepartureDb(const std::vector<LfoShape>& shapes, const PresetZone& zone, int velocity)
{
    // The zone's modLfoToVolume is at most 960 cB, and the modulators add to it.
    const VolumeLfoVelocity fit = VolumeLfoVelocityOf(shapes, zone);
    const VolumeSwing full = VolumeLfosAt(shapes, zone, 127);
    const VolumeSwing driver = VolumeLfosAt(shapes, zone, velocity);
    const double shift = full.shift - AmountAt(fit.attenuation, velocity) / 10.0;
    const double swing = (std::clamp(10.0 * full.swing, -960.0, 960.0) + AmountAt(fit.swing, velocity)) / 10.0;
    const double shift_off = shift - driver.shift;
    const double swing_off = swing - driver.swing;

    return std::max(std::abs(shift_off + swing_off), std::abs(shift_off - swing_off));
}

std::vector<MeanPowerRange> MeanPowerRanges(const std::vector<LfoShape>& shapes, const PresetZone& zone, double most_db,
                                            std::size_t most_ranges)
{
    static Cache<VolumeLfoKey, std::vector<MeanPowerRange>> ranges;
    return ranges.Get(VolumeKeyOf(shapes, zone, most_db, most_ranges),
                      [&] { return MakeMeanPowerRanges(shapes, zone, most_db, most_ranges); });
}

double MeanPowerDepartureDb(const std::vector<LfoShape>& shapes, const PresetZone& zone, double most_db, int velocity,
                            std::size_t most_ranges)
{
    for (const MeanPowerRange& range : MeanPowerRanges(shapes, zone, most_db, most_ranges))
    {
        if (velocity >= range.low_velocity && velocity <= range.high_velocity)
        {
            return std::abs(range.power_mean - VolumeLfosAt(shapes, zone, velocity).power_mean);
        }
    }

    return 0.0;
}

ZoneTuning TuningOf(const PresetZone& zone, uint32_t sample_rate)
{
    return TuningOf(zone, sample_rate, std::clamp(60, static_cast<int>(zone.low_key), static_cast<int>(zone.high_key)));
}

ZoneTuning TuningOf(const PresetZone& zone, uint32_t sample_rate, int key)
{
    ZoneTuning tuning;
    tuning.root_key = std::clamp(60, static_cast<int>(zone.low_key), static_cast<int>(zone.high_key));
    const std::optional<double> at_key = KeyCents(zone, sample_rate, key);
    if (!at_key)
    {
        return tuning;
    }

    // A SoundFont or SFZ player plays `key` 100 cents a key from the root key.
    const double cents = *at_key - 100.0 * (key - tuning.root_key);
    tuning.coarse = static_cast<int>(std::lround(cents / 100.0));
    tuning.fine = static_cast<int>(std::lround(cents - 100.0 * tuning.coarse));
    return tuning;
}

std::vector<TunedZone> TunedZones(const PresetZone& zone, uint32_t sample_rate, const std::set<uint8_t>* keys)
{
    // A run contains the keys whose tuning in whole cents above the key's nominal pitch is the same. A zone without a
    // played key takes the tuning at its root key.
    const auto offset = [&](int key)
    {
        const std::optional<double> cents = KeyCents(zone, sample_rate, key);
        return cents ? static_cast<int>(std::lround(*cents - 100.0 * key)) : 0;
    };

    std::vector<TunedZone> tuned_zones;
    for (const KeyRun& r : TuningRuns(zone.low_key, zone.high_key, keys, offset))
    {
        PresetZone run = zone;
        run.low_key = static_cast<uint8_t>(r.low_key);
        run.high_key = static_cast<uint8_t>(r.high_key);
        const ZoneTuning tuning =
            r.tuned_key >= 0 ? TuningOf(run, sample_rate, r.tuned_key) : TuningOf(run, sample_rate);
        tuned_zones.push_back({run, tuning});
    }

    return tuned_zones;
}

std::optional<double> TimerBend(const PresetZone& zone, uint32_t sample_rate, int key, uint16_t pitch)
{
    const std::optional<double> timer = PitchCents(zone.build, zone.format, sample_rate, pitch);
    if (!timer || !KeyCents(zone, sample_rate, key))
    {
        return std::nullopt;
    }

    // The zone plays the key at its root key's pitch, its tuning and a semitone a key.
    const ZoneTuning tuning = TuningOf(zone, sample_rate, key);
    const double zone_cents = 100.0 * (key - tuning.root_key) + 100.0 * tuning.coarse + tuning.fine;

    return (*timer - zone_cents) / 100.0;
}

uint32_t SampleRateOf(uint8_t format, uint32_t rate)
{
    if (format == kPsgFormat || format == kNoiseFormat)
    {
        return ntdlib::sequence_export::kPsgSampleRate;
    }

    return rate != 0 ? rate : kDefaultSampleRate;
}

BankSet::BankSet(const SequenceFiles& files) : main_bank_(files.main_bank)
{
    for (const ntdlib::dse::WaveBank* bank : files.banks)
    {
        banks_.try_emplace(bank->Id(), bank);
    }
}

const ntdlib::dse::WaveBank* BankSet::Bank(uint16_t id) const
{
    const auto found = banks_.find(id);
    return found != banks_.end() ? found->second : nullptr;
}

std::string BankSet::WaveName(uint16_t bank, uint16_t wave)
{
    return "w" + std::to_string(bank) + "_" + std::to_string(wave);
}

void BankSet::SetSfzNames(std::map<uint16_t, std::string> names)
{
    sfz_names_ = std::move(names);
}

std::string BankSet::SfzWaveName(uint16_t bank, uint16_t wave) const
{
    const auto found = sfz_names_.find(bank);
    return found != sfz_names_.end() ? found->second + "_" + std::to_string(wave) : WaveName(bank, wave);
}

const Pcm* BankSet::Wave(uint16_t bank_id, uint16_t wave)
{
    const auto key = std::pair{bank_id, wave};
    if (const auto found = waves_.find(key); found != waves_.end())
    {
        return found->second ? &*found->second : nullptr;
    }

    // A bank without samples plays its waves from the main bank's, at each wave's place there. The bank's entry gives
    // the wave's format, loop and size (Player::PlaceWaves).
    std::optional<Pcm> pcm;
    const std::string name = WaveName(bank_id, wave);
    const ntdlib::dse::WaveBank* bank = Bank(bank_id);
    const ntdlib::dse::WaveInfo* info =
        bank != nullptr && wave < bank->waves.size() && bank->waves[wave] ? &*bank->waves[wave] : nullptr;
    std::span<const uint8_t> samples;
    uint32_t position = 0;
    bool dsp_adpcm = false;
    if (info != nullptr && bank->samples)
    {
        samples = *bank->samples;
        position = info->SamplePosition();
        dsp_adpcm = bank->wave_coding == ntdlib::dse::WaveCoding::kDspAdpcm;
    }
    else if (info != nullptr && main_bank_ != nullptr && main_bank_->samples && wave < main_bank_->waves.size() &&
             main_bank_->waves[wave])
    {
        samples = *main_bank_->samples;
        position = main_bank_->waves[wave]->SamplePosition();
    }

    const uint8_t format = info != nullptr ? info->bytes[0x13] : 0;
    if (info == nullptr)
    {
        warnings_.push_back(name + ": the bank has no such wave");
    }
    else if (dsp_adpcm)
    {
        pcm = DecodeDspWave(samples, position, SampleRateOf(format, info->SampleRate()), name, warnings_);
    }
    else if (format == kPsgFormat || format == kNoiseFormat)
    {
        // The PSG takes its duty from the wave's byte 0x19. Both loop for as long as they play.
        Pcm& decoded = pcm.emplace();
        decoded.channels.push_back(format == kPsgFormat ? ntdlib::sequence_export::PsgSamples(info->bytes[0x19] & 7)
                                                        : ntdlib::sequence_export::NoiseSamples());
        decoded.sample_rate = SampleRateOf(format, info->SampleRate());
        decoded.loop = true;
        decoded.loop_end = static_cast<uint32_t>(decoded.channels[0].size());
    }
    else if (samples.empty())
    {
        warnings_.push_back(name + ": no bank holds the wave's samples");
    }
    else if (format > 2)
    {
        warnings_.push_back(name + ": the wave's format " + std::to_string(format) + " is unknown");
    }
    else
    {
        // Past the samples' end, the sound unit reads whatever memory contains. The player places zeros there.
        const uint32_t words = info->LoopStart() + info->LoopLength();
        std::vector<uint8_t> data(std::size_t{words} * 4, 0);
        if (position < samples.size())
        {
            const std::size_t copied = std::min<std::size_t>(data.size(), samples.size() - position);
            std::copy_n(samples.begin() + position, copied, data.begin());
            if (copied < data.size())
            {
                warnings_.push_back(name + ": the wave runs past its samples' end (played with zeros)");
            }
        }

        Pcm& decoded = pcm.emplace();
        // A format past 2 decodes as IMA-ADPCM.
        const auto encoding = static_cast<ntdlib::sdat::WaveEncoding>(std::min<uint8_t>(format, 2));
        decoded.channels.push_back(ntdlib::sdat::DecodeWords(data, words, encoding));
        decoded.sample_rate = SampleRateOf(format, info->SampleRate());

        const auto length = static_cast<uint32_t>(decoded.channels[0].size());
        const uint32_t loop_start =
            format == 2 ? (info->LoopStart() > 0 ? (info->LoopStart() - 1) * 8 : 0) : info->LoopStart() * (4 >> format);
        if (info->Loops() && loop_start < length)
        {
            decoded.loop = true;
            decoded.loop_start = loop_start;
            decoded.loop_end = length;
        }
    }

    const std::optional<Pcm>& added = waves_.emplace(key, std::move(pcm)).first->second;
    return added ? &*added : nullptr;
}

} // namespace ntdlib::sequence_export::dse
