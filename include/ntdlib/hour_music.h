// SPDX-License-Identifier: MIT

// The pieces of music that play the hour in Doubutsu no Mori and its GameCube ports, and the weathers for which the
// games arrange them. The Nintendo 64 game and the ports share these numbers.

#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace ntdlib
{

// The numbers of the pieces of music that play the hour. Hour h of the clock (0 to 23) plays piece h + 1.
inline constexpr uint32_t kFirstHourPiece = 1;
inline constexpr uint32_t kLastHourPiece = 24;
inline constexpr uint32_t kHourPieceCount = kLastHourPiece - kFirstHourPiece + 1;

// Whether `piece` plays an hour.
constexpr bool IsHourPiece(uint32_t piece)
{
    return piece >= kFirstHourPiece && piece <= kLastHourPiece;
}

// A weather for which the game arranges each hour piece with a mask of its channels: the game's number of the
// weather, and a short name for it. The Nintendo 64 game keeps a table of masks for each weather: 24 16-bit masks of
// the channels that it mutes, one for each hour piece in order. The table for fine weather is at 0x801137B0, for
// snow at 0x801137E0 and for sakura (cherry blossom) at 0x80113810.
struct HourWeather
{
    uint8_t number;
    std::string_view name;
};

// The arrangements in the order of the tables of masks. Fine comes first. The game plays another piece in the rain,
// its weather 1. Its falling leaves, weather 4, count as weather 3.
inline constexpr std::array<HourWeather, 3> kHourWeathers{{{0, "fine"}, {2, "snow"}, {3, "sakura"}}};

} // namespace ntdlib
