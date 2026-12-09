// SPDX-License-Identifier: MIT

// The part of the driver's pan that a DS zone contains, from the region's pan as the driver reads it. The SoundFont's
// zones (ZoneBalanceOf) and the controllers under a pan LFO (the performer) take it.

#pragma once

#include "ntdlib/sequence_export/linear_pan.h"

namespace ntdlib::sequence_export::ntr
{

// The ZoneBalanceOf of a zone whose region's pan is `region_offset` from the centre, as the driver reads it: from -64
// for full left to 63 for full right (snd::Channel::initial_pan). A region's pan of 0 to 127 in the bank is 64 more.
// `track_pan` is the track's pan of the preset's key, from 0 to 127 (PresetKey::track_pan).
ntdlib::sequence_export::ZoneBalance RegionZoneBalance(int region_offset, int track_pan);

} // namespace ntdlib::sequence_export::ntr
