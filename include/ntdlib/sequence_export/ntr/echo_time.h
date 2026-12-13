// SPDX-License-Identifier: MIT

// The reverb time of the DS's capture reverb (ntdlib::ntr::Reverb) in a conversion's MIDI files. The capture units
// record the mix into a buffer, and channels 1 and 3 play it back half a buffer later at the reverb's volume. The mix
// then contains the playback too. Each sound therefore repeats every half buffer, each repeat lower by the volume: an
// echo.

#pragma once

#include <optional>

#include "ntdlib/ntr/archive_player.h"

namespace ntdlib::sequence_export::ntr
{

// The capture reverb's name in the approximations.
inline constexpr char kCaptureReverb[] = "the capture reverb";

// The reverb time of the capture reverb `reverb`: the time in which the repeats of its echo (ntdlib::ntr::EchoOf) fall
// by 60 dB (steps::EchoReverbTime). None where the reverb has no echo, and at a volume of 127, whose repeats don't
// fall.
std::optional<double> EchoTime(const ntdlib::ntr::Reverb& reverb);

} // namespace ntdlib::sequence_export::ntr
