// SPDX-License-Identifier: MIT

// The lists of the C JAudio's channel managers (jac::ChannelLists): the events of Luigi's Mansion's managers,
// with the lists that the game had after each DSP frame, and the options in which the games' builds differ.

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include "xsflib/testing/check.h"

#include "jac_lists_log.h"
#include "ntdlib/jac/channel_lists.h"

using namespace xsflib::testing;

namespace
{

using ntdlib::jac::ChannelListRules;
using ntdlib::jac::kNone;
using ntdlib::jac::ListChannel;
using ntdlib::jac::ManagerLists;

constexpr uint32_t kChannels = 256;
constexpr uint32_t kTracks = 15;
constexpr uint32_t kEffects = kTracks; // The manager of the sequence of the sound effects
constexpr uint32_t kGlobal = kTracks + 1;

class Lists final : public ntdlib::jac::ChannelLists
{
public:
    explicit Lists(const ChannelListRules& rules = {.every_manager_steals = true}) : ChannelLists(kGlobal, rules)
    {
        FillGlobal(kChannels);
    }

    const ManagerLists& Manager(uint32_t manager) const
    {
        return managers_[manager];
    }

    // A list's channels, the head first, with commas between them. "-" for an empty list.
    std::string List(uint32_t manager, uint8_t list) const
    {
        std::string text;
        for (uint32_t channel = managers_[manager].lists[list]; channel != kNone; channel = channels_[channel].next)
        {
            text += (text.empty() ? "" : ",") + std::to_string(channel);
        }

        return text.empty() ? "-" : text;
    }

    // Starts a note on a track: the search for its channel, and the channel's place in the playing list.
    Taken Start(uint32_t track, const std::array<uint32_t, kTracks>& parents)
    {
        Borrow(track, track, [&](uint32_t of) { return parents[of]; });
        const Taken taken = Take(track);
        if (taken.channel != kNone)
        {
            ListAddTail(track, ManagerLists::kActive, taken.channel);
        }

        return taken;
    }

private:
    ListChannel& ChannelAt(uint32_t channel) override
    {
        return channels_[channel];
    }

    const ListChannel& ChannelAt(uint32_t channel) const override
    {
        return channels_[channel];
    }

    ManagerLists& ManagerAt(uint32_t manager) override
    {
        return managers_[manager];
    }

    const ManagerLists& ManagerAt(uint32_t manager) const override
    {
        return managers_[manager];
    }

    void InitManager(uint32_t manager) override
    {
        managers_[manager] = {};
    }

    bool LeaveQueue(uint32_t) override
    {
        return false;
    }

