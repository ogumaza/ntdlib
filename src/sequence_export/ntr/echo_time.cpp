// SPDX-License-Identifier: MIT

#include "ntdlib/sequence_export/ntr/echo_time.h"

#include "ntdlib/sequence_export/steps/reverb_times.h"

namespace ntdlib::sequence_export::ntr
{

std::optional<double> EchoTime(const ntdlib::ntr::Reverb& reverb)
{
    const std::optional<ntdlib::ntr::ReverbEcho> echo = ntdlib::ntr::EchoOf(reverb);
    if (!echo)
    {
        return std::nullopt;
    }

    return steps::EchoReverbTime(echo->delay, echo->gain);
}

} // namespace ntdlib::sequence_export::ntr
