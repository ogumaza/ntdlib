// SPDX-License-Identifier: MIT

#include "ntdlib/inis/known_bugs.h"

#include <array>
#include <vector>

#include "ntdlib/ntr/code.h"

namespace ntdlib::inis
{

namespace
{

using ntr::GameWord;

// Osu! Tatakae! Ouendan 2 (Japan): lsr r3, r3, #1 becomes mov r3, r3; lsl r7, r0, #5 becomes lsl r7, r0, #4; and
// lsreq r0, r0, #1 becomes lsreq r0, r0, #2.
constexpr std::array<GameWord, 3> kOuendan2Original = {{
    {0x0204B95C, 0xE1A030A3},
    {0x0204952C, 0xE1A07280},
    {0x020494E8, 0x01A000A0},
}};
constexpr std::array<GameWord, 3> kOuendan2Fixed = {{
    {0x0204B95C, 0xE1A03003},
    {0x0204952C, 0xE1A07200},
    {0x020494E8, 0x01A00120},
}};

constexpr std::array<ntr::CodeFix, 1> kCodeFixes = {{
    {&kStreamTimerRemainder, kOuendan2Original, kOuendan2Fixed},
}};

} // namespace

std::vector<ntr::CodeFix> CodeFixesOf(const ntr::LoadedCode& arm9)
{
    return ntr::CodeFixesIn(arm9, kCodeFixes);
}

} // namespace ntdlib::inis
