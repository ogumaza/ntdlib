// SPDX-License-Identifier: MIT

// The effects that known Wii U games put on AX's aux buses through nw::snd. A game sets its effects up at run time, and
// its sound archives don't contain them. A tool that plays or converts a game's sounds without the game's code takes
// them from here. The table finds a game by the SHA-1 of one of its sound archives (known_archives.h). Each entry cites
// the places in the game's code that set the effects up. The addresses are in the executable of the game's USA
// release. Another release of a game has other archives, and it has no entry until someone has read its code.

#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

#include "ntdlib/cafe/snd/effect_setup.h"

namespace ntdlib::cafe::snd
{

// The system library whose effects nw::snd's classes (FxReverbHi, FxReverbStd, FxChorus and FxDelay) call in a game.
// The models of cafe/axfx follow snduser2.rpl.
enum class EffectLibrary : uint8_t
{
    kSndUser2,
    // snd_user.rpl. Its AXFXReverbHiExp and AXFXReverbStdExp differ from snduser2's. No model follows its effects.
    kSndUser,
    // The game appends only the effect classes of its code.
    kNone,
};

// The effects of a game: the game's name, the SHA-1s of its sound archives, the library that nw::snd's classes call,
// the rate of AX's renderer, and the effects in the order that the game appends them.
struct GameEffects
{
    const char* game; // for a tool's messages
    std::vector<std::string_view> archive_sha1s;
    EffectLibrary library = EffectLibrary::kSndUser2;
    // The rate in Hz at which AX's renderer runs, and the effects with it: 32,000 or 48,000, as the game starts AX.
    // AXInit and snd_core start the 32 kHz renderer. AXInitWithParams in sndcore2 starts either.
    uint32_t renderer_rate = 0;
    std::vector<EffectSetup> setups;
};

// The effects of the game whose sound archive has the SHA-1 `archive_sha1`, in 40 lowercase hex digits, or nullptr.
const GameEffects* FindGameEffects(std::string_view archive_sha1);

} // namespace ntdlib::cafe::snd
