// SPDX-License-Identifier: MIT

// The Shift-JIS text of GameCube and Wii discs (see encodings.h).

#include "disc/encodings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "xsflib/utf8.h"

#include "common/percent_escape.h"
#include "disc/cp932.h"

namespace ntdlib::disc::detail
{
namespace
{

using ntdlib::detail::AppendPercentEscape;

// The character of the double-byte code `lead`, `trail` in code page 932, or 0 if there's none. `lead` is 0x81 to 0x9F,
// or 0xE0 to 0xFC.
uint16_t Cp932(uint8_t lead, uint8_t trail)
{
    if (trail < 0x40 || trail == 0x7F || trail > 0xFC)
    {
        return 0;
    }

    const size_t index = size_t{lead - (lead < 0xA0 ? 0x81u : 0xC1u)} * 188 + trail - (trail < 0x80 ? 0x40u : 0x41u);

    return index < kCp932.size() ? kCp932[index] : 0;
}

} // namespace

std::string DecodeShiftJis(std::span<const uint8_t> text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); ++i)
    {
        const uint8_t byte = text[i];
        if (byte < 0x80)
        {
            out += static_cast<char>(byte);
            continue;
        }
        if (byte >= 0xA1 && byte <= 0xDF)
        {
            xsflib::AppendUtf8(out, 0xFF61 + (byte - 0xA1u));
            continue;
        }

        const bool lead = (byte >= 0x81 && byte <= 0x9F) || (byte >= 0xE0 && byte <= 0xFC);
        if (!lead || i + 1 == text.size())
        {
            AppendPercentEscape(out, byte);
            continue;
        }

        // For a code that the table doesn't contain, an ASCII second byte decodes as itself.
        const uint8_t trail = text[i + 1];
        if (const uint16_t code = Cp932(byte, trail))
        {
            xsflib::AppendUtf8(out, code);
            ++i;
        }
        else
        {
            AppendPercentEscape(out, byte);
            if (trail >= 0x80)
            {
                AppendPercentEscape(out, trail);
                ++i;
            }
        }
    }

    return out;
}

} // namespace ntdlib::disc::detail
