// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/jaudio/echo.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

#include "ntdlib/jaudio/mixer_steps.h"
#include "ntdlib/jaudio2/dsp.h"
#include "ntdlib/sequence_export/steps/reverb_times.h"

namespace ntdlib::sequence_export::jaudio
{

namespace
{

using ntdlib::jaudio2::Dsp;
using ntdlib::jaudio2::DspFxLine;
using ntdlib::jaudio2::DspMemory;

// The gain of the surround matrix, as a share of 0x8000.
constexpr int32_t kMatrix = 0x6784;

// The steps from 0 Hz to half the rate in which LargestGain looks at a filter.
constexpr int kGainSteps = 4096;

// Where a run keeps the FX lines' settings, their buffers and the outputs in the DSP's memory.
constexpr uint32_t kSettings = 0;
constexpr uint32_t kLeft = 0x100;
constexpr uint32_t kRight = 0x200;
constexpr uint32_t kBuffers = 0x300;
constexpr uint32_t kBufferBytes = ntdlib::jaudio::FxLine::kMaxSubframes * Dsp::kSubframeSamples * 2;

// The largest sample of a 16-bit impulse.
constexpr float kImpulse = 32767.0f;

// The DSP program's buses that feed the FX lines come from this one on.
constexpr std::size_t kFirstLineBus = 7;

// Returns the filter's largest gain over the frequencies.
double LargestGain(const std::array<int16_t, 8>& filter)
{
    double largest = 0;
    for (int step = 0; step <= kGainSteps; step++)
    {
        const double angle = std::numbers::pi * step / kGainSteps;
        std::complex<double> sum;
        for (std::size_t tap = 0; tap < filter.size(); tap++)
        {
            sum += static_cast<double>(filter[tap]) * std::polar(1.0, -angle * static_cast<double>(tap));
        }
        largest = std::max(largest, std::abs(sum));
    }

    return largest / 32768.0;
}

// Returns the sum of the levels at which lines 0 and 1 go to `bus`, as a share of 0x8000.
int32_t LevelInto(const GameFxLines& fx, uint16_t bus)
{
    int32_t sum = 0;
    for (std::size_t line = 0; line < 2; line++)
    {
        for (std::size_t send = 0; send < 2; send++)
        {
            sum += fx.lines[line].buses[send] == bus ? fx.lines[line].levels[send] : 0;
        }
    }

    return sum;
}

// Returns the level that a step of a mixer gives a voice at the centre, with a full effect send and no surround. A pan
// of a half follows the quarter sine to the square root of a half. A step that takes no level gives 1.
float StepLevel(uint32_t step)
{
    constexpr ntdlib::jaudio::StepLevels kCentre{0.5f, 1.0f, 0.0f};
    if (ntdlib::jaudio::SourceOf(step) == ntdlib::jaudio::StepSource::kPan)
    {
        return std::numbers::sqrt2_v<float> / 2.0f;
    }

    return ntdlib::jaudio::StepValue(step, kCentre, 1.0f);
}

// The output of the FX lines of `fx`, the left and the right side, for `seconds`, with an impulse at `sends`.
std::vector<std::vector<double>> RunFxLines(const GameFxLines& fx, const FxSends& sends, double seconds)
{
    DspMemory memory(kBuffers + static_cast<uint32_t>(fx.lines.size()) * kBufferBytes);
    Dsp dsp(memory, Dsp::Tables{});
    dsp.Setup(0, 0, kSettings);
    for (std::size_t line = 0; line < fx.lines.size(); line++)
    {
        const ntdlib::jaudio::FxLine& settings = fx.lines[line];
        ntdlib::jaudio2::WriteFxLine<Dsp::FxLayout::kJaudio2>(
            memory, kSettings + static_cast<uint32_t>(line * DspFxLine::kBytes),
            kBuffers + static_cast<uint32_t>(line) * kBufferBytes,
            std::min(settings.subframes, ntdlib::jaudio::FxLine::kMaxSubframes), settings);
    }

    std::vector<std::vector<double>> out(2);
    const auto subframes = static_cast<std::size_t>(std::ceil(seconds * fx.rate / Dsp::kSubframeSamples));
    std::array<int16_t, std::size_t{2} * Dsp::kSubframeSamples> samples{};
    for (std::size_t subframe = 0; subframe < subframes; subframe++)
    {
        dsp.StartFrame(1, 4096, kLeft, kRight);
        dsp.StartSubframe();
        if (subframe == 0)
        {
            for (std::size_t line = 0; line < sends.size(); line++)
            {
                dsp.BusSamples(kFirstLineBus + line)[0] = static_cast<int16_t>(kImpulse * sends[line]);
            }
        }
        dsp.EndSubframe();
        ntdlib::jaudio2::CopyOutput(memory, kLeft, kRight, 0, samples);
        for (std::size_t i = 0; i < samples.size(); i++)
        {
            out[i % 2].push_back(samples[i]);
        }
    }

    return out;
}

} // namespace

EchoLine EchoLineOf(const GameFxLines& fx, float voice_level)
{
    const int32_t side = std::max(LevelInto(fx, ntdlib::jaudio::kLeftBus), LevelInto(fx, ntdlib::jaudio::kRightBus));
    const int32_t surround = LevelInto(fx, ntdlib::jaudio::kSurroundBus);

    EchoLine echo;
    echo.delay = static_cast<uint32_t>(std::lround(fx.lines[0].subframes * kGameDspRate / fx.rate));
    echo.feedback = static_cast<float>(LargestGain(fx.lines[0].filter));
    echo.volume = static_cast<float>((side + surround * (kMatrix / 32768.0)) / 32768.0);
    echo.voice_level = voice_level;

    return echo;
}

FxSends FxSendsOf(const ntdlib::jaudio::MixConfigs& configs)
{
    FxSends sends{};
    if (configs[0] == ntdlib::jaudio::kAutoMixConfig)
    {
        sends[2] = StepLevel(1);
        sends[3] = StepLevel(1);

        return sends;
    }

    for (const uint16_t config : configs)
    {
        const uint32_t line = (config >> 8) - ntdlib::jaudio::kFirstFxBus;
        const uint32_t first = config >> 4 & 0xf;
        const uint32_t second = config & 0xf;
        if (line < sends.size() && (first == 2 || second == 2))
        {
            sends[line] = std::min(sends[line] + StepLevel(first) * StepLevel(second), 1.0f);
        }
    }

    return sends;
}

std::string FxSendsName(const FxSends& sends)
{
    std::vector<std::string> lines;
    for (std::size_t line = 0; line < sends.size(); line++)
    {
        if (sends[line] > 0.0f)
        {
            lines.push_back(std::to_string(line));
        }
    }

    std::string name = lines.size() == 1 ? "FX line " : "FX lines ";
    for (std::size_t i = 0; i < lines.size(); i++)
    {
        name += (i == 0 ? "" : i + 1 == lines.size() ? " and " : ", ") + lines[i];
    }

    return name;
}

FxResponse FxResponses::Of(const FxSends& sends)
{
    const std::scoped_lock lock(mutex_);
    const auto known = responses_.find(sends);
    if (known != responses_.end())
    {
        return known->second;
    }

    FxResponse response{.silent = true};
    const auto respond = [&](double seconds)
    {
        std::vector<std::vector<double>> channels = RunFxLines(fx_, sends, seconds);
        for (const std::vector<double>& channel : channels)
        {
            if (std::ranges::any_of(channel, [](double sample) { return sample != 0.0; }))
            {
                response.silent = false;
            }
        }

        return channels;
    };
    const std::optional<double> time = steps::MeasureEffect(respond, fx_.rate);
    if (!response.silent)
    {
        response.time = time;
    }

    return responses_.emplace(sends, response).first->second;
}

} // namespace ntdlib::sequence_export::jaudio
