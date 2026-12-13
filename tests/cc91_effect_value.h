// SPDX-License-Identifier: MIT

// What the tests of the consoles' effects behind CC91 share (sequence_export/*/cc91_effects.h): the General MIDI 2
// value of an effect's reverb time.

#pragma once

#include "seqlib/midi/reverb.h"

#include "ntdlib/sequence_export/performance.h"

namespace cc91_effect_tests
{

// General MIDI 2's Reverb Time value of the one time of `effect`, or -1 for none.
inline int ValueOf(const ntdlib::sequence_export::Cc91Effect& effect)
{
    return effect.times.size() == 1 && effect.times[0].tick == 0
               ? static_cast<int>(seqlib::midi::ReverbTimeValue(effect.times[0].seconds))
               : -1;
}

} // namespace cc91_effect_tests
