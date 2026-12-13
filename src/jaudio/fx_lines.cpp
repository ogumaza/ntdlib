// SPDX-License-Identifier: MIT

#include "ntdlib/jaudio/fx_lines.h"

#include <algorithm>

namespace ntdlib::jaudio
{

FxLine ReadFxLine(const xsflib::Reader& r, std::size_t at, uint32_t max_subframes, std::span<const uint16_t> buses)
{
    FxLine line;
    line.flags = r.U8(at);
    line.subframes = static_cast<uint16_t>(std::min(r.U32(at + 0xc), max_subframes));
    for (std::size_t send = 0; send < line.buses.size(); send++)
    {
        const uint16_t index = r.U16(at + 2 + 4 * send);
        if (index >= buses.size())
        {
            throw xsflib::FormatError("an FX line sends to a bus past the end of the table of buses");
        }
        line.buses[send] = buses[index];
        line.levels[send] = r.U16(at + 4 + 4 * send);
    }
    for (std::size_t i = 0; i < line.filter.size(); i++)
    {
        line.filter[i] = r.S16(at + 0x10 + 2 * i);
    }

    return line;
}

} // namespace ntdlib::jaudio
