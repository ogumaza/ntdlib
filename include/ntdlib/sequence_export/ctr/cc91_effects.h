// SPDX-License-Identifier: MIT

// The effect behind CC91 in a conversion of a 3DS game's sound archive: the effects that the game puts on aux bus A
// while a sound plays (ctr/snd/game_effects.h), with their reverb time from a run of ntdlib's models of them.

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "ntdlib/ctr/snd/game_effects.h"
#include "ntdlib/sequence_export/performance.h"

namespace ntdlib::sequence_export::ctr
{

// The reverb time of the effects `chain` on one bus, run in order on their models (ctr/snd/arm_effects.h,
// steps::MeasureEffect), at the DSP's rate. None where the DSP's firmware runs one of them: no model follows the
// firmware's effects. None too where their response gives none. The input is an impulse of 1 << 20 on the front left
// and the front right. The first run of each chain is kept for later calls. Any thread may call it.
std::optional<double> EffectTime(std::span<const ntdlib::ctr::snd::AuxEffect> chain);

// The effect on aux bus A whose sends CC91 takes in a conversion of the sound `label` of the archive whose SHA-1 is
// `archive_sha1`, where the sound's start gives `game_effect` (SequenceStart::game_effect). The effects are those that
// the game runs while it plays the sound (ntdlib::ctr::snd::EffectsWhilePlaying):
// - An archive that neither table of the games' effects lists: none. The caller decides where the sends go.
// - No effect on bus A while the sound plays: a bus without the effect (start_preset 0). Its sends leave CC91.
// - Effects on bus A: their kind and the time of the whole chain (EffectTime). A delay keeps its sends, with the time
//   of its repeats.
std::optional<Cc91Effect> Cc91EffectOf(std::string_view archive_sha1, std::string_view label, uint8_t game_effect);

} // namespace ntdlib::sequence_export::ctr
