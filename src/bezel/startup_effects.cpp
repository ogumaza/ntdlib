// SPDX-License-Identifier: MIT

#include "ntdlib/bezel/startup_effects.h"

#include <algorithm>
#include <array>
#include <functional>
#include <string_view>

namespace ntdlib::bezel
{

namespace
{

constexpr std::array<std::string_view, 3> kMoveIt = {"Delay_Waltz", "I3DL2_Waltz", "Limiter_Waltz"};
constexpr std::string_view kDefaultReverb = "I3DL2_Default";

} // namespace

std::array<std::string_view, 3> StartupPresets(const std::function<bool(std::string_view)>& has)
{
    if (std::ranges::all_of(kMoveIt, has))
    {
        return kMoveIt;
    }

    if (has(kDefaultReverb))
    {
        return {kDefaultReverb, {}, {}};
    }

    return {};
}

} // namespace ntdlib::bezel
