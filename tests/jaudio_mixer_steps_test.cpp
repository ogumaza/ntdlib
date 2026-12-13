// SPDX-License-Identifier: MIT

// Checks the decode of a JAudio mixer's steps against the table in mixer_steps.h: the level that each step takes and
// the value that it gives.

#include <cstdint>

#include "xsflib/testing/check.h"

#include "ntdlib/jaudio/mixer_steps.h"

namespace
{

using ntdlib::jaudio::SourceOf;
using ntdlib::jaudio::StepLevels;
using ntdlib::jaudio::StepSource;
using ntdlib::jaudio::StepValue;
using xsflib::testing::Check;

void TestSources()
{
    Check(SourceOf(1) == StepSource::kPan && SourceOf(5) == StepSource::kPan, "steps 1 and 5 take the pan");
    Check(SourceOf(2) == StepSource::kFxmix && SourceOf(6) == StepSource::kFxmix, "steps 2 and 6 take the effect send");
    Check(SourceOf(3) == StepSource::kDolby && SourceOf(7) == StepSource::kDolby,
          "steps 3 and 7 take the surround level");
    Check(SourceOf(0) == StepSource::kKept && SourceOf(4) == StepSource::kKept && SourceOf(8) == StepSource::kKept &&
              SourceOf(15) == StepSource::kKept,
          "steps 0, 4 and 8 to 15 take no level");
}

void TestValues()
{
    // Levels whose rests are exact in single precision.
    const StepLevels levels{0.25f, 0.5f, 0.75f};
    const float kept = 0.125f;
    Check(StepValue(1, levels, kept) == 0.25f && StepValue(2, levels, kept) == 0.5f &&
              StepValue(3, levels, kept) == 0.75f,
          "steps 1 to 3 give the levels");
    Check(StepValue(5, levels, kept) == 0.75f && StepValue(6, levels, kept) == 0.5f &&
              StepValue(7, levels, kept) == 0.25f,
          "steps 5 to 7 give what each level leaves of 1");
    Check(
        StepValue(0, levels, kept) == kept && StepValue(4, levels, kept) == kept && StepValue(9, levels, kept) == kept,
        "a step that takes no level keeps the value");
}

} // namespace

int main()
{
    TestSources();
    TestValues();

    return xsflib::testing::Summary("jaudio_mixer_steps");
}
