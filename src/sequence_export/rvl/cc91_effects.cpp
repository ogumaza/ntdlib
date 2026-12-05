// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/rvl/cc91_effects.h"

#include <tuple>
#include <utility>
#include <vector>

#include "ntdlib/rvl/axfx/util.h"
#include "ntdlib/rvl/snd/effects.h"
#include "ntdlib/sequence_export/steps/bus_a_effects.h"
#include "ntdlib/sequence_export/steps/reverb_times.h"

namespace ntdlib::sequence_export::rvl
{

namespace
{

namespace snd = ntdlib::rvl::snd;
namespace axfx = ntdlib::rvl::axfx;

// AX's output rate, at which the models run.
constexpr double kAxRate = axfx::kSampleRate;

// The impulse: near the top of the 24 bits that AX's samples use on an aux bus. The models' integer stages then keep
// the tail 60 dB down.
constexpr int32_t kImpulse = 1 << 24;

// The effects measured so far.
using EffectKey = std::tuple<snd::EffectType, snd::EffectParams, axfx::Build>;
steps::EffectTimes<EffectKey> times;

// Runs the model of an effect for `seconds` from an impulse, and returns its left and right output
// (steps::ImpulseResponse). The empty frame before the impulse covers the models' kSkipFrame. No output where the
// effect doesn't start.
std::vector<std::vector<double>> Respond(snd::EffectType type, const snd::EffectParams& params, axfx::Build build,
                                         double seconds)
{
    snd::Effect effect(type, build);
    if (!effect.SetParam(params) || !effect.StartUp())
    {
        return {};
    }

    return steps::ImpulseResponse<axfx::AuxFrame>(seconds, kAxRate, kImpulse,
                                                  [&effect](axfx::AuxFrame& frame) { effect.UpdateBuffer(frame); });
}

// The kind of an effect, for the approximations.
steps::ReverbKind KindOf(snd::EffectType type)
{
    switch (type)
    {
    case snd::EffectType::kChorus:
    case snd::EffectType::kChorus2009:
        return steps::ReverbKind::kChorus;

    case snd::EffectType::kDelay:
    case snd::EffectType::kDelay2009:
        return steps::ReverbKind::kEcho;

    default:
        return steps::ReverbKind::kReverb;
    }
}

} // namespace

std::optional<double> EffectTime(snd::EffectType type, const snd::EffectParams& params, axfx::Build build)
{
    const auto respond = [&](double seconds)
    {
        return Respond(type, params, build, seconds);
    };

    return times.Time({type, params, build}, respond, kAxRate);
}

Cc91Effect Cc91EffectOf(const snd::ArchiveEffects& effects, uint32_t sound, axfx::Build build)
{
    steps::BusAEffects<snd::EffectSetup> on_a =
        steps::EffectsOnBusA(effects.setups, sound, [](const snd::EffectSetup& setup) { return setup.bus == 0; });
    Cc91Effect found = std::move(on_a.effect);
    if (on_a.chain.size() != 1)
    {
        return found;
    }

    const snd::EffectSetup& setup = on_a.chain.front();
    found.name = steps::NameOnBusA(KindOf(setup.type));
    found.kind = KindOf(setup.type);
    if (setup.presets.empty())
    {
        if (const std::optional<double> seconds = EffectTime(setup.type, setup.params, build))
        {
            found.times = {{.tick = 0, .seconds = *seconds}};
        }

        return found;
    }

    // An effect whose presets the variables of the music pick. A sound that doesn't pick them plays through the preset
    // that the music before picked. A caller with that preset sets Cc91Effect::start_preset.
    for (const snd::EffectParams& preset : setup.presets)
    {
        found.presets.push_back(EffectTime(setup.type, preset, build));
    }

    if (snd::FollowsVariables(effects.setups, sound))
    {
        found.preset_rule = PresetRule::kLocalVariables;
    }

    return found;
}

} // namespace ntdlib::sequence_export::rvl
