// SPDX-License-Identifier: MIT

// The effects on aux bus A whose sends CC91 takes in a conversion. Each console's module that gives a sound's
// Cc91Effect (PerformOptions::cc91_effects) starts from them. The header uses the converters' layer (sequence_export).

#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "ntdlib/sequence_export/performance.h"
#include "ntdlib/sequence_export/steps/reverb_times.h"

namespace ntdlib::sequence_export::steps
{

// The effects on bus A for one sound, and the sound's Cc91Effect.
template <typename Setup>
struct BusAEffects
{
    std::vector<Setup> chain; // in the order that the game appends them
    Cc91Effect effect;        // final where `chain` is empty, else only named kEffectOnBusA
};

// Finds the effects on bus A for the sound with index `sound`. `setups` contains the effects that a game puts on the
// buses for the sound's archive. The chain is the part of EffectsFor(setups, sound) that `on_a(setup)` accepts.
// EffectsFor is the one of the console of `Setup`, found by argument-dependent lookup. Where the chain is empty, the
// effect is final:
// - A game without effects for the archive: an effect whose time isn't known.
// - An effect on bus A for other sounds only: an effect whose time isn't known. In the game, the sound plays through it
//   when it plays with those sounds.
// - No effect on bus A for any sound: a bus without the effect (start_preset 0). Its sends leave CC91.
template <typename Setup, typename OnBusA>
BusAEffects<Setup> EffectsOnBusA(const std::vector<Setup>& setups, uint32_t sound, const OnBusA& on_a)
{
    BusAEffects<Setup> found{.effect = {.name = kEffectOnBusA}};
    if (setups.empty())
    {
        return found;
    }

    found.chain = EffectsFor(setups, sound);
    std::erase_if(found.chain, [&on_a](const Setup& setup) { return !on_a(setup); });
    if (found.chain.empty())
    {
        found.effect.start_preset = std::ranges::any_of(setups, on_a) ? -1 : 0;
    }

    return found;
}

} // namespace ntdlib::sequence_export::steps
