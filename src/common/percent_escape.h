// SPDX-License-Identifier: MIT

// The form %XX of a byte that a text decoder can't decode, with capital hex digits (windows1252.h and the Shift-JIS
// decoder of disc/encodings.h).

#pragma once

#include <cstdint>
#include <string>

namespace ntdlib::detail
{

// Appends `byte` as %XX.
inline void AppendPercentEscape(std::string& out, uint8_t byte)
{
    static constexpr char kDigits[] = "0123456789ABCDEF";
    out += '%';
    out += kDigits[byte >> 4];
    out += kDigits[byte & 15];
}

} // namespace ntdlib::detail
