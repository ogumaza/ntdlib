// SPDX-License-Identifier: MIT

#include "ntdlib/amaze/walk.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "ntdlib/amaze/run.h"
#include "ntdlib/sequence_export/steps/module_loop.h"

namespace ntdlib::amaze
{

PieceWalk WalkPiece(Run& run, const WalkOptions& options,
                    const std::function<void(const Tick& tick, double time, std::size_t number)>& on_tick)
{
    using ntdlib::sequence_export::steps::LoopStart;
    ntdlib::sequence_export::steps::ModuleWalker<Place> walker(
        options.loops, options.second_pass ? LoopStart::kSecondPass : LoopStart::kFirstPass);
    double time = 0;
    while (!walker.Done())
    {
        const std::optional<Tick> tick = run.Next(options.most_sound_works);
        if (!tick)
        {
            break;
        }

        on_tick(*tick, time, walker.Count(tick->place));
        time += static_cast<double>(kTickUnits) / std::max<uint8_t>(tick->place.tempo, 1);
    }

    // A piece that ends ends at its last tick, and one that neither ends nor loops is cut off.
    return walker.Finish(run.CutOff());
}

PieceLength MeasurePiece(Run& run, uint64_t most_sound_works)
{
    std::vector<double> times;
    std::optional<uint64_t> first;
    const auto record = [&](const Tick& tick, double time, std::size_t /*number*/)
    {
        first = first.value_or(tick.sound_work);
        times.push_back(time);
    };
    const PieceWalk walk = WalkPiece(run, {.most_sound_works = most_sound_works}, record);

    const auto found = ntdlib::sequence_export::steps::LengthOf<double>(walk.plan, walk.ticks, walk.cut_off, times);

    return {.first_sound_work = first.value_or(0),
            .intro = found.intro,
            .pass = found.pass,
            .ended = found.ended,
            .cut_off = found.cut_off};
}

} // namespace ntdlib::amaze
