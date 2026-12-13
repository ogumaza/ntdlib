// SPDX-License-Identifier: MIT

// The effects behind CC91 in a conversion of a Switch game's sound archive: the effects that the game's code puts on
// nn::atk's aux buses for a sound (sar/game_rules.h, bezel/startup_effects.h), with their reverb time from a run of
// ntdlib's models of them.

#pragma once

#include <array>
#include <optional>

#include "ntdlib/sar/game_rules.h"
#include "ntdlib/sequence_export/performance.h"

namespace ntdlib::sequence_export::nx
{

// The reverb time of `preset` (steps::MeasureEffect), or none where its response gives none. The model runs on the
// impulse of steps::ImpulseResponse, without the dry gain: the output doesn't contain the direct sound.
// - An I3DL2 reverb runs as nn::atk's aux effect of WarioWare: Get It Together! (nx::atk::I3dl2AuxEffect), on frames of
//   240 samples of 4 channels at 48 kHz. The impulse is 1 << 22. The model holds its output to 24 bits.
// - The renderer's reverb runs as nn::atk's EffectReverb sets it up on the renderer (nx::atk::MakeEffect), through the
//   renderer's reverb (audio::ApplyReverb) at 48 kHz on frames of 240 samples. The impulse is 1 << 20. The reverb
//   works on samples times 64 in 32 bits.
// The first run of each preset is kept for later calls. Any thread may call it.
std::optional<double> EffectTime(const ntdlib::sar::ReverbPreset& preset);

// The effects on aux buses A, B and C whose sends CC91 takes in a conversion of a sound in `state` under `rules`
// (PerformOptions::cc91_effects):
// - Bus A: the reverb that bezel::StartupPresets puts there, with its time, for the presets that the rules name. The
//   rules name every preset of a Bezel Engine game's list that the game puts on a bus. A delay there keeps its sends,
//   with the time in which its repeats fall by 60 dB: the renderer's delay as nn::atk's EffectDelay sets it up, run as
//   EffectTime runs the renderer's reverb. Without a known preset, bus A has an effect whose time isn't known. A preset
//   there that is neither a reverb nor the delay throws std::logic_error.
// - Bus B: the reverb of the state (SoundState::bus_b), with its time, or none.
// - Bus C: none.
std::array<std::optional<Cc91Effect>, 3> Cc91EffectsOf(const ntdlib::sar::ArchiveRules& rules,
                                                       const ntdlib::sar::SoundState& state);

} // namespace ntdlib::sequence_export::nx
