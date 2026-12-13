// SPDX-License-Identifier: MIT

// Tests the skips of a rip (ntdlib/rip/skip.h) on a made-up archive: the jobs whose data is missing (SkipIncomplete),
// with their lines word for word, and the jobs at a volume of 0 (SkipMuted). The lines are progress, and --quiet
// silences them. No game data needed.

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "xsflib/cli/streams.h"
#include "xsflib/testing/capture.h"
#include "xsflib/testing/check.h"
#include "xsflib/testing/temp_folder.h"

#include "ntdlib/rip/skip.h"

using xsflib::testing::Check;

namespace
{

// The sounds of an archive, as the skips read them.
struct Sound
{
    std::string name;
    uint8_t volume = 127;
};

struct Archive
{
    std::vector<Sound> sounds;

    const std::vector<Sound>& Sounds() const
    {
        return sounds;
    }
};

struct Job
{
    std::string label;
    std::vector<uint32_t> sounds;
};

const auto kSoundsOfJob = [](const Job& job)
{
    return job.sounds;
};

// The labels of `jobs`, in their order.
std::vector<std::string> LabelsOf(const std::vector<Job>& jobs)
{
    std::vector<std::string> labels;
    for (const Job& job : jobs)
    {
        labels.push_back(job.label);
    }

    return labels;
}

// A job with missing data is taken out with a line that names what is missing: at most three items for a sound, then
// ", ...". A piece names each sound whose data is missing. A sound past the archive's end has no name to give.
void TestSkipIncomplete()
{
    const Archive archive{{{"SEQ_A"}, {"SEQ_B"}, {"SEQ_C"}}};
    const std::map<uint32_t, std::vector<std::string>> missing = {
        {1, {"bank 2"}}, {2, {"bank 3", "wave archive 4", "wave archive 5", "wave archive 6"}}, {7, {"sequence 7"}}};
    const auto missing_of = [&missing](uint32_t sound)
    {
        const auto found = missing.find(sound);

        return found == missing.end() ? std::vector<std::string>() : found->second;
    };
    std::vector<Job> jobs = {{"whole", {0}}, {"one", {1}}, {"many", {2}}, {"piece", {0, 1, 2}}, {"outside", {0, 7}}};
    std::size_t skipped = 0;
    const auto skip = [&]
    {
        skipped = ntdlib::rip::SkipIncomplete(jobs, archive, kSoundsOfJob, missing_of);

        return 0;
    };

    const xsflib::testing::TempFolder folder("ntdlib_rip_skip_test");
    const xsflib::testing::Printed printed = xsflib::testing::Capture(folder.Path(), skip);

    Check(skipped == 4, "every job with missing data is taken out");
    Check(LabelsOf(jobs) == std::vector<std::string>{"whole"}, "the job whose data is all there stays");
    Check(printed.err ==
              "skipped one: not in this archive: bank 2\n"
              "skipped many: not in this archive: bank 3, wave archive 4, wave archive 5, ...\n"
              "skipped piece: not in this archive: SEQ_B (bank 2); SEQ_C (bank 3, wave archive 4, wave "
              "archive 5, ...)\n"
              "skipped outside: not in this archive: sequence 7\n",
          "the lines of the skipped jobs: " + printed.err);
    Check(printed.out.empty(), "nothing on stdout");
}

// A job whose sounds are all at a volume of 0 is taken out with a line. A piece with one sound above 0 stays.
void TestSkipMuted()
{
    const Archive archive{{{"SEQ_A", 0}, {"SEQ_B", 0}, {"SEQ_C", 1}}};
    std::vector<Job> jobs = {{"muted", {0}}, {"both muted", {0, 1}}, {"heard", {2}}, {"partly heard", {1, 2}}};
    std::size_t skipped = 0;
    const auto skip = [&]
    {
        skipped = ntdlib::rip::SkipMuted(jobs, archive, kSoundsOfJob);

        return 0;
    };

    const xsflib::testing::TempFolder folder("ntdlib_rip_skip_test");
    const xsflib::testing::Printed printed = xsflib::testing::Capture(folder.Path(), skip);

    Check(skipped == 2, "the jobs at volume 0 are taken out");
    Check(LabelsOf(jobs) == std::vector<std::string>{"heard", "partly heard"}, "the jobs with a sound above 0 stay");
    Check(printed.err ==
              "skipped muted: it makes no sound (volume 0)\n"
              "skipped both muted: it makes no sound (volume 0)\n",
          "the lines of the muted jobs: " + printed.err);
}

// The lines of the skips are progress lines: with --quiet (xsflib::cli::SetQuiet), the jobs are still taken out, and
// nothing prints.
void TestSkipsQuiet()
{
    const Archive archive{{{"SEQ_A", 0}, {"SEQ_B"}}};
    std::vector<Job> jobs = {{"muted", {0}}, {"missing", {1}}, {"piece", {0, 1}}};
    const auto missing_of = [](uint32_t sound)
    {
        return sound == 1 ? std::vector<std::string>{"bank 2"} : std::vector<std::string>();
    };
    std::size_t skipped = 0;
    const auto skip = [&]
    {
        xsflib::cli::SetQuiet(true);
        skipped = ntdlib::rip::SkipMuted(jobs, archive, kSoundsOfJob);
        skipped += ntdlib::rip::SkipIncomplete(jobs, archive, kSoundsOfJob, missing_of);
        xsflib::cli::SetQuiet(false);

        return 0;
    };

    const xsflib::testing::TempFolder folder("ntdlib_rip_skip_test");
    const xsflib::testing::Printed printed = xsflib::testing::Capture(folder.Path(), skip);

    Check(skipped == 3 && jobs.empty(), "the skips take the jobs out with --quiet too");
    Check(printed.err.empty() && printed.out.empty(), "--quiet silences the lines of the skips: " + printed.err);
}

} // namespace

int main()
{
    const auto tests = []
    {
        TestSkipIncomplete();
        TestSkipMuted();
        TestSkipsQuiet();
    };

    return xsflib::testing::RunTest("rip_skip", tests);
}
