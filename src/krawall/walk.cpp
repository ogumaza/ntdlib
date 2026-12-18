// SPDX-License-Identifier: MIT

#include "ntdlib/krawall/walk.h"

#include <cstddef>
#include <cstdint>
#include <functional>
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
    ntdlib::sequence_export::steps::ModuleWalker<std::tuple<int, int, uint32_t, int, int>> walker(
        options.loops, options.second_pass ? LoopStart::kSecondPass : LoopStart::kFirstPass);
    const auto tick = [&](uint64_t time)
    {
        if (walker.Done())
        {
            return;
        }

        // The first row that comes back to an earlier row's place starts the loop's second pass.
        const size_t number = player.TickInRow() == 0
                                  ? walker.Count(std::make_tuple(player.RowOrder(), player.RowNumber(),
                                                                 player.LoopState(), player.Speed(), player.Tempo()))
                                  : walker.Count();
        on_tick(time, number);
    };
    player.OnTick(tick);

    while (player.Playing() && !walker.Done() && player.Elapsed() < options.most_samples)
    {
        player.Frame();
    }

    player.OnTick(nullptr);

    // A piece that stops ends where it stops, and one that neither stops nor loops is cut off.
    return walker.Finish(player.Playing());
}

PieceLength MeasurePiece(Player& player, uint64_t most_samples)
{
    std::vector<uint64_t> times;
    const auto record = [&](uint64_t time, size_t /*tick*/)
    {
        times.push_back(time);
    };
    const PieceWalk walk = WalkPiece(player, {.most_samples = most_samples}, record);

    const auto found = ntdlib::sequence_export::steps::LengthOf<uint64_t>(walk.plan, walk.ticks, walk.cut_off, times);

    return {.intro = found.intro, .pass = found.pass, .stopped = found.ended, .cut_off = found.cut_off};
}

} // namespace ntdlib::krawall
