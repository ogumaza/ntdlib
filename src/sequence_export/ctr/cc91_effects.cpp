// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/ctr/cc91_effects.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <vector>

#include "ntdlib/ctr/dsp/dsp.h"
#include "ntdlib/ctr/snd/arm_effects.h"
#include "ntdlib/ctr/snd/game_effects.h"
#include "ntdlib/sequence_export/steps/reverb_times.h"

namespace ntdlib::sequence_export::ctr
{

namespace
{

namespace snd = ntdlib::ctr::snd;
namespace dsp = ntdlib::ctr::dsp;

// The impulse of the runs of the models, the impulse of the runs of the games' code that the models match. The models'
// integer stages keep the tail 60 dB down.
constexpr int32_t kImpulse = 1 << 20;

// The chains measured so far, by each effect's kind and parameters, as words.
using ChainKey = std::vector<uint32_t>;
steps::EffectTimes<ChainKey> times;

// The channels of an aux bus: front left, front right, surround left and surround right.
constexpr std::size_t kBusChannels = std::tuple_size_v<ctr_fx::Channels>;

// A frame of an aux bus: 160 samples of each channel.
struct BusFrame
{
    std::array<std::array<int32_t, dsp::kSamplesPerFrame>, kBusChannels> channels{};
};

// The words of the key of `chain`: each effect's kind and every field of its parameters, the floats by their bits.
ChainKey KeyOf(std::span<const snd::AuxEffect> chain)
{
    ChainKey key;
    for (const snd::AuxEffect& effect : chain)
    {
        const ctr_fx::ReverbParam& reverb = effect.reverb;
        const ctr_fx::DelayParam& delay = effect.delay;
        key.insert(key.end(), {static_cast<uint32_t>(effect.kind), reverb.early_reflection_time, reverb.fused_time,
                               reverb.pre_delay_time, std::bit_cast<uint32_t>(reverb.coloration),
                               std::bit_cast<uint32_t>(reverb.damping), reverb.filter_sizes[0], reverb.filter_sizes[1],
                               reverb.filter_sizes[2], std::bit_cast<uint32_t>(reverb.early_gain),
                               std::bit_cast<uint32_t>(reverb.fused_gain), reverb.enable_surround,
                               reverb.high_pass_damping, delay.delay_time, std::bit_cast<uint32_t>(delay.feedback),
                               std::bit_cast<uint32_t>(delay.damping), delay.enable_surround});
    }

    return key;
}

} // namespace

std::optional<double> EffectTime(std::span<const snd::AuxEffect> chain)
{
    if (chain.empty() || std::ranges::any_of(chain, &snd::AuxEffect::InFirmware))
    {
        return std::nullopt;
    }

    const auto respond = [chain](double seconds)
    {
        snd::ArmEffects effects(chain);
        const auto process = [&effects](BusFrame& frame)
        {
            effects.Process({frame.channels[0].data(), frame.channels[1].data(), frame.channels[2].data(),
                             frame.channels[3].data()},
                            dsp::kSamplesPerFrame);
        };

        return steps::ImpulseResponse<BusFrame>(seconds, dsp::kSampleRate, kImpulse, process);
    };

    return times.Time(KeyOf(chain), respond, dsp::kSampleRate);
}

std::optional<Cc91Effect> Cc91EffectOf(std::string_view archive_sha1, std::string_view label, uint8_t game_effect)
{
    const snd::AuxEffectLists* buses = snd::EffectsWhilePlaying(archive_sha1, label, game_effect);
    if (!buses)
    {
        return std::nullopt;
    }

    const std::vector<snd::AuxEffect>& chain = (*buses)[0];
    Cc91Effect found;
    if (chain.empty())
    {
        found.name = steps::kEffectOnBusA;
        found.start_preset = 0;

        return found;
    }

    // The kind, for the approximations: a reverb where the chain has one, else a delay.
    found.kind = snd::HasReverbOnBusA(*buses) ? steps::ReverbKind::kReverb : steps::ReverbKind::kEcho;
    found.name = steps::NameOnBusA(found.kind);
    if (const std::optional<double> seconds = EffectTime(chain))
    {
        found.times = {{.tick = 0, .seconds = *seconds}};
    }

    return found;
}

} // namespace ntdlib::sequence_export::ctr
