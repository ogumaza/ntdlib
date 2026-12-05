// SPDX-License-Identifier: MIT

// The parts of a SoundFont that the conversions of several drivers share: whether a sample loops, and the presets and
// instruments that each name one zone. seqlib's sf2::UnrollLoop() and sf2::InstrumentPreset() make the loops and the
// presets.

#pragma once

#include <string>
#include <vector>

#include "seqlib/sf2/presets.h"
#include "seqlib/sf2/soundfont.h"

namespace ntdlib::sequence_export::steps
{

namespace sf2 = seqlib::sf2;

// Returns true if `s` has a loop. A sample without one keeps the loop points 0 and 0.
inline bool Looped(const sf2::Sample& s)
{
    return s.loop_end > s.loop_start;
}

// Returns the instrument that a preset from sf2::InstrumentPreset() names.
int PresetInstrument(const sf2::Preset& preset);

// Returns an instrument named `name` that contains a global zone and then `zones`. Every instrument of the conversions
// that share these steps comes from here. The global zone contains seqlib's kGlobalZoneModulators. Those modulators
// turn the default velocity-to-filter modulators off, give the pitch wheel its full range and give CC10 the pan range
// that most synthesizers give it. SoundFont 2.04's default modulator gives the pitch wheel 127/128 of the range that
// RPN 0 sets. FluidSynth follows it. Without the set, a bend of 34 semitones plays 27 cents flat. The specification's
// default modulator from CC10 to pan has an amount of 1000. FluidSynth and BASSMIDI play it at 500. With the set, a
// player that follows the specification pans the same way. A zone's modulator takes the place of the default modulator
// with the same sources, destination and transform. A local zone's modulator takes the place of the same one in the
// global zone.
sf2::Instrument MakeInstrument(const std::string& name, std::vector<sf2::Zone> zones = {});

} // namespace ntdlib::sequence_export::steps
