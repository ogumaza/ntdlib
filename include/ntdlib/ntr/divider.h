// SPDX-License-Identifier: MIT

// The ARM9's division unit (DIVCNT, DIV_NUMER and DIV_DENOM): the result and the remainder that it gives in each mode.

#pragma once

#include <cstdint>
#include <limits>

namespace ntdlib::ntr
{

// The result and the remainder, as the unit's 64-bit registers contain them.
struct DivisionResult
{
    int64_t result = 0;
    int64_t remainder = 0;
};

// Returns the unit's result for DIVCNT's `mode`: 32 bits by 32 (0), 64 by 32 (1 and 3) or 64 by 64 (2). The mode picks
// the low words of `numerator` and `denominator` that the unit reads. A denominator of 0 gives the numerator as the
// remainder and -1 or 1 as the result, with the high word of the result inverted in mode 0. The most negative
// numerator divided by -1 gives itself.
inline DivisionResult Divide(int64_t numerator, int64_t denominator, uint32_t mode)
{
    numerator = mode == 0 ? static_cast<int32_t>(numerator) : numerator;
    denominator = mode == 2 ? denominator : static_cast<int32_t>(denominator);

    DivisionResult d;
    if (denominator == 0)
    {
        d.remainder = numerator;
        d.result = numerator >= 0 ? -1 : 1;
        if (mode == 0)
        {
            d.result = static_cast<int64_t>(static_cast<uint64_t>(d.result) ^ 0xFFFFFFFF00000000);
        }
    }
    else if (numerator == std::numeric_limits<int64_t>::min() && denominator == -1)
    {
        d.result = numerator;
    }
    else
    {
        d.result = numerator / denominator;
        d.remainder = numerator % denominator;
    }

    return d;
}

} // namespace ntdlib::ntr
