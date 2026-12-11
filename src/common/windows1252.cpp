// SPDX-License-Identifier: MIT

// Windows-1252 text decoded to UTF-8 (see windows1252.h).

#include "ntdlib/windows1252.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>

#include "xsflib/utf8.h"

#include "common/percent_escape.h"

namespace ntdlib
{
namespace
{

// Windows-1252's characters at 0x80 to 0x9F, from Microsoft's table of code page 1252. 0 marks the five codes that the
// table leaves undefined: 0x81, 0x8D, 0x8F, 0x90 and 0x9D.
constexpr std::array<uint16_t, 32> kWindows1252 = {
    0x20AC, 0x0000, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, // 0x80
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x0000, 0x017D, 0x0000, // 0x88
    0x0000, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, // 0x90
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x0000, 0x017E, 0x0178, // 0x98
};

} // namespace

std::string DecodeWindows1252(std::span<const uint8_t> text)
{
    std::string out;
    for (const uint8_t byte : text)
    {
        const bool c1 = byte >= 0x80 && byte < 0xA0;
        const uint32_t code = c1 ? kWindows1252[byte - 0x80u] : byte;
        if (c1 && code == 0)
        {
            detail::AppendPercentEscape(out, byte);
        }
        else
        {
            xsflib::AppendUtf8(out, code);
        }
    }

    return out;
}

} // namespace ntdlib
