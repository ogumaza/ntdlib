// SPDX-License-Identifier: MIT

// The models of the effects that the ARM11 runs on an aux bus (see arm_effects.h).

#include "ntdlib/ctr/snd/arm_effects.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <variant>

#include "ntdlib/ctr/snd/game_effects.h"
#include "ntdlib/ctr_fx/effects.h"

namespace ntdlib::ctr::snd
{

namespace
{

using ctr_fx::Delay;
using ctr_fx::Library;
using ctr_fx::Reverb;

// The model of `effect`, an effect that the ARM11 runs, set up as its library sets the effect up.
std::variant<Reverb, Delay> MakeModel(const AuxEffect& effect)
{
    switch (effect.kind)
    {
    case AuxEffect::Kind::kNwSndReverb:
        return Reverb(Library::kNwSnd, effect.reverb);
    case AuxEffect::Kind::kNnSndReverb:
        return Reverb(Library::kNnSnd, effect.reverb);
    case AuxEffect::Kind::kNnSndReverb2011:
        return Reverb(Library::kNnSnd2011, effect.reverb);
    case AuxEffect::Kind::kNwSndReverb2011:
        return Reverb(Library::kNwSnd2011, effect.reverb);
    case AuxEffect::Kind::kDelay:
        return Delay(effect.delay);
    case AuxEffect::Kind::kFirmwareDelay:
    case AuxEffect::Kind::kFirmwareReverb:
        break;
    }

    throw std::invalid_argument("an effect of kind " + std::to_string(static_cast<uint32_t>(effect.kind)));
}

} // namespace

ArmEffects::ArmEffects(std::span<const AuxEffect> effects)
{
    for (const AuxEffect& effect : effects)
    {
        if (!effect.InFirmware())
        {
            models_.push_back(MakeModel(effect));
        }
    }
}

bool ArmEffects::Any() const
{
    return !models_.empty();
}

void ArmEffects::Process(const ctr_fx::Channels& channels, std::size_t samples)
{
    for (std::variant<Reverb, Delay>& model : models_)
    {
        std::visit([&channels, samples](auto& effect) { effect.Process(channels, samples); }, model);
    }
}

} // namespace ntdlib::ctr::snd
