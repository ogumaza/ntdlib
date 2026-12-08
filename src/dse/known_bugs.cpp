// SPDX-License-Identifier: MIT

#include "ntdlib/dse/known_bugs.h"

#include <array>
#include <vector>

#include "ntdlib/ntr/code.h"

namespace ntdlib::dse
{

namespace
{

using ntr::GameWord;

// Explorers of Sky (North America): mov lr, r4 becomes add lr, r4, #1. Then ldr r1, [pc, #0x80], mov r0, #348,
// mla r6, lr, r0, r1 and mov r0, r6 become cmp lr, r4, bgt 0x02074708 (the general pick), mov r2, lr and b 0x02074758
// (its free and return of voice r2).
constexpr std::array<GameWord, 5> kSkyOriginal = {{
    {0x02074688, 0xE1A0E004},
    {0x020746F0, 0xE59F1080},
    {0x020746F4, 0xE3A00F57},
    {0x020746F8, 0xE026109E},
    {0x020746FC, 0xE1A00006},
}};
constexpr std::array<GameWord, 5> kSkyFixed = {{
    {0x02074688, 0xE284E001},
    {0x020746F0, 0xE15E0004},
    {0x020746F4, 0xCA000003},
    {0x020746F8, 0xE1A0200E},
    {0x020746FC, 0xEA000015},
}};

// Explorers of Time and of Darkness (North America) contain the same routine at the same addresses: the same change,
// with mla r5 and mov r0, r5, and the branches to 0x0206523C and 0x0206528C.
constexpr std::array<GameWord, 5> kTimeOriginal = {{
    {0x020651BC, 0xE1A0E004},
    {0x02065224, 0xE59F107C},
    {0x02065228, 0xE3A00F57},
    {0x0206522C, 0xE025109E},
    {0x02065230, 0xE1A00005},
}};
constexpr std::array<GameWord, 5> kTimeFixed = {{
    {0x020651BC, 0xE284E001},
    {0x02065224, 0xE15E0004},
    {0x02065228, 0xCA000003},
    {0x0206522C, 0xE1A0200E},
    {0x02065230, 0xEA000015},
}};

// Nine Hours, Nine Persons, Nine Doors (North America) has Explorers of Sky's routine at 0x02076E5C, word for word
// apart from the literal pool. The change is Sky's, 0x2844 bytes higher.
constexpr std::array<GameWord, 5> kNineHoursOriginal = {{
    {0x02076ECC, 0xE1A0E004},
    {0x02076F34, 0xE59F1080},
    {0x02076F38, 0xE3A00F57},
    {0x02076F3C, 0xE026109E},
    {0x02076F40, 0xE1A00006},
}};
constexpr std::array<GameWord, 5> kNineHoursFixed = {{
    {0x02076ECC, 0xE284E001},
    {0x02076F34, 0xE15E0004},
    {0x02076F38, 0xCA000003},
    {0x02076F3C, 0xE1A0200E},
    {0x02076F40, 0xEA000015},
}};

constexpr std::array<CodeFix, 3> kCodeFixes = {{
    {&kKeyGroupOverflow, kSkyOriginal, kSkyFixed},
    {&kKeyGroupOverflow, kTimeOriginal, kTimeFixed},
    {&kKeyGroupOverflow, kNineHoursOriginal, kNineHoursFixed},
}};

} // namespace

std::vector<CodeFix> CodeFixesOf(const ntr::LoadedCode& arm9)
{
    return ntr::CodeFixesIn(arm9, kCodeFixes);
}

} // namespace ntdlib::dse
