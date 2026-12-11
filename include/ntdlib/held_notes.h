// SPDX-License-Identifier: MIT

// Held notes and held sounds: a note or wait that lasts until the game stops the sound, and how long a converted
// sound that the game holds without end lasts. The length analyses of the sequence players, the performers and the
// conversions use them.

#pragma once

#include <cstdint>

namespace ntdlib
{

// A held note or wait: one of this many ticks or more. That's 200 beats at the default timebase, and minutes at any
// usual tempo. Games use such notes and waits for sounds that they stop themselves. Music's notes are far shorter.
inline constexpr int32_t kHeldTicks = 9600;

// The seconds that a converted sound lasts after its last change where the game holds it without end, such as tracks
// that wait on looping notes that never end, or notes held after a sequence's timing has stopped.
inline constexpr double kHoldSeconds = 10.0;

} // namespace ntdlib
