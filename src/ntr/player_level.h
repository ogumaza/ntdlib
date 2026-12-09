// SPDX-License-Identifier: MIT

// The driver command that sets the level of a player. The start of an archive sequence (archive_player.cpp) and the
// game profiles (game_profiles.cpp) use it. Only those files include this header.

#pragma once

#include <cstdint>

#include "ntdlib/ntr/snd/driver.h"

namespace ntdlib::ntr::detail
{

// The command that sets the level of `player` to `level`, in 0.1 dB: the player's parameter at 0x06, 2 bytes.
inline snd::Command PlayerLevelCommand(int32_t level, int player = 0)
{
    return {.id = snd::CommandId::kPlayerParameter,
            .args = {static_cast<uint32_t>(player), snd::kPlayerFaderOffset, static_cast<uint32_t>(level), 2}};
}

} // namespace ntdlib::ntr::detail
