// SPDX-License-Identifier: MIT

// The mixers of a voice of the JAudio DSP program. Jac, JAudio1 and JAudio2 share them.

#pragma once

#include <array>
#include <cstdint>

namespace ntdlib::jaudio
{

// Each of a voice's six mixers: its bus in the high byte, and in each of the low two nibbles a level that scales it: 1
// the pan, 2 the effect send, 3 the surround level, 5 to 7 the same subtracted from 1. 0xffff in the first switches to
// the auto mixer of Dolby mode.
using MixConfigs = std::array<uint16_t, 6>;

// The mixers of a track that connects none: the left and the right output, and the inputs of FX lines 0 and 1.
inline constexpr MixConfigs kDefaultMixConfigs = {0x150, 0x210, 0x352, 0x412, 0, 0};

inline constexpr uint16_t kAutoMixConfig = 0xffff;

// The bus of FX line 0. The buses of the other lines come after it.
inline constexpr uint32_t kFirstFxBus = 3;

} // namespace ntdlib::jaudio
