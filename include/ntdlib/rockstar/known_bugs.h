// SPDX-License-Identifier: MIT

// The known bugs of the stream player of Grand Theft Auto: Chinatown Wars (xsflib/known_bugs.h).

#pragma once

#include <vector>

#include "xsflib/known_bugs.h"

#include "ntdlib/ntr/code.h"

namespace ntdlib::rockstar
{

// The player's decoder of IMA-ADPCM (0x02173988 in the USA release) stops a sample that falls below -0x8000 at -0x8000
// (0x02173A30: cmp ip, r4 and movlt ip, r4). A sample that rises past 0x7FFF becomes the step's difference instead
// (0x02173A40: cmp ip, lr and movgt ip, r8), a jump from the top of the range to near the middle. The register that
// holds 0x7FFF for the comparison shows the stop that the decoder means. The streams of the USA release reach the jump
// 101 times, 95 of them in stations 0 and 13. The fix stops the sample at 0x7FFF, as IMA's step does
// (wave::ImaAdpcmNext).
inline constexpr xsflib::KnownBug kAdpcmOverflow{
    .id = "rockstar-stream-adpcm-overflow-jumps",
    .console = "DS",
    .driver = "Grand Theft Auto: Chinatown Wars's stream player",
    .description =
        "A stream sample of IMA-ADPCM that rises past the top of the range drops to near the middle, and "
        "the fix holds it at the top.",
};

// The fixes of the known bugs that `arm9`, a game's ARM9 binary (ntr::Arm9Code), takes: each fix whose original words
// `arm9` contains (ntr::CodeFixesIn), in the order of the bugs. The fix of kAdpcmOverflow covers the USA release: one
// word stops the sample at 0x7FFF (0x02173A44: movgt ip, r8 becomes movgt ip, lr).
std::vector<ntr::CodeFix> CodeFixesOf(const ntr::LoadedCode& arm9);

} // namespace ntdlib::rockstar
