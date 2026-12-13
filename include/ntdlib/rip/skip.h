// SPDX-License-Identifier: MIT

// The sounds that a rip of a sound archive leaves out, and why: the sounds whose data isn't all in the archive
// (SkipIncomplete, xsflib's kDataMissing), and the sounds at a volume of 0 (SkipMuted, xsflib's kNoSound). A rip counts
// each cause for the last line of the rip (xsflib::cli::SkippedText). The archive is a sar::SoundArchive or an
// rsar::SoundArchive. A job is a rip's job of one sound, or of a piece of several sounds, with a `label`.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "xsflib/cli/streams.h"

namespace ntdlib::rip
{

// The most items of missing data that the line of a skipped sound names. ", ..." follows when there are more.
inline constexpr std::size_t kMissingItemsShown = 3;

// Takes out of `jobs` the jobs whose sounds' data isn't all in `archive`. Such a job would play with missing
// instruments or channels. `sounds(job)` gives the indices of a job's sounds in `archive`. `missing(sound)` gives the
// data of sound `sound` that the archive doesn't contain, such as rsar::MissingData, and is empty when nothing is
// missing. Each job taken out gets a progress line (xsflib::cli::Progress()): "skipped LABEL: not in this archive: "
// and what is missing, at most kMissingItemsShown items for each sound. A job of several sounds, such as a piece, names
// each sound whose data is missing, with its data in brackets. Returns the number of jobs taken out.
template <typename Job, typename Archive, typename Sounds, typename Missing>
std::size_t SkipIncomplete(std::vector<Job>& jobs, const Archive& archive, const Sounds& sounds, const Missing& missing)
{
    const auto incomplete = [&archive, &sounds, &missing](const Job& job)
    {
        const std::vector<uint32_t> indices = sounds(job);
        std::string what;
        for (const uint32_t sound : indices)
        {
            const std::vector<std::string> items = missing(sound);
            if (items.empty())
            {
                continue;
            }

            std::string list;
            for (std::size_t i = 0; i < items.size() && i < kMissingItemsShown; i++)
            {
                list += (i ? ", " : "") + items[i];
            }

            if (items.size() > kMissingItemsShown)
            {
                list += ", ...";
            }

            // A piece names each sound whose data is missing.
            if (indices.size() > 1 && sound < archive.Sounds().size())
            {
                list = archive.Sounds()[sound].name + " (" + list + ")";
            }

            what += (what.empty() ? "" : "; ") + list;
        }

        if (what.empty())
        {
            return false;
        }

        std::fprintf(xsflib::cli::Progress(), "skipped %s: not in this archive: %s\n", job.label.c_str(), what.c_str());

        return true;
    };

    return std::erase_if(jobs, incomplete);
}

// Takes out of `jobs` the jobs whose sounds all have a volume of 0 in `archive`. They make no sound: the game's sound
// library multiplies everything that a sound plays by its volume. `sounds(job)` gives the indices of a job's sounds in
// `archive`. Each job taken out gets a progress line (xsflib::cli::Progress()): "skipped LABEL: it makes no sound
// (volume 0)". Returns the number of jobs taken out.
template <typename Job, typename Archive, typename Sounds>
std::size_t SkipMuted(std::vector<Job>& jobs, const Archive& archive, const Sounds& sounds)
{
    const auto muted = [&archive, &sounds](const Job& job)
    {
        const auto audible = [&archive](uint32_t sound)
        {
            return sound >= archive.Sounds().size() || archive.Sounds()[sound].volume != 0;
        };
        if (std::ranges::any_of(sounds(job), audible))
        {
            return false;
        }

        std::fprintf(xsflib::cli::Progress(), "skipped %s: it makes no sound (volume 0)\n", job.label.c_str());

        return true;
    };

    return std::erase_if(jobs, muted);
}

} // namespace ntdlib::rip
