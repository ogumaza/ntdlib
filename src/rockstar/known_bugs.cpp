// SPDX-License-Identifier: MIT

#include "ntdlib/rockstar/known_bugs.h"

#include <array>
#include <vector>

#include "ntdlib/ntr/code.h"

namespace ntdlib::rockstar
{

namespace
{

using ntr::GameWord;

// Grand Theft Auto: Chinatown Wars (USA): movgt ip, r8 becomes movgt ip, lr.
constexpr std::array<GameWord, 1> kOverflowOriginal = {{{0x02173A44, 0xC1A0C008}}};
constexpr std::array<GameWord, 1> kOverflowFixed = {{{0x02173A44, 0xC1A0C00E}}};

constexpr std::array<ntr::CodeFix, 1> kCodeFixes = {{
    {&kAdpcmOverflow, kOverflowOriginal, kOverflowFixed},
}};

} // namespace

std::vector<ntr::CodeFix> CodeFixesOf(const ntr::LoadedCode& arm9)
{
    return ntr::CodeFixesIn(arm9, kCodeFixes);
}

} // namespace ntdlib::rockstar
