// SPDX-License-Identifier: MIT

// The search for a module's loop: the plan of the stretch that a conversion or a walk covers, and the place in the
// module that comes back. The header requires no library: a player's walk of a module can use it without the
// conversions.

#pragma once

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>

#include "ntdlib/sequence_export/steps/pass_comparison.h"

namespace ntdlib::sequence_export::steps
{

// The stretch of a module that a conversion or a walk covers. Its units are the rows or the ticks of the caller.
struct ModulePlan
{
    bool loops = false;
    size_t loop_start = 0; // the first row or tick whose place in the module comes back
    size_t loop_end = 0;   // where it comes back
    size_t end = 0;        // the last row or tick
};

// Finds a module's loop. The first row or tick that comes back to an earlier one's place in the module starts the
// loop's second pass. The stretch then goes on until the module has played the loop `loops` times in all. From
// LoopStart::kSecondPass, the loop starts at the module's second pass through it. The module then plays the first pass
// before it. `Place` is a caller's record of a place in the module, such as the order, the row in the pattern and the
// state that decides how the module plays on from it. It's ordered.
template <typename Place>
class LoopSearch
{
public:
    // Searches for a loop that plays `loops` passes, at least 1, from the pass that `start_pass` names.
    LoopSearch(int loops, LoopStart start_pass) : loops_(loops), start_pass_(start_pass)
    {
    }

    // Records `place` as the place of row or tick `at`. When the place has come before, sets the loop of `plan` and
    // returns the last row or tick of the stretch. Otherwise returns none.
    std::optional<size_t> Visit(const Place& place, size_t at, ModulePlan& plan)
    {
        const auto [it, added] = places_.emplace(place, at);
        if (added)
        {
            return std::nullopt;
        }

        const size_t length = at - it->second;
        const size_t skip = start_pass_ == LoopStart::kSecondPass ? length : 0;
        plan.loops = true;
        plan.loop_start = it->second + skip;
        plan.loop_end = at + skip;

        return plan.loop_start + size_t(std::max(loops_, 1)) * length;
    }

private:
    int loops_;
    LoopStart start_pass_;
    std::map<Place, size_t> places_;
};

} // namespace ntdlib::sequence_export::steps
