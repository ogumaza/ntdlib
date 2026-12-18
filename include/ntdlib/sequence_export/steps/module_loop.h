// SPDX-License-Identifier: MIT

// The search for a module's loop: the plan of the stretch that a conversion or a walk covers, and the place in the
// module that comes back. The header requires no library: a player's walk of a module can use it without the
// conversions.

#pragma once

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <span>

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

// Ends the plan of a walk that reported `ticks` ticks, of which the LoopSearch gave `end` as the last (SIZE_MAX when it
// found no loop). A module that ends or is cut off before then ends at its last tick. Sets the plan's end, and returns
// the ticks of the walk up to and including it: 0 for a walk without a tick.
inline size_t FinishWalk(size_t ticks, size_t end, ModulePlan& plan)
{
    if (ticks == 0)
    {
        return 0;
    }

    ticks = std::min(ticks, std::min(end, ticks - 1) + 1);
    plan.end = ticks - 1;

    return ticks;
}

// What a walk of a module found.
struct ModuleWalk
{
    ModulePlan plan;
    size_t ticks = 0;     // the ticks that the walk reported, up to and including the plan's end
    bool cut_off = false; // the module plays on at the cut-off, with no loop found
};

// A walk of a module a tick at a time, on a LoopSearch. The caller counts each tick that its player plays, while the
// walk isn't Done, then finishes the walk once the player stops or the walk is done.
template <typename Place>
class ModuleWalker
{
public:
    // A walk that plays `loops` passes, at least 1, from the pass that `start_pass` names.
    ModuleWalker(int loops, LoopStart start_pass) : search_(loops, start_pass)
    {
    }

    // Whether the walk has passed its end: the tick after the loop's last pass.
    bool Done() const
    {
        return walk_.ticks > end_;
    }

    // Counts the walk's next tick, whose place the caller doesn't compare. Returns the tick's number from the first.
    size_t Count()
    {
        return walk_.ticks++;
    }

    // Counts the walk's next tick, at `place`. The first tick that comes back to an earlier tick's place starts the
    // loop's second pass. Returns the tick's number from the first.
    size_t Count(const Place& place)
    {
        if (end_ == SIZE_MAX)
        {
            if (const std::optional<size_t> last = search_.Visit(place, walk_.ticks, walk_.plan))
            {
                end_ = *last;
            }
        }

        return Count();
    }

    // The walk, once the caller stops counting. With `plays_on`, the module still plays: a walk that found no loop
    // was cut off. A module that ends or is cut off before the loop's last pass ends at its last tick (FinishWalk).
    ModuleWalk Finish(bool plays_on)
    {
        walk_.cut_off = walk_.ticks > 0 && end_ == SIZE_MAX && plays_on;
        walk_.ticks = FinishWalk(walk_.ticks, end_, walk_.plan);

        return walk_;
    }

private:
    LoopSearch<Place> search_;
    ModuleWalk walk_;
    size_t end_ = SIZE_MAX;
};

// The length of a walk's module from the times of its ticks: to the loop's start and a pass through the loop, or to
// the last tick of a module that doesn't come back to the loop within the walk. Such a module ends unless the walk
// was cut off. A walk without a tick gives all zeros.
template <typename Time>
struct WalkLength
{
    Time intro{};
    Time pass{};
    bool ended = false;
    bool cut_off = false;
};

template <typename Time>
WalkLength<Time> LengthOf(const ModulePlan& plan, size_t ticks, bool cut_off, std::span<const Time> times)
{
    if (ticks == 0)
    {
        return {.cut_off = cut_off};
    }

    if (!plan.loops || plan.loop_end > plan.end)
    {
        return {.intro = times[plan.end], .ended = !cut_off, .cut_off = cut_off};
    }

    return {.intro = times[plan.loop_start], .pass = times[plan.loop_end] - times[plan.loop_start], .cut_off = cut_off};
}

} // namespace ntdlib::sequence_export::steps
