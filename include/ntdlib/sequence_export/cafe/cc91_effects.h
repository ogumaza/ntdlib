// SPDX-License-Identifier: MIT

// The effect behind CC91 in a conversion of a Wii U game's sound archive: the effects that the game puts on the TV's
// aux A for a sound (cafe/snd/game_effects.h), with their reverb time from a run of ntdlib's models of them.

#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "ntdlib/cafe/snd/effect_setup.h"
#include "ntdlib/cafe/snd/game_effects.h"
#include "ntdlib/sequence_export/performance.h"

namespace ntdlib::sequence_export::cafe
{

// The reverb time of the effects `chain` on one bus, run in order (steps::MeasureEffect), or none where their response
// gives none or one of them doesn't start. The input is an impulse of 1 << 23 on the left and the right. The models run
// at `rate`, the rate of AX's renderer: 32,000 or 48,000 Hz. Another rate gives no time. The first run of each chain at
// each rate is kept for later calls. Any thread may call it.
std::optional<double> EffectTime(const std::vector<ntdlib::cafe::snd::EffectSetup>& chain, uint32_t rate);

// The effects on the TV's aux A whose sends CC91 takes in a conversion of the sound with index `sound`, from the
// effects of the game of the sound's archive (PerformOptions::cc91_effects):
// - A game without known effects (a null `effects`): an effect whose time isn't known.
// - Effects on the TV's aux A for the sound: their kind and the time of the whole chain, at the game's renderer rate
//   (GameEffects::renderer_rate). A chain with an effect that no model follows has no time. So has a chain of
//   nw::snd's classes in a game whose library no model follows (EffectLibrary::kSndUser).
// - Effects on the TV's aux A for other sounds only: an effect whose time isn't known. In the game, the sound plays
//   through them when it plays with those sounds.
// - No effect on the TV's aux A for any sound: a bus without the effect. Its sends leave CC91.
Cc91Effect Cc91EffectOf(const ntdlib::cafe::snd::GameEffects* effects, uint32_t sound);

} // namespace ntdlib::sequence_export::cafe
