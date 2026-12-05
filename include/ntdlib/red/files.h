// SPDX-License-Identifier: MIT

// The files of Square's Red driver on a GameCube disc: the pieces of music, the wave banks, the blocks of effects and
// the effects that play alone. The game names each file by a number. A piece names its wave bank and its reverb in its
// header.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "ntdlib/disc/game.h"
#include "ntdlib/musyx/reverb.h"

namespace ntdlib::red
{

// The form of a name of a Red game's file: a prefix, the number in `digits` digits or more, and the extension. The game
// writes the names with sprintf.
struct FileName
{
    std::string_view prefix;
    std::size_t digits = 0;
    std::string_view extension;
};

inline constexpr FileName kPiece = {"music", 3, ".bgm"};
inline constexpr FileName kBank = {"wave", 4, ".wd"};
inline constexpr FileName kBlock = {"se", 3, ".seb"};
inline constexpr FileName kEffect = {"se", 6, ".sep"};

// The game's files in `folder`, a path in lower case that ends in '/', that have the form of `name`, by their
// numbers. The game's disc library matches paths in any case. The match therefore ignores case. A file whose number
// has other digits than the game's sprintf writes is left out. A further leading zero is one example. The game never
// reads such a file.
std::map<uint32_t, std::string> Files(const disc::GameFiles& game, std::string_view folder, const FileName& name);

// The name of the game's file at `path`, of the form `name`, without its folder and its extension.
std::string Label(const std::string& path, const FileName& name);

// The number of the wave bank that the piece `piece` plays: the big-endian half at 6, after the magic "BGM ". Nothing
// if `piece` doesn't start with the magic or ends before the bank.
std::optional<uint32_t> PieceBank(std::span<const uint8_t> piece);

// The reverbs that the driver can give aux A: the rows of its table t_ReverbModeData (0x8021DBD0 in the American
// main.dol of Final Fantasy Crystal Chronicles). Each row is the SDK's high-quality reverb (AXFX ReverbHi), with its
// settings in whole thousandths of a second and whole hundredths: the pre-delay, the time, the coloration, the damping,
// the mix and the crosstalk. The driver's SetReverb (0x801C2680) divides them to the settings below.
inline constexpr std::array<musyx::ReverbSettings, 8> kReverbRows = {{
    {.coloration = 0.3f, .mix = 1.0f, .time = 1.4f, .damping = 0.7f, .pre_delay = 0.01f},
    {.coloration = 0.3f, .mix = 1.0f, .time = 1.8f, .damping = 0.8f, .pre_delay = 0.02f},
    {.coloration = 0.3f, .mix = 1.0f, .time = 2.4f, .damping = 0.8f, .pre_delay = 0.03f},
    {.coloration = 0.3f, .mix = 1.0f, .time = 2.8f, .damping = 0.8f, .pre_delay = 0.04f},
    {.coloration = 0.5f, .mix = 1.0f, .time = 0.85f, .damping = 0.8f, .pre_delay = 0.015f},
    {.coloration = 0.5f, .mix = 1.0f, .time = 1.5f, .damping = 0.6f, .pre_delay = 0.03f},
    {.coloration = 0.5f, .mix = 1.0f, .time = 2.5f, .damping = 0.4f, .pre_delay = 0.04f},
    {.coloration = 0.5f, .mix = 1.0f, .time = 2.5f, .damping = 0.8f, .pre_delay = 0.04f},
}};

// The reverb that the piece `piece` gives aux A as it starts: the row of kReverbRows that the header's byte 9 names, from
// 1 for the first row. The driver takes the byte's low three bits after it subtracts 1 (0x801CA188). Nothing for a
// byte of 0: aux A then keeps the reverb that it has. Nothing too if `piece` doesn't start with the magic or ends before
// the byte.
std::optional<musyx::ReverbSettings> PieceReverb(std::span<const uint8_t> piece);

} // namespace ntdlib::red
