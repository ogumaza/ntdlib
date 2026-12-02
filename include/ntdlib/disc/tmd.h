// SPDX-License-Identifier: MIT

// The fields of a Wii title's TMD (title metadata) that the loader of titles and the rippers read (WiiBrew's "Title
// metadata"). A TMD starts with its signature. Its header follows at 0x140. The header gives the title ID of the IOS
// that the title runs on at 0x184 (00000001 0000xxxx) and the title's ID at 0x18C, each a big-endian 64-bit word.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "xsflib/bytes.h"

namespace ntdlib::disc
{

constexpr std::size_t kTmdIosOffset = 0x188; // the low word of the IOS's title ID
constexpr std::size_t kTmdTitleIdOffset = 0x18C;

// The IOS that `tmd` names, as the low word of its title ID (21 for IOS21), or nothing if `tmd` ends before it.
inline std::optional<uint32_t> TmdIos(std::span<const uint8_t> tmd)
{
    if (tmd.size() < kTmdIosOffset + 4)
    {
        return std::nullopt;
    }

    return xsflib::LoadBe32(&tmd[kTmdIosOffset]);
}

// The title's ID that `tmd` gives, or nothing if `tmd` ends before it.
inline std::optional<uint64_t> TmdTitleId(std::span<const uint8_t> tmd)
{
    if (tmd.size() < kTmdTitleIdOffset + 8)
    {
        return std::nullopt;
    }

    return xsflib::LoadBe64(&tmd[kTmdTitleIdOffset]);
}

} // namespace ntdlib::disc
