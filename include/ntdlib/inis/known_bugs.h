// SPDX-License-Identifier: MIT

// The known bugs of the stream player of iNiS's rhythm games (xsflib/known_bugs.h).

#pragma once

#include <vector>

#include "xsflib/known_bugs.h"

#include "ntdlib/ntr/code.h"

namespace ntdlib::inis
{

// The stream player's start halves the record's timer and drops the remainder. Osu! Tatakae! Ouendan 2 loads the
// timer at 0x0204B950, halves it at 0x0204B95C (lsr r3, r3, #1) and passes it to the SDK's stream set-up 0x02049490,
// its one call (0x0204B980). The set-up makes each channel's timer as the timer times 32 (lsl r7, r0, #5 at
// 0x0204952C), and the alarm's period as the buffer's samples times the timer over the interval (0x020494E8 to
// 0x020494F4). Elite Beat Agents halves the timer the same way (0x02047820). The fill writes two samples for each of
// the stream's (Game::buffer_step). The channels must therefore play at twice the stream's rate: the record's timer
// times 32 over 2. Every stream with an even timer plays at that rate. A stream with an odd timer plays faster: in
// Ouendan 2, Block08_IN and NewStage_App (timer 47) play at 0x2E0 for 0x2F0, and Block_Drums (timer 11) at 0xA0 for
// 0xB0. The fix plays the channels at the record's timer times 32 over the step (ChannelTimer).
inline constexpr xsflib::KnownBug kStreamTimerRemainder{
    .id = "inis-stream-timer-drops-remainder",
    .console = "DS",
    .driver = "iNiS's stream player",
    .description =
        "A stream whose timer is odd plays faster than its rate because the player drops the remainder "
        "when it halves the timer, and the fix plays the stream at its rate.",
};

// The fixes of the known bugs that `arm9`, a game's ARM9 binary decompressed (ntr::Arm9Code), takes: each fix whose
// original words `arm9` contains (ntr::CodeFixesIn), in the order of the bugs. The fix of kStreamTimerRemainder covers
// Osu! Tatakae! Ouendan 2 (Japan). Three words pass the timer whole (0x0204B95C: mov r3, r3), make each channel's timer
// the timer times 16 (0x0204952C: lsl r7, r0, #4), and divide the buffer's bytes of PCM16 by 4 in place of 2 before the
// alarm's product (0x020494E8: lsreq r0, r0, #2). With a step of 2, the channel's timer and the alarm's period stay
// whole numbers. The third word is right only for a PCM16 buffer: all 336 streams of Ouendan 2 are IMA-ADPCM, and the
// start decodes them to PCM16. No other game's code takes a fix: no stream of Elite Beat Agents or Osu! Tatakae!
// Ouendan has an odd timer.
std::vector<ntr::CodeFix> CodeFixesOf(const ntr::LoadedCode& arm9);

} // namespace ntdlib::inis
