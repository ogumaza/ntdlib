// SPDX-License-Identifier: MIT

// What the files of the Krawall player share: the effects of the volume column and the step to the next order.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/bytes.h"

#include "ntdlib/krawall/build.h"
#include "ntdlib/krawall/effects.h"
#include "ntdlib/krawall/module.h"
#include "ntdlib/krawall/player.h"
#include "ntdlib/mapped_bytes.h"
#include "ntdlib/warnings.h"

namespace ntdlib::krawall
{

// The volume column's effects, by the column's high digit from 6.
enum ColumnEffect : int
{
    kColumnVolumeSlideDown = 0,
    kColumnVolumeSlideUp = 1,
    kColumnFineVolumeDown = 2,
    kColumnFineVolumeUp = 3,
    kColumnVibratoSpeed = 4,
    kColumnVibrato = 5,
    kColumnPan = 6,
    kColumnPanSlideLeft = 7,
    kColumnPanSlideRight = 8,
    kColumnPortaNote = 9,
};

// Moves `order` to the next order of `module`, past the markers between songs (+++). Returns true if it passed a
// marker.
inline bool NextOrder(const ModuleInfo& module, uint8_t& order)
{
    order++;
    bool marker = false;
    while (module.orders[order] == kOrderSkip && order < module.order_count)
    {
        order++;
        marker = true;
    }

    return marker;
}

} // namespace ntdlib::krawall
