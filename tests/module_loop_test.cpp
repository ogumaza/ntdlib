// SPDX-License-Identifier: MIT

// Tests of the search for a module's loop and the walk on it (ntdlib/sequence_export/steps/module_loop.h), on made-up
// places. The expected plans, counts and lengths are worked out by hand from the header's rules.

#include "ntdlib/sequence_export/steps/module_loop.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include "xsflib/testing/check.h"

namespace
{

namespace steps = ntdlib::sequence_export::steps;
using steps::LoopStart;
using xsflib::testing::Check;

// Walks the places `places`, one a tick, until the walk is done or the places run out, as a player's walk does.
// Returns the walk, finished with `plays_on`.
steps::ModuleWalk Walk(const std::vector<int>& places, int loops, LoopStart start, bool plays_on)
{
    steps::ModuleWalker<int> walker(loops, start);
    for (std::size_t i = 0; i < places.size() && !walker.Done(); i++)
    {
        Check(walker.Count(places[i]) == i, "each tick's number counts from the first");
    }

    return walker.Finish(plays_on);
}

// Places 0, 1, 2, then 1, 2 again: the loop is ticks 1 to 3.
void TestWalkerFindsTheLoop()
{
    const std::vector<int> places = {0, 1, 2, 1, 2, 1, 2, 1, 2, 1};

    const steps::ModuleWalk once = Walk(places, 1, LoopStart::kFirstPass, false);
    const steps::ModuleWalk twice = Walk(places, 2, LoopStart::kFirstPass, false);
    const steps::ModuleWalk second = Walk(places, 1, LoopStart::kSecondPass, false);

    Check(once.plan.loops && once.plan.loop_start == 1 && once.plan.loop_end == 3 && once.plan.end == 3 &&
              once.ticks == 4 && !once.cut_off,
          "one pass ends at the tick that comes back");
    Check(twice.plan.loop_start == 1 && twice.plan.end == 5 && twice.ticks == 6, "two passes end two passes on");
    Check(second.plan.loop_start == 3 && second.plan.loop_end == 5 && second.plan.end == 5 && second.ticks == 6,
          "the second pass starts one pass later");
}

// A walk that runs out of ticks before its loop ends at its last tick. It is cut off only when the module plays on and
// no loop was found.
void TestWalkerEndsAndCutOff()
{
    const steps::ModuleWalk ended = Walk({0, 1, 2}, 1, LoopStart::kFirstPass, false);
    const steps::ModuleWalk cut_off = Walk({0, 1, 2}, 1, LoopStart::kFirstPass, true);
    const steps::ModuleWalk short_loop = Walk({0, 1, 0}, 3, LoopStart::kFirstPass, true);
    const steps::ModuleWalk empty = Walk({}, 1, LoopStart::kFirstPass, true);

    steps::ModuleWalker<int> unplaced(1, LoopStart::kFirstPass);
    unplaced.Count();
    unplaced.Count(5);
    unplaced.Count();
    const steps::ModuleWalk counted = unplaced.Finish(false);

    Check(!ended.plan.loops && ended.plan.end == 2 && ended.ticks == 3 && !ended.cut_off, "a module that ends");
    Check(cut_off.ticks == 3 && cut_off.cut_off, "a module that plays on without a loop is cut off");
    Check(short_loop.plan.loops && short_loop.plan.end == 2 && short_loop.ticks == 3 && !short_loop.cut_off,
          "a module that stops in its loop ends at its last tick, and a found loop isn't cut off");
    Check(empty.ticks == 0 && !empty.cut_off && empty.plan.end == 0, "a walk without a tick");
    Check(counted.ticks == 3 && !counted.plan.loops, "a tick without a place counts, and finds no loop");
}

// FinishWalk keeps the ticks up to the search's end, or all of them when the walk stopped first.
void TestFinishWalk()
{
    steps::ModulePlan cut;
    steps::ModulePlan all;
    steps::ModulePlan none;
    steps::ModulePlan no_loop;

    const std::size_t cut_ticks = steps::FinishWalk(8, 5, cut);
    const std::size_t all_ticks = steps::FinishWalk(4, 5, all);
    const std::size_t no_ticks = steps::FinishWalk(0, SIZE_MAX, none);
    const std::size_t no_loop_ticks = steps::FinishWalk(7, SIZE_MAX, no_loop);

    Check(cut_ticks == 6 && cut.end == 5, "a walk past the search's end ends there");
    Check(all_ticks == 4 && all.end == 3, "a walk that stopped first ends at its last tick");
    Check(no_ticks == 0 && none.end == 0, "a walk without a tick");
    Check(no_loop_ticks == 7 && no_loop.end == 6, "a walk without a loop ends at its last tick");
}

// LengthOf: the loop's start and pass from the ticks' times, or the last tick of a module that doesn't come back.
void TestLengthOf()
{
    const std::vector<uint64_t> times = {0, 10, 25, 40, 55};
    const steps::ModulePlan loop = {.loops = true, .loop_start = 1, .loop_end = 3, .end = 3};
    const steps::ModulePlan past = {.loops = true, .loop_start = 1, .loop_end = 5, .end = 4};
    const steps::ModulePlan ends = {.end = 4};

    const auto looped = steps::LengthOf<uint64_t>(loop, 4, false, times);
    const auto stopped = steps::LengthOf<uint64_t>(past, 5, false, times);
    const auto cut_off = steps::LengthOf<uint64_t>(ends, 5, true, times);
    const auto empty = steps::LengthOf<uint64_t>({}, 0, true, {});

    Check(looped.intro == 10 && looped.pass == 30 && !looped.ended && !looped.cut_off, "a loop's start and pass");
    Check(stopped.intro == 55 && stopped.pass == 0 && stopped.ended,
          "a module that stops before the loop comes back ends at its last tick");
    Check(cut_off.intro == 55 && !cut_off.ended && cut_off.cut_off, "a cut-off module doesn't end");
    Check(empty.intro == 0 && empty.pass == 0 && !empty.ended && empty.cut_off, "a walk without a tick");
}

} // namespace

int main()
{
    TestWalkerFindsTheLoop();
    TestWalkerEndsAndCutOff();
    TestFinishWalk();
    TestLengthOf();

    return xsflib::testing::Summary("module loop");
}
