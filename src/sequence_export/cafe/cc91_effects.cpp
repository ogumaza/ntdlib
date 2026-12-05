// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/cafe/cc91_effects.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ntdlib/cafe/ax/pb.h"
#include "ntdlib/cafe/axfx/axfx.h"
#include "ntdlib/cafe/snd/effects.h"
#include "ntdlib/sequence_export/steps/bus_a_effects.h"
#include "ntdlib/sequence_export/steps/reverb_times.h"

namespace ntdlib::sequence_export::cafe
{

namespace
{

namespace ax = ntdlib::cafe::ax;
namespace axfx = ntdlib::cafe::axfx;
namespace snd = ntdlib::cafe::snd;

// The impulse of the runs of the system library's effects in Cemu. With a smaller one, the models' integer
// stages lose the tail before it is 60 dB down.
constexpr int32_t kImpulse = 1 << 23;

// The chains measured so far, by the renderer's rate and each effect's type and parameters.
using ChainKey = std::pair<uint32_t, std::vector<std::pair<snd::EffectType, std::vector<uint32_t>>>>;
steps::EffectTimes<ChainKey> times;

// A frame of an aux bus, 3 ms of `kSamples` samples: its three channels.
template <int kSamples>
struct BusFrame
{
    std::array<std::array<int32_t, kSamples>, axfx::kChannelCount> channels{};
};

// Runs the models of `chain` for `seconds` from an impulse at the renderer's rate `rate`, with `kSamples` samples in a
// frame, and returns their left and right output (steps::ImpulseResponse). No output where an effect doesn't start.
template <int kSamples>
std::vector<std::vector<double>> RespondAt(const std::vector<snd::EffectSetup>& chain, uint32_t rate, double seconds)
{
    snd::BusEffects effects;
    for (const snd::EffectSetup& setup : chain)
    {
        if (!effects.Append(setup, rate))
        {
            return {};
        }
    }

    const auto process = [&effects](BusFrame<kSamples>& frame)
    {
        effects.Process({frame.channels[0].data(), frame.channels[1].data(), frame.channels[2].data()}, kSamples,
                        false);
    };

    return steps::ImpulseResponse<BusFrame<kSamples>>(seconds, rate, kImpulse, process);
}

// RespondAt with the frame of the renderer at `rate`. No output for a rate that AX's renderers don't have.
std::vector<std::vector<double>> Respond(const std::vector<snd::EffectSetup>& chain, uint32_t rate, double seconds)
{
    switch (rate)
    {
    case 32000:
        return RespondAt<ax::kSamplesPerFrame32k>(chain, rate, seconds);

    case 48000:
        return RespondAt<ax::kSamplesPerFrame48k>(chain, rate, seconds);

    default:
        return {};
    }
}

// The kind of an effect, for the approximations.
steps::ReverbKind KindOf(snd::EffectType type)
{
    switch (type)
    {
    case snd::EffectType::kChorus:
        return steps::ReverbKind::kChorus;

    case snd::EffectType::kDelay:
    case snd::EffectType::kNintendoLandDelay:
        return steps::ReverbKind::kEcho;

    default:
        return steps::ReverbKind::kReverb;
    }
}

// The kind of a chain: a reverb where it has one, else a delay where it has one, else a chorus.
steps::ReverbKind KindOf(const std::vector<snd::EffectSetup>& chain)
{
    const auto has = [&chain](steps::ReverbKind kind)
    {
        return std::ranges::any_of(chain, [kind](const snd::EffectSetup& setup) { return KindOf(setup.type) == kind; });
    };
    if (has(steps::ReverbKind::kReverb))
    {
        return steps::ReverbKind::kReverb;
    }

    return has(steps::ReverbKind::kEcho) ? steps::ReverbKind::kEcho : steps::ReverbKind::kChorus;
}

// Whether a model follows `type` in a game whose nw::snd calls `library`.
bool Modelled(snd::EffectType type, snd::EffectLibrary library)
{
    const bool game_class = type == snd::EffectType::kNintendoLandReverb || type == snd::EffectType::kNintendoLandDelay;
    return game_class || library == snd::EffectLibrary::kSndUser2;
}

} // namespace

std::optional<double> EffectTime(const std::vector<snd::EffectSetup>& chain, uint32_t rate)
{
    if (chain.empty())
    {
        return std::nullopt;
    }

    ChainKey key{rate, {}};
    for (const snd::EffectSetup& setup : chain)
    {
        key.second.emplace_back(setup.type, setup.params);
    }

    const auto respond = [&chain, rate](double seconds)
    {
        return Respond(chain, rate, seconds);
    };

    return times.Time(key, respond, rate);
}

Cc91Effect Cc91EffectOf(const snd::GameEffects* effects, uint32_t sound)
{
    static const std::vector<snd::EffectSetup> kNoEffects;
    const auto on_tv_a = [](const snd::EffectSetup& setup)
    {
        return setup.device == snd::kEffectDeviceTv && setup.bus == 0;
    };
    steps::BusAEffects<snd::EffectSetup> on_a =
        steps::EffectsOnBusA(effects != nullptr ? effects->setups : kNoEffects, sound, on_tv_a);
    Cc91Effect found = std::move(on_a.effect);
    if (on_a.chain.empty())
    {
        return found;
    }

    found.kind = KindOf(on_a.chain);
    found.name = steps::NameOnBusA(found.kind);
    const auto modelled = [library = effects->library](const snd::EffectSetup& setup)
    {
        return Modelled(setup.type, library);
    };
    if (!std::ranges::all_of(on_a.chain, modelled))
    {
        return found;
    }

    if (const std::optional<double> seconds = EffectTime(on_a.chain, effects->renderer_rate))
    {
        found.times = {{.tick = 0, .seconds = *seconds}};
    }

    return found;
}

} // namespace ntdlib::sequence_export::cafe
