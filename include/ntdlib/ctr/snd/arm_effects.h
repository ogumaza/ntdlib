// SPDX-License-Identifier: MIT

// The models of the effects that the ARM11 runs on an aux bus, for the games' effects of game_effects.h. The models are
// ntdlib::ctr_fx's. The DSP's firmware runs its delay and reverb itself, and no model here follows them.

#pragma once

#include <cstddef>
#include <span>
#include <variant>
#include <vector>

#include "ntdlib/ctr/snd/game_effects.h"
#include "ntdlib/ctr_fx/effects.h"

namespace ntdlib::ctr::snd
{

// The models of the effects of a bus's list that the ARM11 runs, set up as their libraries set them up, with their
// buffers in silence. They run in the order of the list. The firmware's delay and reverb stay out. A copy holds the
// models' whole state.
class ArmEffects
{
public:
    ArmEffects() = default;

    // Sets up the models of `effects`. Throws std::invalid_argument for a kind that isn't known and for parameters that
    // the libraries refuse.
    explicit ArmEffects(std::span<const AuxEffect> effects);

    // Whether the bus has an effect that the ARM11 runs.
    bool Any() const;

    // Runs the models over a frame of `channels`, of `samples` samples each, in place.
    void Process(const ctr_fx::Channels& channels, std::size_t samples);

private:
    std::vector<std::variant<ctr_fx::Reverb, ctr_fx::Delay>> models_;
};

} // namespace ntdlib::ctr::snd
