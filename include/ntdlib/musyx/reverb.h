// SPDX-License-Identifier: MIT

// The settings of MusyX's reverbs, and the reverb time of a MIDI file that sends to one. The SDK's AXFX reverbs on the
// GameCube take the same settings.

#pragma once

namespace ntdlib::musyx
{

// The settings of one of MusyX's reverbs, in the order of its block: the coloration, the mix, the time and the damping,
// then the pre-delay and the crosstalk. The time and the pre-delay are in seconds. The high-quality reverb
// (SND_AUX_REVERBHI) takes all six. With `standard`, the reverb is the standard one (SND_AUX_REVERBSTD). The standard
// reverb has no crosstalk.
struct ReverbSettings
{
    float coloration = 0, mix = 0, time = 0, damping = 0, pre_delay = 0, crosstalk = 0;
    bool standard = false;

    bool operator==(const ReverbSettings&) const = default;
};

// Returns the reverb time of a reverb on aux A with `settings`, in seconds: its time setting. A note that sends to the
// reverb and plays alone decays within two steps of General MIDI 2's Reverb Time of this value, by the measure of
// seqlib::midi::MeasureReverbTime. The settings of aux B and rows 5 to 8 of the Red reverb table were never run. The
// rule is taken to hold for them too.
inline double ReverbTime(const ReverbSettings& settings)
{
    return settings.time;
}

} // namespace ntdlib::musyx
