// SPDX-License-Identifier: MIT

#include "ntdlib/flipper/audio_interface.h"

#include <cmath>
#include <cstdint>
#include <optional>

namespace ntdlib::flipper
{

uint32_t AudioInterface::Read(uint32_t offset, uint64_t now)
{
    switch (offset)
    {
    case kControlRegister:
        return control_;

    case kVolumeRegister:
        return volume_;

    case kSampleCounter:
        AdvanceSampleCounter(now);
        return samples_;

    case kInterruptTiming:
        return interrupt_timing_;

    default:
        return 0;
    }
}

std::optional<bool> AudioInterface::Write(uint32_t offset, uint32_t value, uint64_t now)
{
    switch (offset)
    {
    case kControlRegister:
        {
            AdvanceSampleCounter(now);
            const uint32_t old = control_;
            control_ = (control_ & kInterrupt & ~value) | (value & ~(kInterrupt | kResetCounter));
            if (value & kResetCounter)
            {
                samples_ = 0;
            }

            if ((control_ & kPlay) && (!(old & kPlay) || ((control_ ^ old) & kRate48k)))
            {
                const bool rate_48k = (control_ & kRate48k) != 0;
                period_ = options_->clock * (rate_48k ? options_->multiplier_48k : options_->multiplier_32k) /
                          (rate_48k ? options_->divisor_48k : options_->divisor_32k);
                next_count_ = static_cast<double>(now) + period_;
            }

            return (value & kDmaRate32k) != 0;
        }

    case kVolumeRegister:
        volume_ = value;
        break;

    case kSampleCounter:
        AdvanceSampleCounter(now);
        samples_ = value & kCounterMask;
        break;

    case kInterruptTiming:
        interrupt_timing_ = value;
        break;

    default:
        break;
    }

    return std::nullopt;
}

void AudioInterface::AdvanceSampleCounter(uint64_t now)
{
    const auto cycle = static_cast<double>(now);
    if (!(control_ & kPlay) || cycle < next_count_)
    {
        return;
    }

    const double counts = std::floor((cycle - next_count_) / period_) + 1.0;
    samples_ = (samples_ + static_cast<uint32_t>(counts)) & kCounterMask;
    next_count_ += counts * period_;
}

} // namespace ntdlib::flipper
