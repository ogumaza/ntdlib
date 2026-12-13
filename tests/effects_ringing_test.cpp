// SPDX-License-Identifier: MIT

// Checks RingCounter: no ring before the first frame with sound, a second of frames after the last one, the longest
// delay of a bus on top, and a snapshot's count.

#include "ntdlib/effects_ringing.h"

#include <cstdint>

#include "xsflib/testing/check.h"

namespace
{

using ntdlib::RingCounter;
using xsflib::testing::Check;

// Counts `frames` frames with sound or without.
void Run(RingCounter& counter, bool sounding, uint64_t frames)
{
    for (uint64_t i = 0; i < frames; i++)
    {
        counter.Update(sounding);
    }
}

void TestNeverSounded()
{
    RingCounter counter(4);
    Check(!counter.Ringing(), "no ring before any sound");
    Run(counter, false, 10);
    Check(!counter.Ringing() && counter.QuietFrames() == RingCounter::kNeverSounded,
          "quiet frames before any sound start no count");
}

void TestSecond()
{
    // A second of 4 frames: the frame with sound and the 3 quiet frames after it ring, and the 4th quiet frame doesn't.
    RingCounter counter(4);
    Run(counter, true, 1);
    Check(counter.Ringing() && counter.QuietFrames() == 0, "the frame with sound rings");
    Run(counter, false, 3);
    Check(counter.Ringing() && counter.QuietFrames() == 3, "3 quiet frames still ring");
    Run(counter, false, 1);
    Check(!counter.Ringing(), "a second of quiet frames ends the ring");
    Run(counter, true, 1);
    Check(counter.Ringing() && counter.QuietFrames() == 0, "a frame with sound starts the count again");
}

void TestDelay()
{
    // The longest delay of a bus adds its frames to the second.
    RingCounter counter(4);
    Run(counter, true, 1);
    Run(counter, false, 5);
    Check(!counter.Ringing(), "without a delay, 5 quiet frames end the ring");
    Check(counter.Ringing(2), "a delay of 2 frames rings for 5 quiet frames");
    Check(!counter.Ringing(1), "a delay of 1 frame doesn't");
}

void TestSnapshot()
{
    RingCounter counter(4);
    Run(counter, true, 1);
    Run(counter, false, 2);
    const uint64_t saved = counter.QuietFrames();
    Run(counter, false, 5);
    counter.Restore(saved);
    Check(counter.Ringing() && counter.QuietFrames() == 2, "a snapshot's count comes back");
    counter.Restore(RingCounter::kNeverSounded);
    Check(!counter.Ringing(), "a snapshot from before any sound doesn't ring");
}

} // namespace

int main()
{
    TestNeverSounded();
    TestSecond();
    TestDelay();
    TestSnapshot();

    return xsflib::testing::Summary("effects_ringing");
}