    std::array<ListChannel, kChannels> channels_;
    std::array<ManagerLists, kGlobal + 1> managers_;
};

uint32_t Number(const std::string& text)
{
    uint32_t value = kNone;
    std::from_chars(text.data(), text.data() + text.size(), value);

    return value;
}

// The model runs the game's events. Each note gets the channel that the game's note got and stops the channel that the
// game stopped, each return and end moves the same channel to the same place, and each manager has the game's lists
// after each frame.
void TestLog()
{
    Lists lists;
    lists.InitOneShot(kEffects, 24);

    XSFLIB_CHECK(lists.Manager(kGlobal).count == 232);

    std::array<uint32_t, kTracks> parents{};
    std::array<int, 256> events{}; // How many lines of each kind the log has, by the kind's letter
    std::istringstream log{std::string(jac_lists_log::kEvents)};
    for (std::string line; std::getline(log, line);)
    {
        std::istringstream fields(line);
        std::vector<std::string> f;
        for (std::string field; fields >> field;)
        {
            f.push_back(field);
        }
        if (f.empty())
        {
            continue;
        }

        events[static_cast<uint8_t>(f[0][0])]++;
        switch (f[0][0])
        {
        case 'I':
            parents[Number(f[1])] = Number(f[2]);
            lists.InitOneShot(Number(f[1]), Number(f[3]));
            break;

        case 'N':
            {
                const Lists::Taken taken = lists.Start(Number(f[1]), parents);

                XSFLIB_CHECK(taken.channel == Number(f[2]));
                XSFLIB_CHECK(taken.stopped == Number(f[3]));
                break;
            }

        case 'O':
            XSFLIB_CHECK(lists.MoveToReleasing(Number(f[1])));
            break;

        case 'G':
            lists.GiveBack(Number(f[1]), parents[Number(f[1])]);
            XSFLIB_CHECK(lists.Manager(parents[Number(f[1])]).lists[ManagerLists::kFree] == Number(f[2]));
            break;

        case 'E':
            {
                const uint32_t free = lists.Manager(kGlobal).count;

                XSFLIB_CHECK(lists.End(Number(f[1])));
                XSFLIB_CHECK((lists.Manager(kGlobal).count != free) == (f[2] == "global"));
                break;
            }

        case 'L':
            {
                const uint32_t manager = Number(f[1]);
                XSFLIB_CHECK(lists.Manager(manager).count == Number(f[2]));
                XSFLIB_CHECK(lists.Manager(manager).allocations == Number(f[3]));
                for (uint8_t list = 0; list < ManagerLists::kLists; list++)
                {
                    XSFLIB_CHECK(lists.List(manager, list) == f[std::size_t{4} + list]);
                }
                break;
            }

        default:
            break;
        }
    }

    // The excerpt has events of each kind.
    XSFLIB_CHECK(events['N'] == 50);
    XSFLIB_CHECK(events['G'] == 14);
    XSFLIB_CHECK(events['E'] == 27);
    XSFLIB_CHECK(events['L'] == 137);
}

// The parents of tracks 0 to 2: track 2 is under track 1, which is under track 0.
std::array<uint32_t, kTracks> Chain()
{
    std::array<uint32_t, kTracks> parents;
    parents.fill(kNone);
    parents[1] = 0;
    parents[2] = 1;

    return parents;
}

// A note of track 2, under track 1, under track 0, which has the channels. In Luigi's Mansion, the note borrows from
// the root. In Super Mario Sunshine, a note looks only at the parent of its track, and takes a channel from the global
// manager.
void TestAncestors()
{
    const std::array<uint32_t, kTracks> parents = Chain();

    for (const bool every : {true, false})
    {
        Lists lists({.every_manager_steals = true, .every_ancestor = every});
        lists.InitOneShot(0, 2);

        XSFLIB_CHECK(lists.Start(2, parents).channel != kNone);
        XSFLIB_CHECK(lists.Manager(0).count == (every ? 1 : 2));
        XSFLIB_CHECK(lists.Manager(2).count == 1);
        XSFLIB_CHECK(lists.Manager(2).allocations == (every ? 0 : 1));

        // A child of the root borrows from the root either way.
        XSFLIB_CHECK(lists.Start(1, parents).channel != kNone);
        XSFLIB_CHECK(lists.Manager(0).count == (every ? 0 : 1));
    }
}

// A closed track that took a channel from the global manager. Its channels and its count go to its parent either way.
// Pikmin on the Switch moves its allocation too. In Luigi's Mansion, the allocation stays with the closed track.
void TestMoveAllocations()
{
    const std::array<uint32_t, kTracks> parents = Chain();

    for (const bool move : {true, false})
    {
        Lists lists({.every_manager_steals = true, .every_ancestor = false, .move_allocations = move});
        lists.InitOneShot(0, 2);
        const bool started = lists.Start(2, parents).channel != kNone;
        const uint32_t allocations = lists.Manager(2).allocations;

        lists.FixMoveAll(2, 1);

        XSFLIB_CHECK(started && allocations == 1);
        XSFLIB_CHECK(lists.Manager(1).count == 1);
        XSFLIB_CHECK(lists.Manager(2).count == 0);
        XSFLIB_CHECK(lists.Manager(1).allocations == (move ? 1 : 0));
        XSFLIB_CHECK(lists.Manager(2).allocations == (move ? 0 : 1));
    }
}

} // namespace

int main()
{
    const auto tests = []
    {
        TestLog();
        TestAncestors();
        TestMoveAllocations();
    };

    return RunTest("jac lists", tests);
}
