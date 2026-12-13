// SPDX-License-Identifier: MIT

// The settings of the four FX lines of the JAudio DSP program. Jac, JAudio1 and JAudio2 share them. A line delays the
// effect sends of the voices and passes them through a filter. The filter output feeds back into the line and goes to
// two buses of the mix.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "xsflib/binary.h"

namespace ntdlib::jaudio
{

inline constexpr std::size_t kFxLines = 4;

// An FX line's settings as a game hands them to JASDsp::setFXLine (its FxlineConfig_), with the buses' numbers looked
// up in JASDsp's table of buses.
struct FxLine
{
    // The longest delay: the games give each line a buffer of 0x5000 bytes.
    static constexpr uint16_t kMaxSubframes = 128;

    uint16_t flags = 0;     // 0 for an FX line that's off. Bit 0 filters the delayed sends, bit 1 the line's output
    uint16_t subframes = 0; // the delay's length in sub-frames of 80 samples
    std::array<uint16_t, 2> buses{};  // the DSP's addresses of the two buses that the line feeds
    std::array<uint16_t, 2> levels{}; // the line's level into each, 0x8000 for 1
    std::array<int16_t, 8> filter{};  // the filter's 8 coefficients, 0x8000 for 1

    bool operator==(const FxLine&) const = default;
};

using FxLines = std::array<FxLine, kFxLines>;

// The DSP's addresses of the buses: the left and the right output, the inputs of FX lines 0 to 3, and the left bus of
// the surround.
inline constexpr uint16_t kLeftBus = 0x0d00;
inline constexpr uint16_t kRightBus = 0x0d60;
inline constexpr std::array<uint16_t, kFxLines> kFxLineBuses = {0x0dc0, 0x0e20, 0x0e80, 0x0ee0};
inline constexpr uint16_t kSurroundBus = 0x0f40;

// JASDsp's table of buses (0x944b96 in the main of Pikmin 2's Switch release). An FxlineConfig_ names each of a line's
// two buses by an index into it.
inline constexpr std::array<uint16_t, 12> kFxLineSends = {
    kLeftBus, kRightBus,    kFxLineBuses[0], kFxLineBuses[1], kFxLineBuses[2], kFxLineBuses[3],
    0x0ca0,   kSurroundBus, 0x0fa0,          0x0b00,          0x09a0,          0x0000};

// The size of an FxlineConfig_ in a game's data.
inline constexpr std::size_t kFxLineBytes = 0x20;

// Reads an FxlineConfig_ at `at`: the flags, the indexes and levels of the two sends, the length of the delay and the
// filter. `buses` is the game's table of buses: the main of Pikmin's Switch release keeps another one (Jac's), at
// 0x5bfa40 in version 1.0.0. A delay over `max_subframes` becomes that long. Throws FormatError for a send past the end
// of `buses`.
FxLine ReadFxLine(const xsflib::Reader& r, std::size_t at, uint32_t max_subframes,
                  std::span<const uint16_t> buses = kFxLineSends);

} // namespace ntdlib::jaudio
