// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/nx/cc91_effects.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ntdlib/bezel/startup_effects.h"
#include "ntdlib/nx/atk/effect.h"
#include "ntdlib/nx/audio/delay.h"
#include "ntdlib/nx/audio/i3dl2.h"
#include "ntdlib/nx/audio/renderer.h"
#include "ntdlib/nx/audio/reverb.h"
#include "ntdlib/sequence_export/steps/reverb_times.h"

namespace ntdlib::sequence_export::nx
{

namespace
{

namespace atk = ntdlib::nx::atk;
namespace audio = ntdlib::nx::audio;
namespace sar = ntdlib::sar;

// The renderer's rate and frame, and the channels of an aux effect's frame (atk::EffectAux).
constexpr int32_t kRate = 48000;
constexpr int kFrameSamples = 240;

// The impulses. The I3DL2 reverb holds its output to 24 bits. The renderer's effects work on samples times 64, in 32
// bits.
constexpr int32_t kI3dl2Impulse = 1 << 22;
constexpr int32_t kRendererImpulse = 1 << 20;

// A frame of `kChannels` channels of the bus.
template <std::size_t kChannels>
struct BusFrame
{
    std::array<std::array<int32_t, kFrameSamples>, kChannels> channels{};
};

using AuxFrame = BusFrame<atk::EffectAux::kChannelCount>;
using RendererFrame = BusFrame<audio::kReverbChannels>;

// The models of the effects.
enum class Model : uint8_t
{
    kI3dl2,
    kReverb,
    kDelay,
};
using EffectKey = std::pair<Model, std::vector<float>>;

// The effects measured so far, by their kind and their parameters.
steps::EffectTimes<EffectKey> times;

// The response of nn::atk's I3DL2 aux effect to the impulse.
std::vector<std::vector<double>> I3dl2Response(std::span<const float, 12> parameters, double seconds)
{
    audio::I3dl2ReverbParameterSet set = audio::I3dl2ParametersOf(parameters);
    set.dry_gain = 0.0f;
    atk::I3dl2AuxEffect effect(set);
    const atk::EffectAux::BufferInfo info{.sample_count_per_frame = kFrameSamples,
                                          .sample_rate = kRate,
                                          .frame_count = 1,
                                          .channel_count = atk::EffectAux::kChannelCount,
                                          .read_sample_count = kFrameSamples * atk::EffectAux::kChannelCount};
    std::vector<int32_t> samples(static_cast<std::size_t>(info.read_sample_count));
    const auto process = [&](AuxFrame& frame)
    {
        // The ring gives the frame's channels one after another.
        auto at = samples.begin();
        for (const auto& channel : frame.channels)
        {
            at = std::copy(channel.begin(), channel.end(), at);
        }
        effect.UpdateBuffer(samples, info);
        auto from = samples.begin();
        for (auto& channel : frame.channels)
        {
            std::copy_n(from, channel.size(), channel.begin());
            from += static_cast<std::ptrdiff_t>(channel.size());
        }
    };

    return steps::ImpulseResponse<AuxFrame>(seconds, kRate, kI3dl2Impulse, process);
}

// The response of nn::atk's effect `type` with `parameters` on the renderer to the impulse: the effect as nn::atk adds
// it to the final mix, with the parameters that the renderer takes from the client's settings, run as the renderer's
// command runs it when the effect starts. `parameters_of(renderer)` gives those parameters, `initialize(parameter,
// state)` starts the effect, and `apply` runs a frame.
template <typename Parameter, typename State, typename ParametersOf, typename Initialize, typename Apply>
std::vector<std::vector<double>> RendererResponse(atk::EffectType type, std::vector<float> parameters,
                                                  std::size_t dry_gain, double seconds,
                                                  const ParametersOf& parameters_of, const Initialize& initialize,
                                                  const Apply& apply)
{
    parameters[dry_gain] = 0.0f;
    audio::RendererParameter renderer_parameter;
    renderer_parameter.mix_buffer_count = audio::kReverbChannels;
    audio::Renderer renderer(renderer_parameter);
    renderer.AcquireFinalMix(audio::kReverbChannels);
    const std::unique_ptr<atk::EffectBase> effect = atk::MakeEffect(type, parameters);
    effect->AddEffect(renderer, audio::Renderer::kFinalMix);
    const Parameter parameter = parameters_of(renderer);
    State state;
    initialize(parameter, state);
    const auto channels = static_cast<std::size_t>(effect->ChannelCount());
    const auto process = [&](RendererFrame& frame)
    {
        std::array<int32_t*, audio::kReverbChannels> buffers{};
        std::array<const int32_t*, audio::kReverbChannels> inputs{};
        for (std::size_t c = 0; c < channels; ++c)
        {
            buffers[c] = frame.channels[c].data();
            inputs[c] = buffers[c];
        }

        apply(parameter, state, std::span<const int32_t* const>(inputs.data(), channels),
              std::span<int32_t* const>(buffers.data(), channels), kFrameSamples);
    };

    return steps::ImpulseResponse<RendererFrame>(seconds, kRate, kRendererImpulse, process);
}

// The response of the renderer's reverb with nn::atk's parameters to the impulse.
std::vector<std::vector<double>> ReverbResponse(const std::vector<float>& parameters, double seconds)
{
    const auto parameters_of = [](const audio::Renderer& renderer)
    {
        return renderer.ReverbParameters(0);
    };
    const auto initialize = [](const audio::ReverbParameter& parameter, audio::ReverbState& state)
    {
        audio::InitializeReverb(parameter, state, true);
    };

    return RendererResponse<audio::ReverbParameter, audio::ReverbState>(atk::EffectType::kReverb, parameters,
                                                                        atk::kReverbDryGain, seconds, parameters_of,
                                                                        initialize, audio::ApplyReverb);
}

// The response of the renderer's delay with nn::atk's parameters to the impulse.
std::vector<std::vector<double>> DelayResponse(const std::vector<float>& parameters, double seconds)
{
    const auto parameters_of = [](const audio::Renderer& renderer)
    {
        return renderer.DelayParameters(0);
    };

    return RendererResponse<audio::DelayParameter, audio::DelayState>(atk::EffectType::kDelay, parameters,
                                                                      atk::kDelayDryGain, seconds, parameters_of,
                                                                      audio::InitializeDelay, audio::ApplyDelay);
}

// The time of the effect `model` with `parameters`.
std::optional<double> TimeOf(Model model, std::vector<float> parameters)
{
    const auto respond = [model, &parameters](double seconds)
    {
        switch (model)
        {
        case Model::kI3dl2:
            return I3dl2Response(std::span<const float, 12>(parameters.data(), 12), seconds);

        case Model::kReverb:
            return ReverbResponse(parameters, seconds);

        case Model::kDelay:
            return DelayResponse(parameters, seconds);
        }
    };

    return times.Time(EffectKey{model, parameters}, respond, kRate);
}

// The effect of the kind `kind` named `name` on a bus, as CC91 takes it, with the time `seconds` from tick 0 where a
// model gives one.
Cc91Effect EffectOn(std::string name, steps::ReverbKind kind, std::optional<double> seconds)
{
    Cc91Effect effect{.name = std::move(name), .kind = kind};
    if (seconds)
    {
        effect.times = {{.tick = 0, .seconds = *seconds}};
    }

    return effect;
}

// The effect on bus A for the presets that `rules` name (bezel::StartupPresets). The rules name the reverbs, the delay
// on bus A and the limiter on bus C. A preset there that is neither a reverb nor the delay is a mistake in
// StartupPresets, and throws std::logic_error.
Cc91Effect EffectOnBusA(const sar::ArchiveRules& rules)
{
    const std::optional<sar::AuxEffectPreset>& delay = rules.bus_a_delay_preset;
    const std::optional<sar::AuxEffectPreset>& limiter = rules.bus_c_limiter;
    const auto named = [&](std::string_view name)
    {
        return rules.FindBusBPreset(name) != nullptr || (delay && delay->name == name) ||
               (limiter && limiter->name == name);
    };
    const std::string_view on_a = bezel::StartupPresets(named)[0];
    if (on_a.empty())
    {
        return {.name = steps::kEffectOnBusA};
    }

    if (const sar::ReverbPreset* reverb = rules.FindBusBPreset(on_a))
    {
        return EffectOn(steps::NameOnBusA(steps::ReverbKind::kReverb), steps::ReverbKind::kReverb, EffectTime(*reverb));
    }

    if (delay && delay->name == on_a)
    {
        return EffectOn(steps::NameOnBusA(steps::ReverbKind::kEcho), steps::ReverbKind::kEcho,
                        TimeOf(Model::kDelay, {delay->parameters.begin(), delay->parameters.end()}));
    }

    throw std::logic_error("the preset " + std::string(on_a) + " on aux bus A is neither a reverb nor a delay");
}

} // namespace

std::optional<double> EffectTime(const sar::ReverbPreset& preset)
{
    const Model model = preset.type == sar::ReverbType::kI3dl2 ? Model::kI3dl2 : Model::kReverb;

    return TimeOf(model, {preset.parameters.begin(), preset.parameters.end()});
}

std::array<std::optional<Cc91Effect>, 3> Cc91EffectsOf(const sar::ArchiveRules& rules, const sar::SoundState& state)
{
    std::array<std::optional<Cc91Effect>, 3> effects;
    effects[0] = EffectOnBusA(rules);
    if (const sar::ReverbPreset* reverb = rules.FindBusBPreset(state.bus_b))
    {
        effects[1] = EffectOn("the reverb on bus B", steps::ReverbKind::kReverb, EffectTime(*reverb));
    }

    return effects;
}

} // namespace ntdlib::sequence_export::nx
