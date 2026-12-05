// SPDX-License-Identifier: MIT

// The FX lines of games that set them from data that the tests don't have.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "ntdlib/jaudio/fx_lines.h"
#include "ntdlib/sequence_export/jaudio/echo.h"

namespace jaudio_fx_lines
{

// Pikmin 2's, from the first FX scene of the USA release's PSound.aaf. Lines 0 and 2 go to the left side, lines 1 and 3
// to the right side, and all four to the surround.
inline ntdlib::sequence_export::jaudio::GameFxLines Pikmin2()
{
    constexpr std::array<int16_t, 8> kMusicFilter = {0, 0, 0x34e, 0x34e, 0x126b, 0x2097, 0x346d, -0x1000};
    constexpr std::array<int16_t, 8> kDolbyFilter = {0x440, 0x715, 0x9eb, 0xea4, 0x135d, 0x1724, 0x1ccf, -0x1000};

    ntdlib::sequence_export::jaudio::GameFxLines fx;
    for (std::size_t line = 0; line < fx.lines.size(); line++)
    {
        const uint16_t side = line % 2 == 0 ? ntdlib::jaudio::kLeftBus : ntdlib::jaudio::kRightBus;
        fx.lines[line] = {.flags = 1, .subframes = 48, .buses = {side, ntdlib::jaudio::kSurroundBus}};
        if (line < 2)
        {
            fx.lines[line].levels = {0x1000, 0x1000};
            fx.lines[line].filter = kMusicFilter;
        }
        else
        {
            fx.lines[line].levels = {0x2ee0, 0x7ff};
            fx.lines[line].filter = kDolbyFilter;
        }
    }

    return fx;
}

} // namespace jaudio_fx_lines
