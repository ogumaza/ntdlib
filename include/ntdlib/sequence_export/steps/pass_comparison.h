// SPDX-License-Identifier: MIT

// The comparison of a song's first two passes through its loop, which tells a conversion where the marked loop starts.
// The header requires no library: a driver's plan of a song can name LoopStart without the conversions.

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <utility>
#include <vector>

namespace ntdlib::sequence_export::steps
{

// The pass through a song's loop that the marked loop starts at.
enum class LoopStart
{
    kFirstPass,
    kSecondPass, // the song plays the first pass before the marked loop
};

// Collects the notes that start in a song's first two passes through its loop, to tell whether a player that loops on
// the markers can repeat the first. A driver can keep a setting, such as a pan, a level, a program or the tempo, from
// the loop's end into the next pass. The first pass comes from the song's start, and then plays unlike the later ones.
// The marked loop then starts at the second pass.
class PassComparison
{
public:
    // The first pass runs from `start` for `length` of the driver's units of time, and the second for another `length`.
    PassComparison(uint64_t start, uint64_t length) : start_(start), length_(length)
    {
    }

    // Adds a note that starts at `on` on channel or track `channel`, with its key and the settings it starts with, in
    // whatever form the driver has them. A note that starts outside the two passes is left out.
    void Add(uint64_t on, int channel, int key, std::vector<double> settings)
    {
        if (on < start_ || length_ == 0)
        {
            return;
        }

        const uint64_t pass = (on - start_) / length_;
        if (pass < 2)
        {
            passes_[pass].push_back({on - start_ - pass * length_, channel, key, std::move(settings)});
        }
    }

    // Returns true if the two passes start the same notes at the same times from their starts, with the same settings.
    bool Alike() const
    {
        std::array<std::vector<Start>, 2> sorted = passes_;
        for (std::vector<Start>& pass : sorted)
        {
            std::sort(pass.begin(), pass.end());
        }

        return sorted[0] == sorted[1];
    }

    // Returns true if the two passes start the same notes at the same times from their starts. Their settings may
    // differ by `tolerance` at most. Notes that start at the same time on the same channel with the same key are
    // compared in the order they were added.
    bool Alike(double tolerance) const
    {
        const auto earlier = [](const Start& a, const Start& b)
        {
            return std::tie(a.at, a.channel, a.key) < std::tie(b.at, b.channel, b.key);
        };

        std::array<std::vector<Start>, 2> sorted = passes_;
        for (std::vector<Start>& pass : sorted)
        {
            std::stable_sort(pass.begin(), pass.end(), earlier);
        }

        const auto near = [&](const Start& a, const Start& b)
        {
            if (std::tie(a.at, a.channel, a.key) != std::tie(b.at, b.channel, b.key) ||
                a.settings.size() != b.settings.size())
            {
                return false;
            }

            for (size_t i = 0; i < a.settings.size(); i++)
            {
                if (!(std::fabs(a.settings[i] - b.settings[i]) <= tolerance))
                {
                    return false;
                }
            }

            return true;
        };

        return std::equal(sorted[0].begin(), sorted[0].end(), sorted[1].begin(), sorted[1].end(), near);
    }

private:
    struct Start
    {
        bool operator<(const Start& other) const
        {
            return std::tie(at, channel, key, settings) < std::tie(other.at, other.channel, other.key, other.settings);
        }

        bool operator==(const Start& other) const
        {
            return std::tie(at, channel, key, settings) == std::tie(other.at, other.channel, other.key, other.settings);
        }

        uint64_t at = 0;
        int channel = 0;
        int key = 0;
        std::vector<double> settings;
    };

    uint64_t start_;
    uint64_t length_;
    std::array<std::vector<Start>, 2> passes_;
};

} // namespace ntdlib::sequence_export::steps
