// SPDX-License-Identifier: MIT

// The steps of a JAudio channel's mixers. A mixer's config names its bus in the high byte, then two steps of 4 bits.
// Each step multiplies the mixer's level by a curve of one of the channel's levels: steps 1 to 3 take the pan, the
// effect send and the surround level, and steps 5 to 7 take what each leaves of 1. Step 0 does nothing. A step of 4 or
// above 7 takes no level: the game's code then keeps the value that the last step before it took. Each engine applies
// its curves and its order of the two steps.

#pragma once

#include <cstdint>

namespace ntdlib::jaudio
{

// The levels that a mixer's steps take, each from 0 to 1.
struct StepLevels
{
    float pan = 0.5f;
    float fxmix = 0.0f;
    float dolby = 0.0f;
};

// The level that a step takes.
enum class StepSource
{
    kKept, // none: the step keeps the value of the last step before it
    kPan,
    kFxmix,
    kDolby,
};

// The level that step `step` takes: steps 1 and 5 the pan, 2 and 6 the effect send, and 3 and 7 the surround level.
constexpr StepSource SourceOf(uint32_t step)
{
    switch (step)
    {
    case 1:
    case 5:
        return StepSource::kPan;
    case 2:
    case 6:
        return StepSource::kFxmix;
    case 3:
    case 7:
        return StepSource::kDolby;
    default:
        return StepSource::kKept;
    }
}

// The value that step `step` takes from `levels`: the level for steps 1 to 3, what it leaves of 1 for steps 5 to 7, and
// `kept` for any other step.
constexpr float StepValue(uint32_t step, const StepLevels& levels, float kept)
{
    switch (step)
    {
    case 1:
        return levels.pan;
    case 2:
        return levels.fxmix;
    case 3:
        return levels.dolby;
    case 5:
        return 1.0f - levels.pan;
    case 6:
        return 1.0f - levels.fxmix;
    case 7:
        return 1.0f - levels.dolby;
    default:
        return kept;
    }
}

} // namespace ntdlib::jaudio
