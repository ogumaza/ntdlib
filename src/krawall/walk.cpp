// SPDX-License-Identifier: MIT

#include "ntdlib/krawall/walk.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <tuple>
#include <vector>

#include "ntdlib/krawall/player.h"
#include "ntdlib/sequence_export/steps/module_loop.h"

namespace ntdlib::krawall
{

PieceWalk WalkPiece(Player& player, const WalkOptions& options,
                    const std::function<void(uint64_t time, size_t tick)>& on_tick)
{
    using ntdlib::sequence_export::steps::LoopStart;
    PieceWalk walk;
    ntdlib::sequence_export::steps::LoopSearch<std::tuple<int, int, uint32_t, int, int>> search(
        options.loops, options.second_pass ? LoopStart::kSecondPass : LoopStart::kFirstPass);
    size_t end = SIZE_MAX;
    const auto tick = [&](uint64_t time)
    {
        if (walk.ticks > end)
        {
            return;
        }

        // The first row that comes back to an earlier row's place starts the loop's second pass.
        if (player.TickInRow() == 0 && end == SIZE_MAX)
        {
            const auto key = std::make_tuple(player.RowOrder(), player.RowNumber(), player.LoopState(), player.Speed(),
                                             player.Tempo());
            if (const std::optional<size_t> last = search.Visit(key, walk.ticks, walk.plan))
            {
                end = *last;
            }
        }

        on_tick(time, walk.ticks);
        walk.ticks++;
    };
    player.OnTick(tick);

    while (player.Playing() && walk.ticks <= end && player.Elapsed() < options.most_samples)
    {
        player.Frame();
    }

    player.OnTick(nullptr);
    if (walk.ticks == 0)
    {
        return walk;
    }

    // A piece that stops ends where it stops, and one that neither stops nor loops is cut off.
    if (end == SIZE_MAX)
    {
        end = walk.ticks - 1;
        walk.cut_off = player.Playing();
    }

    walk.ticks = std::min(walk.ticks, end + 1);
    walk.plan.end = walk.ticks - 1;

    return walk;
}

PieceLength MeasurePiece(Player& player, uint64_t most_samples)
{
    std::vector<uint64_t> times;
    const auto record = [&](uint64_t time, size_t /*tick*/)
    {
        times.push_back(time);
    };
    const PieceWalk walk = WalkPiece(player, {.most_samples = most_samples}, record);

    PieceLength length;
    length.cut_off = walk.cut_off;
    if (walk.ticks == 0)
    {
        return length;
    }

    if (!walk.plan.loops || walk.plan.loop_end > walk.plan.end)
    {
        length.stopped = !walk.cut_off;
        length.intro = times[walk.plan.end];
        return length;
    }

    length.intro = times[walk.plan.loop_start];
    length.pass = times[walk.plan.loop_end] - times[walk.plan.loop_start];

    return length;
}

} // namespace ntdlib::krawall
