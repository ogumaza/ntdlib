// SPDX-License-Identifier: MIT

// The effect behind CC91 in a conversion of a Wii game's sound archive: the effect that the game puts on aux bus A for
// a sound (rvl/snd/game_effects.h), with its reverb time from a run of ntdlib's model of the game's AXFX code.

#pragma once

#include <cstdint>
#include <optional>

#include "ntdlib/rvl/axfx/axfx.h"
#include "ntdlib/rvl/snd/effect_setup.h"
#include "ntdlib/sequence_export/performance.h"

namespace ntdlib::sequence_export::rvl
{

// The reverb time of an effect of type `type` with the parameters `params`, in the build `build` of AXFX
// (steps::MeasureEffect), or none where its response gives none or the effect doesn't start. The input is an impulse
// of 1 << 24 on the left and the right. The model runs at AX's rate of 32,000 Hz. The first run of each effect is kept
// for later calls. Any thread may call it.
std::optional<double> EffectTime(ntdlib::rvl::snd::EffectType type, const ntdlib::rvl::snd::EffectParams& params,
                                 ntdlib::rvl::axfx::Build build);

// The effect on bus A whose sends CC91 takes in a conversion of the sound with index `sound`, from the effects that
// the game puts on the buses for the sound's archive (PerformOptions::cc91_effects):
// - A game without effects for the archive: an effect whose time isn't known.
// - One effect on bus A for the sound: its kind and its time. An effect with presets has the time of each preset. The
//   sound picks them by its variables where the game reads them (FollowsVariables). The bus starts in a state that
//   depends on the music before.
// - An effect on bus A for other sounds only: an effect whose time isn't known. In the game, the sound plays through
//   it when it plays with them.
// - No effect on bus A for any sound: a bus without the effect. Its sends leave CC91.
// More than one effect on bus A for the sound gets no time.
Cc91Effect Cc91EffectOf(const ntdlib::rvl::snd::ArchiveEffects& effects, uint32_t sound,
                        ntdlib::rvl::axfx::Build build);

} // namespace ntdlib::sequence_export::rvl
