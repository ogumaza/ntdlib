// SPDX-License-Identifier: MIT

#include "ntdlib/cafe/snd/effects.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "ntdlib/cafe/ax/pb.h"
#include "ntdlib/cafe/ax/system.h"
#include "ntdlib/cafe/axfx/axfx.h"
#include "ntdlib/cafe/axfx/chorus.h"
#include "ntdlib/cafe/axfx/delay.h"
#include "ntdlib/cafe/axfx/reverb_hi.h"
#include "ntdlib/cafe/axfx/reverb_std.h"
#include "ntdlib/cafe/snd/effect_setup.h"
#include "ntdlib/cafe/snd/nintendo_land_effects.h"
#include "ntdlib/cafe/snd/util.h"
#include "ntdlib/nwsnd/cafe_policy.h"
#include "ntdlib/nwsnd/console.h"

namespace ntdlib::cafe::snd
{
namespace
{

using ntdlib::nwsnd::CafePolicy;

float Float(uint32_t word)
{
    return std::bit_cast<float>(word);
}

// The classes' clamp of a gain or a share: 1 above 1, and below 0 (or for NaN) 0.
float UpToOne(float x)
{
    return x > 1.0f ? 1.0f : CafePolicy::AtLeastZero(x);
}

// The reverbs' pre-delay: the maximum's raw value when the time is longer, else at least 0.
float PreDelay(float time, float max)
{
    return time > max ? max : CafePolicy::AtLeastZero(time);
}

// Whether a model's UpdateBuffer skips the frame while the device mixes for Dolby Pro Logic II: nw::snd's classes do,
// and Nintendo Land's don't.
template <typename Effect>
constexpr bool kSkipsDpl2 =
    !std::is_same_v<Effect, nintendo_land::Reverb> && !std::is_same_v<Effect, nintendo_land::Delay>;

} // namespace

axfx::ReverbHiExp::Params ReverbHiParams(std::span<const uint32_t> words)
{
    axfx::ReverbHiExp::Params p;
    p.early_mode = words[6];
    p.pre_delay_time_max = CafePolicy::AtLeastZero(Float(words[7]));
    p.pre_delay_time = PreDelay(Float(words[0]), Float(words[7]));
    p.fused_mode = words[8];
    p.fused_time = CafePolicy::AtLeastZero(Float(words[1]));
    p.coloration = UpToOne(Float(words[2]));
    p.damping = UpToOne(Float(words[3]));
    p.crosstalk = UpToOne(Float(words[4]));
    p.early_gain = UpToOne(Float(words[9]));
    p.fused_gain = UpToOne(Float(words[10]));
    p.out_gain = UpToOne(Float(words[5]));
    p.send_gain = 0.0f;

    return p;
}

axfx::ReverbStdExp::Params ReverbStdParams(std::span<const uint32_t> words)
{
    axfx::ReverbStdExp::Params p;
    p.early_mode = words[5];
    p.pre_delay_time_max = CafePolicy::AtLeastZero(Float(words[6]));
    p.pre_delay_time = PreDelay(Float(words[0]), Float(words[6]));
    p.fused_mode = words[7];
    p.fused_time = CafePolicy::AtLeastZero(Float(words[1]));
    p.coloration = UpToOne(Float(words[2]));
    p.damping = UpToOne(Float(words[3]));
    p.early_gain = UpToOne(Float(words[8]));
    p.fused_gain = UpToOne(Float(words[9]));
    p.out_gain = UpToOne(Float(words[4]));
    p.send_gain = 0.0f;

    return p;
}

axfx::ChorusExp::Params ChorusParams(std::span<const uint32_t> words)
{
    // The delay: at most 50 ms, and at least 0.1 ms. The rate: at most 2 Hz, and at least 0.1 Hz.
    const float delay = Float(words[0]);
    const float rate = Float(words[2]);
    const float feedback = Float(words[3]);

    axfx::ChorusExp::Params p;
    p.delay_time = delay > 50.0f ? 50.0f : CafePolicy::Max(delay, 0.1f);
    p.depth = UpToOne(Float(words[1]));
    p.rate = rate > 2.0f ? 2.0f : CafePolicy::Max(rate, 0.1f);
    p.feedback = feedback > 0.99f ? 0.99f : CafePolicy::AtLeastZero(feedback);
    p.out_gain = UpToOne(Float(words[4]));
    p.send_gain = 0.0f;

    return p;
}

axfx::DelayExp::Params DelayParams(std::span<const uint32_t> words)
{
    // The longest delay is at least 0.04 ms. A delay longer than the raw maximum takes the raw maximum. Any other delay
    // is at least 0.04 ms.
    const float delay = Float(words[0]);
    const float feedback = Float(words[1]);
    const float max_delay = Float(words[3]);

    axfx::DelayExp::Params p;
    p.max_delay = CafePolicy::Max(max_delay, 0.04f);
    p.delay = delay > max_delay ? max_delay : CafePolicy::Max(delay, 0.04f);
    p.feedback = feedback > 0.99f ? 0.99f : CafePolicy::AtLeastZero(feedback);
    p.lpf = UpToOne(Float(words[4]));
    p.out_gain = UpToOne(Float(words[2]));
    p.send_gain = 0.0f;

    return p;
}

bool BusEffects::Append(const EffectSetup& setup, uint32_t rate)
{
    if (setup.params.size() < EffectParamWords(setup.type))
    {
        return false;
    }

    Model model;
    bool initialized = false;
    switch (setup.type)
    {
    case EffectType::kReverbHi:
        initialized = model.emplace<axfx::ReverbHiExp>().Init(ReverbHiParams(setup.params), rate);
        break;
    case EffectType::kReverbStd:
        initialized = model.emplace<axfx::ReverbStdExp>().Init(ReverbStdParams(setup.params), rate);
        break;
    case EffectType::kChorus:
        initialized = model.emplace<axfx::ChorusExp>().Init(ChorusParams(setup.params), rate);
        break;
    case EffectType::kDelay:
        initialized = model.emplace<axfx::DelayExp>().Init(DelayParams(setup.params), rate);
        break;
    case EffectType::kNintendoLandReverb:
        initialized = model.emplace<nintendo_land::Reverb>().Init(setup.params);
        break;
    case EffectType::kNintendoLandDelay:
        initialized = model.emplace<nintendo_land::Delay>().Init(setup.params);
        break;
    }
    if (initialized)
    {
        models_.push_back(std::move(model));
    }

    return initialized;
}

void BusEffects::Process(const axfx::Buffers& frame, uint32_t samples, bool skip_dpl2)
{
    for (Model& model : models_)
    {
        const auto process = [&frame, samples, skip_dpl2]<typename Effect>(Effect& effect)
        {
            if (!skip_dpl2 || !kSkipsDpl2<Effect>)
            {
                effect.Process(frame, samples);
            }
        };
        std::visit(process, model);
    }
}

Effects::Effects(ax::System& system, const std::vector<EffectSetup>& setups, const std::array<OutputMode, 2>& modes)
    : system_(&system)
{
    // AXGetInputSamplesPerSec: 32,000 or 48,000, a frame's samples in 3 ms. In the enhanced mode, the aux buses run at
    // 32 kHz.
    const auto rate = static_cast<uint32_t>(system.AuxSamplesPerFrame() * 1000 / 3);
    for (const EffectSetup& setup : setups)
    {
        if (setup.device > kEffectDeviceDrc || setup.bus > 2)
        {
            continue;
        }

        const auto device = setup.device == kEffectDeviceTv ? ax::System::Device::kTv : ax::System::Device::kDrc;
        const auto on_bus = [device, &setup](const Bus& bus)
        {
            return bus.device == device && bus.bus == setup.bus;
        };
        auto found = std::ranges::find_if(buses_, on_bus);
        Bus appended{.device = device, .bus = setup.bus, .skip = modes[setup.device] == OutputMode::kDpl2};
        Bus& bus = found != buses_.end() ? *found : appended;
        if (bus.effects.Append(setup, rate) && found == buses_.end())
        {
            buses_.push_back(std::move(appended));
        }
    }

    // The buses' callbacks, once the list of buses no longer moves.
    for (std::size_t i = 0; i < buses_.size(); i++)
    {
        const Bus& bus = buses_[i];
        system.SetAuxReturnVolume(bus.device, 0, bus.bus, ax::kUnityVolume);
        const auto callback = [this, i](std::span<int32_t* const> channels, uint32_t samples)
        {
            Run(buses_[i], channels, samples);
        };
        system.RegisterAuxCallback(bus.device, 0, bus.bus, callback);
    }
}

Effects::~Effects()
{
    for (const Bus& bus : buses_)
    {
        system_->RegisterAuxCallback(bus.device, 0, bus.bus, {});
    }
}

Effects::Snapshot Effects::Save() const
{
    Snapshot snapshot;
    for (const Bus& bus : buses_)
    {
        snapshot.buses.push_back(bus.effects);
    }

    return snapshot;
}

void Effects::Restore(const Snapshot& snapshot)
{
    // The buses stay in their places. Their callbacks point to them.
    for (std::size_t i = 0; i < buses_.size() && i < snapshot.buses.size(); ++i)
    {
        buses_[i].effects = snapshot.buses[i];
    }
}

void Effects::Run(Bus& bus, std::span<int32_t* const> channels, uint32_t samples)
{
    if (channels.size() < axfx::kChannelCount)
    {
        return;
    }

    bus.effects.Process({channels[0], channels[1], channels[2]}, samples, bus.skip);
}

} // namespace ntdlib::cafe::snd
