// SPDX-License-Identifier: MIT

// The effects that a Bezel Engine game's code puts on nn::atk's aux buses, by the names of the presets in its effect
// list (Data/SheetBin/SoundEffectList.elf). The list gives each preset's type and values. The game's code picks the
// presets by name.
//
// WarioWare: Move It! puts Delay_Waltz on aux bus A, I3DL2_Waltz on aux bus B and Limiter_Waltz on aux bus C as it
// starts (the lambda at 0xc7c1ac in its main), and leaves them there.
//
// WarioWare: Get It Together! puts I3DL2_Default on aux bus A as it starts (0x9176d0 in its main). Its menus put
// I3DL2_Menu there, with the same values (0x8fcd90 and 0x8fcde0). Each stage puts the name at +0x28 of its record
// (0xb508a0 and 0xb52c00), and StageList.elf gives every stage I3DL2_Default. Each microgame puts a reverb on aux bus B
// (sar::ArchiveRules::bus_b). Aux bus C never gets an effect.

#pragma once

#include <array>
#include <functional>
#include <string_view>

namespace ntdlib::bezel
{

// The names of the presets on aux buses A, B and C, or empty for a bus without one, for a game whose effect list has
// the presets that `has` accepts. A list with Move It!'s three presets gets them. Otherwise, a list with I3DL2_Default
// gets it on bus A. Any other list gets none.
std::array<std::string_view, 3> StartupPresets(const std::function<bool(std::string_view)>& has);

} // namespace ntdlib::bezel
